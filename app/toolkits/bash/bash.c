#define _GNU_SOURCE
#include "bash.h"
#include "../common/claw_sandbox.h"

#include <ccoreUtils.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#ifndef CLAW_BASH_TIMEOUT_MS
#define CLAW_BASH_TIMEOUT_MS 10000
#endif
#ifndef CLAW_BASH_MAX_ARGS
#define CLAW_BASH_MAX_ARGS 64
#endif
#ifndef CLAW_BASH_MAX_FSIZE
#define CLAW_BASH_MAX_FSIZE (8 * 1024 * 1024)
#endif
#ifndef CLAW_BASH_CPU_LIMIT_S
#define CLAW_BASH_CPU_LIMIT_S 5
#endif
#ifndef CLAW_BASH_DEFAULT_PERMISSION
#define CLAW_BASH_DEFAULT_PERMISSION CLAW_BASH_PERM_WORKSPACE
#endif
#ifndef CLAW_BASH_TAIL_RESERVE
#define CLAW_BASH_TAIL_RESERVE 80
#endif

/* Process-wide permission level. Set by the host through toolkit_bash_set_permission(). */
static int bash_permission = CLAW_BASH_DEFAULT_PERMISSION;

void toolkit_bash_set_permission(int level){
    if (level < CLAW_BASH_PERM_DENY) level = CLAW_BASH_PERM_DENY;
    if (level > CLAW_BASH_PERM_WORKSPACE) level = CLAW_BASH_PERM_WORKSPACE;
    bash_permission = level;
}

int toolkit_bash_get_permission(void){
    return bash_permission;
}

static const char* bash_perm_name(int level){
    switch (level){
        case CLAW_BASH_PERM_DENY:      return "disabled";
        case CLAW_BASH_PERM_READONLY:  return "read-only";
        case CLAW_BASH_PERM_WORKSPACE: return "workspace-write";
        default:                       return "unknown";
    }
}

/*
 * Command whitelist.
 * Only programs listed here may run. Programs that can execute other programs
 * (sh, env, xargs, awk, find -exec, sed e, ...) are deliberately excluded.
 */
typedef struct {
    const char* name;
    unsigned char perm;   /* minimum permission level */
    unsigned char flags;
} bash_cmd_t;

#define BASH_FLAG_FIND_GUARD 0x01

static const bash_cmd_t bash_cmds[] = {
    /* read-only commands (output to stdout only) */
    {"cat",       CLAW_BASH_PERM_READONLY, 0},
    {"head",      CLAW_BASH_PERM_READONLY, 0},
    {"tail",      CLAW_BASH_PERM_READONLY, 0},
    {"ls",        CLAW_BASH_PERM_READONLY, 0},
    {"tree",      CLAW_BASH_PERM_READONLY, 0},
    {"pwd",       CLAW_BASH_PERM_READONLY, 0},
    {"echo",      CLAW_BASH_PERM_READONLY, 0},
    {"printf",    CLAW_BASH_PERM_READONLY, 0},
    {"wc",        CLAW_BASH_PERM_READONLY, 0},
    {"grep",      CLAW_BASH_PERM_READONLY, 0},
    {"find",      CLAW_BASH_PERM_READONLY, BASH_FLAG_FIND_GUARD},
    {"stat",      CLAW_BASH_PERM_READONLY, 0},
    {"file",      CLAW_BASH_PERM_READONLY, 0},
    {"du",        CLAW_BASH_PERM_READONLY, 0},
    {"diff",      CLAW_BASH_PERM_READONLY, 0},
    {"cmp",       CLAW_BASH_PERM_READONLY, 0},
    {"md5sum",    CLAW_BASH_PERM_READONLY, 0},
    {"sha1sum",   CLAW_BASH_PERM_READONLY, 0},
    {"sha256sum", CLAW_BASH_PERM_READONLY, 0},
    {"nl",        CLAW_BASH_PERM_READONLY, 0},
    {"od",        CLAW_BASH_PERM_READONLY, 0},
    {"xxd",       CLAW_BASH_PERM_READONLY, 0},
    {"hexdump",   CLAW_BASH_PERM_READONLY, 0},
    {"basename",  CLAW_BASH_PERM_READONLY, 0},
    {"dirname",   CLAW_BASH_PERM_READONLY, 0},
    {"realpath",  CLAW_BASH_PERM_READONLY, 0},
    {"readlink",  CLAW_BASH_PERM_READONLY, 0},

    /* workspace write commands (only inside the sandbox work dir) */
    {"mkdir", CLAW_BASH_PERM_WORKSPACE, 0},
    {"rmdir", CLAW_BASH_PERM_WORKSPACE, 0},
    {"touch", CLAW_BASH_PERM_WORKSPACE, 0},
    {"rm",    CLAW_BASH_PERM_WORKSPACE, 0},
    {"cp",    CLAW_BASH_PERM_WORKSPACE, 0},
    {"mv",    CLAW_BASH_PERM_WORKSPACE, 0},
    {"ln",    CLAW_BASH_PERM_WORKSPACE, 0},
};

static const bash_cmd_t* bash_lookup(const char* name){
    if (!name || !name[0] || strchr(name, '/')) return NULL;
    for (size_t i = 0; i < sizeof(bash_cmds) / sizeof(bash_cmds[0]); i++){
        if (strcmp(bash_cmds[i].name, name) == 0) return &bash_cmds[i];
    }
    return NULL;
}

/* Resolve a whitelisted command name to an absolute executable path (never via PATH search at exec). */
static int bash_find_exe(const char* name, char* out, unsigned int size){
    static const char* const dirs[] = {
        "/usr/bin", "/bin", "/usr/local/bin", "/usr/sbin", "/sbin", NULL
    };
    char cand[CLAW_SANDBOX_PATH_MAX];
    if (!name || !name[0] || strchr(name, '/')) return -1;
    for (int i = 0; dirs[i]; i++){
        if (snprintf(cand, sizeof cand, "%s/%s", dirs[i], name) >= (int)sizeof cand) continue;
        if (access(cand, X_OK) == 0){
            if (strlen(cand) + 1 > size) return -1;
            snprintf(out, size, "%s", cand);
            return 0;
        }
    }
    return -1;
}

static int bash_find_guard_hit(const char* arg){
    static const char* const bad[] = {
        "-exec", "-execdir", "-ok", "-okdir", "-delete",
        "-fprint", "-fprint0", "-fprintf", "-fls", NULL
    };
    for (int i = 0; bad[i]; i++){
        if (strcmp(arg, bad[i]) == 0) return 1;
    }
    return 0;
}

/*
 * Minimal tokenizer: whitespace separated, supports '...', "..." and backslash
 * escapes. NO shell expansion is performed: no variables, globbing, pipes,
 * redirection or command substitution. Tokens are stored inside `buf`.
 * Returns argc or -1 on error (unbalanced quote / too many args / buffer full).
 */
static int bash_tokenize(const char* s, char** argv, int max_args, char* buf, size_t buf_size){
    size_t bi = 0;
    int argc = 0;
    const char* p = s;
    while (*p){
        while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r') p++;
        if (!*p) break;
        if (argc >= max_args) return -1;
        if (bi >= buf_size) return -1;
        argv[argc] = buf + bi;
        int has_content = 0;
        while (*p && *p != ' ' && *p != '\t' && *p != '\n' && *p != '\r'){
            if (*p == '\''){
                p++;
                while (*p && *p != '\''){
                    if (bi + 1 >= buf_size) return -1;
                    buf[bi++] = *p++;
                    has_content = 1;
                }
                if (*p != '\'') return -1;
                p++;
                has_content = 1;
            } else if (*p == '"'){
                p++;
                while (*p && *p != '"'){
                    if (*p == '\\' && (p[1] == '"' || p[1] == '\\')) p++;
                    if (bi + 1 >= buf_size) return -1;
                    buf[bi++] = *p++;
                    has_content = 1;
                }
                if (*p != '"') return -1;
                p++;
                has_content = 1;
            } else if (*p == '\\'){
                p++;
                if (!*p) return -1;
                if (bi + 1 >= buf_size) return -1;
                buf[bi++] = *p++;
                has_content = 1;
            } else {
                if (bi + 1 >= buf_size) return -1;
                buf[bi++] = *p++;
                has_content = 1;
            }
        }
        if (has_content){
            buf[bi++] = '\0';
            argc++;
        }
    }
    argv[argc] = NULL;
    return argc;
}

static const char* bash_param(claw_toolparameter* params, unsigned int num, const char* name){
    for (unsigned int i = 0; i < num; i++){
        if (params[i].Name && strcmp(params[i].Name, name) == 0) return params[i].valuestring;
    }
    return NULL;
}

static unsigned long long bash_now_ms(void){
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (unsigned long long)ts.tv_sec * 1000ULL + (unsigned long long)ts.tv_nsec / 1000000ULL;
}

static void bash_tool(void* pf, claw_toolparameter* params, unsigned int num,
                      char* output, unsigned int limit){
    if (!limit) return;
    output[0] = '\0';
    claw_profile* profile = (claw_profile*)pf;

    if (bash_permission <= CLAW_BASH_PERM_DENY){
        snprintf(output, limit, "[bash] disabled by host (permission level 0)");
        return;
    }

    const char* command = bash_param(params, num, "command");
    const char* arguments = bash_param(params, num, "arguments");
    if (!command || !command[0]){
        snprintf(output, limit, "[bash] missing required parameter 'command'");
        return;
    }

    size_t clen = strlen(command);
    size_t alen = (arguments && arguments[0]) ? strlen(arguments) : 0;
    char* cmdline = malloc(clen + alen + 2);
    if (!cmdline){
        snprintf(output, limit, "[bash] out of memory");
        return;
    }
    memcpy(cmdline, command, clen);
    if (alen){
        cmdline[clen] = ' ';
        memcpy(cmdline + clen + 1, arguments, alen);
        cmdline[clen + 1 + alen] = '\0';
    } else {
        cmdline[clen] = '\0';
    }

    char* argv[CLAW_BASH_MAX_ARGS + 1];
    size_t tcap = strlen(cmdline) + 2;
    char* tokens = malloc(tcap);
    if (!tokens){
        free(cmdline);
        snprintf(output, limit, "[bash] out of memory");
        return;
    }
    int argc = bash_tokenize(cmdline, argv, CLAW_BASH_MAX_ARGS, tokens, tcap);
    free(cmdline);
    if (argc < 0){
        snprintf(output, limit, "[bash] invalid command line (unbalanced quote or too many args)");
        free(tokens);
        return;
    }
    if (argc == 0){
        snprintf(output, limit, "[bash] empty command");
        free(tokens);
        return;
    }

    const char* name = argv[0];
    const bash_cmd_t* cmd = bash_lookup(name);
    if (!cmd){
        snprintf(output, limit, "[bash] command not allowed: '%s' (not in whitelist)", name);
        free(tokens);
        return;
    }
    if ((int)cmd->perm > bash_permission){
        snprintf(output, limit,
                 "[bash] permission denied: '%s' requires level %d (%s), current level is %d (%s)",
                 name, (int)cmd->perm, bash_perm_name(cmd->perm),
                 bash_permission, bash_perm_name(bash_permission));
        free(tokens);
        return;
    }

    char root[CLAW_SANDBOX_PATH_MAX];
    if (claw_sb_root(profile, root, sizeof root) != 0){
        snprintf(output, limit, "[bash] cannot prepare sandbox work directory");
        free(tokens);
        return;
    }

    /* Validate every argument: no path may resolve outside the sandbox. */
    for (int i = 1; i < argc; i++){
        const char* a = argv[i];
        if (!a[0]) continue;
        if (cmd->flags & BASH_FLAG_FIND_GUARD){
            if (bash_find_guard_hit(a)){
                snprintf(output, limit, "[bash] option not allowed for '%s': %s", name, a);
                free(tokens);
                return;
            }
        }
        if (a[0] == '-'){
            const char* eq = strchr(a, '=');
            if (eq){
                if (eq[1] == '\0') continue;
                char resolved[CLAW_SANDBOX_PATH_MAX];
                if (claw_sb_resolve(root, eq + 1, resolved, sizeof resolved) != 0){
                    snprintf(output, limit, "[bash] path rejected (outside sandbox): %s", eq + 1);
                    free(tokens);
                    return;
                }
            } else if (strchr(a, '/') || claw_sb_has_parent_segment(a)){
                /* e.g. -t/etc or -f../x: embedded path cannot be validated safely */
                snprintf(output, limit, "[bash] option with embedded path rejected: %s", a);
                free(tokens);
                return;
            }
            continue;
        }
        char resolved[CLAW_SANDBOX_PATH_MAX];
        if (claw_sb_resolve(root, a, resolved, sizeof resolved) != 0){
            snprintf(output, limit, "[bash] path rejected (outside sandbox): %s", a);
            free(tokens);
            return;
        }
        if ((strcmp(name, "rm") == 0 || strcmp(name, "rmdir") == 0) &&
            strcmp(resolved, root) == 0){
            snprintf(output, limit, "[bash] refusing to remove the sandbox root");
            free(tokens);
            return;
        }
    }

    char exe[CLAW_SANDBOX_PATH_MAX];
    if (bash_find_exe(name, exe, sizeof exe) != 0){
        snprintf(output, limit, "[bash] command '%s' is not installed on this system", name);
        free(tokens);
        return;
    }

    /* Build a clean environment for the child (no inherited secrets / LD_PRELOAD / HOME escape). */
    char env_home[CLAW_SANDBOX_PATH_MAX + 8];
    char env_tmp[CLAW_SANDBOX_PATH_MAX + 8];
    if (snprintf(env_home, sizeof env_home, "HOME=%s", root) >= (int)sizeof env_home ||
        snprintf(env_tmp, sizeof env_tmp, "TMPDIR=%s", root) >= (int)sizeof env_tmp){
        snprintf(output, limit, "[bash] sandbox path too long");
        free(tokens);
        return;
    }
    char env_path[] = "PATH=/usr/bin:/bin";
    char env_lang[] = "LANG=C";
    char env_lcall[] = "LC_ALL=C";
    char* envp[] = { env_path, env_home, env_tmp, env_lang, env_lcall, NULL };

    int pfd[2];
    if (pipe(pfd) != 0){
        snprintf(output, limit, "[bash] pipe failed");
        free(tokens);
        return;
    }
    pid_t pid = fork();
    if (pid < 0){
        close(pfd[0]);
        close(pfd[1]);
        snprintf(output, limit, "[bash] fork failed");
        free(tokens);
        return;
    }

    if (pid == 0){
        /* Child: only async-signal-safe calls here (we are in a multithreaded process). */
        setpgid(0, 0);
        close(pfd[0]);
        int dn = open("/dev/null", O_RDONLY);
        if (dn >= 0){
            dup2(dn, STDIN_FILENO);
            if (dn != STDIN_FILENO) close(dn);
        }
        dup2(pfd[1], STDOUT_FILENO);
        dup2(pfd[1], STDERR_FILENO);
        if (pfd[1] > STDERR_FILENO) close(pfd[1]);

        struct rlimit rl;
        rl.rlim_cur = rl.rlim_max = (rlim_t)CLAW_BASH_CPU_LIMIT_S;
        setrlimit(RLIMIT_CPU, &rl);
        rl.rlim_cur = rl.rlim_max = (rlim_t)CLAW_BASH_MAX_FSIZE;
        setrlimit(RLIMIT_FSIZE, &rl);

        if (chdir(root) != 0) _exit(126);
        execve(exe, argv, envp);
        _exit(127);
    }

    /* Parent */
    setpgid(pid, pid); /* also set from parent so kill(-pid) has no race */
    close(pfd[1]);

    unsigned int content_cap = (limit > (CLAW_BASH_TAIL_RESERVE + 2))
                                   ? (limit - 1 - CLAW_BASH_TAIL_RESERVE)
                                   : (limit - 1);
    unsigned int used = 0;
    int truncated = 0;
    int timed_out = 0;
    int eof = 0;
    int child_done = 0;
    int status = 0;
    unsigned long long start = bash_now_ms();
    char buf[4096];

    while (!eof || !child_done){
        unsigned long long now = bash_now_ms();
        if (!timed_out && (now - start) >= (unsigned long long)CLAW_BASH_TIMEOUT_MS){
            timed_out = 1;
            kill(-pid, SIGKILL);
            kill(pid, SIGKILL);
        }
        if (!eof){
            struct pollfd p;
            p.fd = pfd[0];
            p.events = POLLIN;
            p.revents = 0;
            int pr = poll(&p, 1, 50);
            if (pr > 0 && (p.revents & (POLLIN | POLLHUP | POLLERR))){
                ssize_t n = read(pfd[0], buf, sizeof buf);
                if (n > 0){
                    for (ssize_t i = 0; i < n; i++){
                        if (used < content_cap){
                            char c = buf[i];
                            if (c == '\0') c = ' ';
                            output[used++] = c;
                        } else {
                            truncated = 1;
                        }
                    }
                    output[used] = '\0';
                } else if (n == 0){
                    eof = 1;
                } else if (errno != EINTR){
                    eof = 1;
                }
            }
        } else {
            struct timespec ts = { 0, 10 * 1000 * 1000 };
            nanosleep(&ts, NULL);
        }
        if (!child_done){
            int st = 0;
            pid_t w = waitpid(pid, &st, WNOHANG);
            if (w == pid){
                child_done = 1;
                status = st;
            } else if (w < 0 && errno == ECHILD){
                child_done = 1;
            }
        }
        if (timed_out && child_done) break;
    }
    if (!child_done){
        kill(-pid, SIGKILL);
        waitpid(pid, &status, 0);
        child_done = 1;
    }
    close(pfd[0]);
    free(tokens);

    /* content_cap is a byte budget: the cut may have split a multi-byte
     * UTF-8 character. Drop the incomplete tail so output stays valid UTF-8. */
    claw_utf8_sanitize(output);
    used = (unsigned int)strlen(output);

    if (used > 0 && output[used - 1] != '\n' && used < limit - 1){
        output[used++] = '\n';
        output[used] = '\0';
    }

    char tail[256];
    int tn = 0;
    tail[0] = '\0';
    if (truncated)
        tn += snprintf(tail + tn, sizeof tail - tn, "[output truncated]\n");
    if (timed_out){
        tn += snprintf(tail + tn, sizeof tail - tn,
                       "[command timed out after %d ms]\n", CLAW_BASH_TIMEOUT_MS);
    } else if (WIFEXITED(status)){
        int code = WEXITSTATUS(status);
        if (code != 0) tn += snprintf(tail + tn, sizeof tail - tn, "[exit code: %d]\n", code);
    } else if (WIFSIGNALED(status)){
        tn += snprintf(tail + tn, sizeof tail - tn, "[killed by signal %d]\n", WTERMSIG(status));
    }

    if (tail[0] && used < limit - 1){
        snprintf(output + used, limit - used, "%s", tail);
    } else if (used == 0){
        snprintf(output, limit, "[no output]");
    }
}

static const claw_tool bash_tools[] = {
    {
        .name = "bash",
        .description = "Run one whitelisted command inside the profile's work directory sandbox. "
                       "No shell is involved: pipes, redirection, '&&', variables, wildcards and 'cd' "
                       "are NOT supported. Arguments are split on whitespace (quotes are supported); "
                       "every path argument must stay inside the work directory.",
        .parameters = "{\"type\":\"object\",\"properties\":{"
                      "\"command\":{\"type\":\"string\",\"description\":\"Command to run, e.g. \\\"ls\\\" or \\\"ls -la\\\". Must be a whitelisted command name.\"},"
                      "\"arguments\":{\"type\":\"string\",\"description\":\"Optional space separated arguments (single/double quotes supported)\"}},"
                      "\"required\":[\"command\"]}",
        .tool = bash_tool
    }
};

static const claw_toolkit tk = {
    .count = sizeof(bash_tools) / sizeof(bash_tools[0]),
    .name = "Bash",
    .tools = bash_tools
};

char toolkit_bash_register(void){
    return claw_toolkit_register(&tk);
}
