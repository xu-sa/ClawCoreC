#ifndef CLAW_TOOLKIT_SANDBOX_H
#define CLAW_TOOLKIT_SANDBOX_H

/*
 * Shared path-sandbox helpers for the example toolkits (bash / fileedit).
 * Header-only (static functions) so every toolkit static library is self-contained.
 *
 * Sandbox root: <Root>/<ID>/work   (see claw_util_file_work_dir)
 *
 * Every caller supplied path is resolved with realpath() (or, when the target
 * does not exist yet, the nearest existing ancestor is resolved) and the
 * canonical result must stay under the canonical sandbox root. This catches
 * "..", absolute paths and symlinks pointing outside the sandbox.
 */

#include <ccoreAPI.h>
#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

#ifndef CLAW_SANDBOX_PATH_MAX
#ifdef PATH_MAX
#define CLAW_SANDBOX_PATH_MAX PATH_MAX
#else
#define CLAW_SANDBOX_PATH_MAX 4096
#endif
#endif

/* Create a directory and all of its parents (like mkdir -p). Returns 0 on success. */
static int claw_sb_mkdir_p(const char* path) {
    char buf[CLAW_SANDBOX_PATH_MAX];
    if (!path || !path[0]) return -1;
    if (snprintf(buf, sizeof buf, "%s", path) >= (int)sizeof buf) return -1;
    size_t len = strlen(buf);
    while (len > 1 && buf[len - 1] == '/') buf[--len] = '\0';
    for (char* p = buf + 1; *p; p++) {
        if (*p == '/') {
            *p = '\0';
            if (mkdir(buf, 0755) != 0 && errno != EEXIST) return -1;
            *p = '/';
        }
    }
    if (mkdir(buf, 0755) != 0 && errno != EEXIST) return -1;
    return 0;
}

/* Canonical sandbox root for a profile (created on demand). Returns 0 on success. */
static int claw_sb_root(claw_profile* pf, char* out, unsigned int size) {
    char raw[CLAW_SANDBOX_PATH_MAX];
    char canon[CLAW_SANDBOX_PATH_MAX];
    if (!pf || !out || size < 2) return -1;
    claw_util_file_work_dir(pf, raw, sizeof raw);
    if (claw_sb_mkdir_p(raw) != 0) return -1;
    if (!realpath(raw, canon)) return -1;
    if (strlen(canon) + 1 > size) return -1;
    snprintf(out, size, "%s", canon);
    return 0;
}

/* True when path is root itself or below root (root must be canonical). */
static int claw_sb_in_root(const char* root, const char* path) {
    size_t rl = strlen(root);
    if (rl == 0 || !root || !path) return 0;
    if (rl == 1 && root[0] == '/') return path[0] == '/';
    if (strncmp(root, path, rl) != 0) return 0;
    return path[rl] == '\0' || path[rl] == '/';
}

/* True when path contains a ".." component. */
static int claw_sb_has_parent_segment(const char* path) {
    const char* p = path;
    if (!p) return 0;
    while (*p) {
        while (*p == '/') p++;
        if (p[0] == '.' && p[1] == '.' && (p[2] == '\0' || p[2] == '/')) return 1;
        while (*p && *p != '/') p++;
    }
    return 0;
}

/*
 * Resolve `input` (relative to root, or an absolute path) to a canonical path
 * inside root. Works for paths that do not exist yet: the nearest existing
 * ancestor is resolved with realpath() (so symlinked parents escaping the
 * sandbox are still detected) and the remaining components are appended.
 * Returns 0 on success, -1 when the path is invalid or escapes the sandbox.
 */
static int claw_sb_resolve(const char* root, const char* input, char* out, unsigned int size) {
    char joined[CLAW_SANDBOX_PATH_MAX];
    char resolved[CLAW_SANDBOX_PATH_MAX];
    if (!root || !input || !input[0] || !out || size < 2) return -1;
    if (input[0] == '/') {
        if (snprintf(joined, sizeof joined, "%s", input) >= (int)sizeof joined) return -1;
    } else {
        if (snprintf(joined, sizeof joined, "%s/%s", root, input) >= (int)sizeof joined) return -1;
    }
    if (claw_sb_has_parent_segment(joined)) return -1;

    if (realpath(joined, resolved)) {
        if (!claw_sb_in_root(root, resolved)) return -1;
        if (strlen(resolved) + 1 > size) return -1;
        snprintf(out, size, "%s", resolved);
        return 0;
    }

    /* Target does not exist: walk up to the nearest existing ancestor. */
    size_t len = strlen(joined);
    while (len > 1 && joined[len - 1] == '/') joined[--len] = '\0';
    char tail[CLAW_SANDBOX_PATH_MAX];
    tail[0] = '\0';
    while (len > 1) {
        char* slash = strrchr(joined, '/');
        if (!slash || slash == joined) return -1;
        char seg[CLAW_SANDBOX_PATH_MAX];
        if (snprintf(seg, sizeof seg, "%s%s%s", slash + 1, tail[0] ? "/" : "", tail) >=
            (int)sizeof seg)
            return -1;
        if (snprintf(tail, sizeof tail, "%s", seg) >= (int)sizeof tail) return -1;
        *slash = '\0';
        len = strlen(joined);
        if (realpath(joined, resolved)) {
            if (!claw_sb_in_root(root, resolved)) return -1;
            if (strlen(resolved) + 1 + strlen(tail) + 1 > size) return -1;
            snprintf(out, size, "%s/%s", resolved, tail);
            return 0;
        }
    }
    return -1;
}

#endif /* CLAW_TOOLKIT_SANDBOX_H */
