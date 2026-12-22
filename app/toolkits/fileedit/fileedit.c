#define _GNU_SOURCE
#include "fileedit.h"
#include "../common/claw_sandbox.h"

#include <ccoreAPI.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef CLAW_FILEEDIT_MAX_FILE
#define CLAW_FILEEDIT_MAX_FILE (4 * 1024 * 1024)
#endif
#ifndef CLAW_FILEEDIT_MAX_LINES
#define CLAW_FILEEDIT_MAX_LINES 100000
#endif
#ifndef CLAW_FILEEDIT_DEFAULT_READ_LINES
#define CLAW_FILEEDIT_DEFAULT_READ_LINES 200
#endif

enum {
    FE_OK = 0,
    FE_ERR_OPEN = -1,
    FE_ERR_BIG = -2,
    FE_ERR_MEM = -3,
    FE_ERR_LINES = -4
};

typedef struct {
    char** items;
    size_t count;
    size_t cap;
} fe_lines;

static void fe_lines_free(fe_lines* ls){
    if (!ls) return;
    for (size_t i = 0; i < ls->count; i++) free(ls->items[i]);
    free(ls->items);
    ls->items = NULL;
    ls->count = 0;
    ls->cap = 0;
}

static int fe_lines_push(fe_lines* ls, const char* s, size_t len){
    if (ls->count == ls->cap){
        size_t ncap = ls->cap ? ls->cap * 2 : 16;
        char** ni = (char**)realloc(ls->items, ncap * sizeof(char*));
        if (!ni) return -1;
        ls->items = ni;
        ls->cap = ncap;
    }
    char* copy = (char*)malloc(len + 1);
    if (!copy) return -1;
    memcpy(copy, s, len);
    copy[len] = '\0';
    ls->items[ls->count++] = copy;
    return 0;
}

/* Split text into lines (no trailing '\n', '\r' stripped). */
static int fe_split(const char* data, size_t len, fe_lines* ls){
    memset(ls, 0, sizeof *ls);
    size_t i = 0;
    while (i < len){
        size_t start = i;
        while (i < len && data[i] != '\n') i++;
        size_t end = i;
        if (end > start && data[end - 1] == '\r') end--;
        if (fe_lines_push(ls, data + start, end - start) != 0){
            fe_lines_free(ls);
            return FE_ERR_MEM;
        }
        if (ls->count > CLAW_FILEEDIT_MAX_LINES){
            fe_lines_free(ls);
            return FE_ERR_LINES;
        }
        if (i < len && data[i] == '\n') i++;
    }
    return FE_OK;
}

static int fe_read_file(const char* path, char** out, size_t* out_len){
    FILE* f = fopen(path, "rb");
    if (!f) return FE_ERR_OPEN;
    if (fseek(f, 0, SEEK_END) != 0){ fclose(f); return FE_ERR_OPEN; }
    long sz = ftell(f);
    if (sz < 0){ fclose(f); return FE_ERR_OPEN; }
    if ((unsigned long)sz > (unsigned long)CLAW_FILEEDIT_MAX_FILE){
        fclose(f);
        return FE_ERR_BIG;
    }
    if (fseek(f, 0, SEEK_SET) != 0){ fclose(f); return FE_ERR_OPEN; }
    char* buf = (char*)malloc((size_t)sz + 1);
    if (!buf){ fclose(f); return FE_ERR_MEM; }
    size_t rd = fread(buf, 1, (size_t)sz, f);
    fclose(f);
    if (rd != (size_t)sz){ free(buf); return FE_ERR_OPEN; }
    buf[sz] = '\0';
    *out = buf;
    *out_len = (size_t)sz;
    return FE_OK;
}

static int fe_load_lines(const char* full, fe_lines* ls){
    char* data = NULL;
    size_t len = 0;
    int rc = fe_read_file(full, &data, &len);
    if (rc != FE_OK) return rc;
    rc = fe_split(data, len, ls);
    free(data);
    return rc;
}

/* Write lines back atomically: write "<path>.clawtmp" then rename. */
static int fe_write_lines_atomic(const char* path, const fe_lines* ls){
    char tmp[CLAW_SANDBOX_PATH_MAX];
    if (snprintf(tmp, sizeof tmp, "%s.clawtmp", path) >= (int)sizeof tmp) return FE_ERR_OPEN;
    FILE* f = fopen(tmp, "wb");
    if (!f) return FE_ERR_OPEN;
    for (size_t i = 0; i < ls->count; i++){
        size_t l = strlen(ls->items[i]);
        if (l && fwrite(ls->items[i], 1, l, f) != l){
            fclose(f);
            remove(tmp);
            return FE_ERR_OPEN;
        }
        if (fputc('\n', f) == EOF){
            fclose(f);
            remove(tmp);
            return FE_ERR_OPEN;
        }
    }
    if (fclose(f) != 0){
        remove(tmp);
        return FE_ERR_OPEN;
    }
    if (rename(tmp, path) != 0){
        remove(tmp);
        return FE_ERR_OPEN;
    }
    return FE_OK;
}

static void fe_ensure_parent(const char* full){
    char dir[CLAW_SANDBOX_PATH_MAX];
    if (snprintf(dir, sizeof dir, "%s", full) >= (int)sizeof dir) return;
    char* slash = strrchr(dir, '/');
    if (!slash || slash == dir) return;
    *slash = '\0';
    claw_sb_mkdir_p(dir);
}

static const char* fe_str(claw_toolparameter* params, unsigned int num, const char* name){
    for (unsigned int i = 0; i < num; i++){
        if (params[i].Name && strcmp(params[i].Name, name) == 0) return params[i].valuestring;
    }
    return NULL;
}

static int fe_int(claw_toolparameter* params, unsigned int num, const char* name, int* out){
    for (unsigned int i = 0; i < num; i++){
        if (params[i].Name && strcmp(params[i].Name, name) == 0){
            if (params[i].valuestring && params[i].valuestring[0]){
                char* endp = NULL;
                long v = strtol(params[i].valuestring, &endp, 10);
                if (endp && endp != params[i].valuestring && *endp == '\0'){
                    *out = (int)v;
                    return 1;
                }
            }
            *out = params[i].valueint;
            return 1;
        }
    }
    return 0;
}

static int fe_prepare(claw_profile* pf, const char* rel, char* root, unsigned int root_size,
                      char* full, unsigned int full_size){
    if (claw_sb_root(pf, root, root_size) != 0) return FE_ERR_OPEN;
    if (claw_sb_resolve(root, rel, full, full_size) != 0) return FE_ERR_OPEN;
    return FE_OK;
}

static void fe_err_path(char* output, unsigned int limit, const char* rel){
    snprintf(output, limit, "[FileEdit] path rejected (must stay inside work directory): %s", rel);
}

static void fe_report_load_err(int rc, const char* rel, char* output, unsigned int limit){
    switch (rc){
        case FE_ERR_OPEN:
            snprintf(output, limit, "[FileEdit] cannot open file: %s", rel);
            break;
        case FE_ERR_BIG:
            snprintf(output, limit, "[FileEdit] file too large (limit %d bytes): %s",
                     CLAW_FILEEDIT_MAX_FILE, rel);
            break;
        case FE_ERR_LINES:
            snprintf(output, limit, "[FileEdit] file has too many lines (limit %d): %s",
                     CLAW_FILEEDIT_MAX_LINES, rel);
            break;
        default:
            snprintf(output, limit, "[FileEdit] out of memory reading %s", rel);
            break;
    }
}

/* ---------------- read_lines ---------------- */
static void fe_read_lines(void* pf, claw_toolparameter* params, unsigned int num,
                          char* output, unsigned int limit){
    if (!limit) return;
    output[0] = '\0';
    const char* rel = fe_str(params, num, "path");
    if (!rel || !rel[0]){
        snprintf(output, limit, "[FileEdit] missing required parameter 'path'");
        return;
    }
    int start = 1;
    int end = 0;
    fe_int(params, num, "start", &start);
    int has_end = fe_int(params, num, "end", &end);
    if (start < 1) start = 1;

    char root[CLAW_SANDBOX_PATH_MAX];
    char full[CLAW_SANDBOX_PATH_MAX];
    if (fe_prepare((claw_profile*)pf, rel, root, sizeof root, full, sizeof full) != FE_OK){
        fe_err_path(output, limit, rel);
        return;
    }

    fe_lines ls;
    int rc = fe_load_lines(full, &ls);
    if (rc != FE_OK){
        fe_report_load_err(rc, rel, output, limit);
        return;
    }
    if (ls.count == 0){
        snprintf(output, limit, "[FileEdit] %s is empty (0 lines)", rel);
        fe_lines_free(&ls);
        return;
    }
    if (start > (int)ls.count){
        snprintf(output, limit, "[FileEdit] start line %d is beyond end of file (%zu lines)",
                 start, ls.count);
        fe_lines_free(&ls);
        return;
    }
    if (!has_end || end < start) end = start + CLAW_FILEEDIT_DEFAULT_READ_LINES - 1;
    if (end > (int)ls.count) end = (int)ls.count;

    unsigned int used = 0;
    int truncated = 0;
    int last = start - 1;
    for (int i = start; i <= end; i++){
        const char* line = ls.items[i - 1];
        char hdr[32];
        int hn = snprintf(hdr, sizeof hdr, "%d\t", i);
        size_t ll = strlen(line);
        size_t need = (size_t)hn + ll + 1 + 32;
        if ((size_t)used + need > (size_t)limit){
            truncated = 1;
            break;
        }
        memcpy(output + used, hdr, (size_t)hn);
        used += (unsigned int)hn;
        memcpy(output + used, line, ll);
        used += (unsigned int)ll;
        output[used++] = '\n';
        output[used] = '\0';
        last = i;
    }
    if (truncated){
        if (used + 16 < limit) snprintf(output + used, limit - used, "...[truncated]\n");
    } else {
        char footer[64];
        snprintf(footer, sizeof footer, "[lines %d-%d of %zu]", start, last, ls.count);
        if (used < limit) snprintf(output + used, limit - used, "%s", footer);
    }
    fe_lines_free(&ls);
}

/* ---------------- write_file ---------------- */
static void fe_write_file(void* pf, claw_toolparameter* params, unsigned int num,
                          char* output, unsigned int limit){
    if (!limit) return;
    output[0] = '\0';
    const char* rel = fe_str(params, num, "path");
    const char* content = fe_str(params, num, "content");
    if (!rel || !rel[0]){
        snprintf(output, limit, "[FileEdit] missing required parameter 'path'");
        return;
    }
    if (!content){
        snprintf(output, limit, "[FileEdit] missing required parameter 'content'");
        return;
    }

    char root[CLAW_SANDBOX_PATH_MAX];
    char full[CLAW_SANDBOX_PATH_MAX];
    if (fe_prepare((claw_profile*)pf, rel, root, sizeof root, full, sizeof full) != FE_OK){
        fe_err_path(output, limit, rel);
        return;
    }
    fe_ensure_parent(full);

    size_t len = strlen(content);
    FILE* f = fopen(full, "wb");
    if (!f){
        snprintf(output, limit, "[FileEdit] cannot create file: %s", rel);
        return;
    }
    if (len && fwrite(content, 1, len, f) != len){
        fclose(f);
        snprintf(output, limit, "[FileEdit] write failed: %s", rel);
        return;
    }
    if (fclose(f) != 0){
        snprintf(output, limit, "[FileEdit] write failed: %s", rel);
        return;
    }
    size_t lines = 0;
    if (len){
        lines = 1;
        for (size_t i = 0; i < len; i++){
            if (content[i] == '\n' && i + 1 < len) lines++;
        }
    }
    snprintf(output, limit, "[FileEdit] wrote %zu bytes (%zu line(s)) to %s", len, lines, rel);
}

/* ---------------- insert_lines ---------------- */
static void fe_insert_lines(void* pf, claw_toolparameter* params, unsigned int num,
                            char* output, unsigned int limit){
    if (!limit) return;
    output[0] = '\0';
    const char* rel = fe_str(params, num, "path");
    const char* content = fe_str(params, num, "content");
    int line = 0;
    int has_line = fe_int(params, num, "line", &line);
    if (!rel || !rel[0]){
        snprintf(output, limit, "[FileEdit] missing required parameter 'path'");
        return;
    }
    if (!has_line){
        snprintf(output, limit, "[FileEdit] missing required parameter 'line'");
        return;
    }
    if (!content){
        snprintf(output, limit, "[FileEdit] missing required parameter 'content'");
        return;
    }

    char root[CLAW_SANDBOX_PATH_MAX];
    char full[CLAW_SANDBOX_PATH_MAX];
    if (fe_prepare((claw_profile*)pf, rel, root, sizeof root, full, sizeof full) != FE_OK){
        fe_err_path(output, limit, rel);
        return;
    }

    fe_lines ls;
    int rc = fe_load_lines(full, &ls);
    if (rc != FE_OK){
        fe_report_load_err(rc, rel, output, limit);
        return;
    }

    int index;
    if (line == -1) index = (int)ls.count;
    else if (line < -1){
        snprintf(output, limit, "[FileEdit] invalid line %d (use 0=before first, 1..%zu=after line, -1=end)",
                 line, ls.count);
        fe_lines_free(&ls);
        return;
    } else if (line > (int)ls.count){
        snprintf(output, limit, "[FileEdit] line %d is beyond end of file (%zu lines)",
                 line, ls.count);
        fe_lines_free(&ls);
        return;
    } else {
        index = line; /* after 1-based line `line`; 0 inserts at the beginning */
    }

    fe_lines add;
    if (content[0] == '\0'){
        memset(&add, 0, sizeof add);
        rc = fe_lines_push(&add, "", 0) == 0 ? FE_OK : FE_ERR_MEM;
    } else {
        rc = fe_split(content, strlen(content), &add);
    }
    if (rc != FE_OK){
        fe_report_load_err(rc == FE_ERR_LINES ? FE_ERR_LINES : FE_ERR_MEM, "content", output, limit);
        fe_lines_free(&ls);
        return;
    }

    fe_lines result;
    memset(&result, 0, sizeof result);
    rc = FE_OK;
    for (int i = 0; i < index && rc == FE_OK; i++)
        if (fe_lines_push(&result, ls.items[i], strlen(ls.items[i])) != 0) rc = FE_ERR_MEM;
    for (size_t i = 0; i < add.count && rc == FE_OK; i++)
        if (fe_lines_push(&result, add.items[i], strlen(add.items[i])) != 0) rc = FE_ERR_MEM;
    for (size_t i = (size_t)index; i < ls.count && rc == FE_OK; i++)
        if (fe_lines_push(&result, ls.items[i], strlen(ls.items[i])) != 0) rc = FE_ERR_MEM;
    if (rc == FE_OK) rc = fe_write_lines_atomic(full, &result);
    if (rc != FE_OK){
        snprintf(output, limit, "[FileEdit] failed to write file: %s", rel);
    } else {
        snprintf(output, limit,
                 "[FileEdit] inserted %zu line(s); file now has %zu lines", add.count, result.count);
    }
    fe_lines_free(&add);
    fe_lines_free(&result);
    fe_lines_free(&ls);
}

/* ---------------- delete_lines ---------------- */
static void fe_delete_lines(void* pf, claw_toolparameter* params, unsigned int num,
                            char* output, unsigned int limit){
    if (!limit) return;
    output[0] = '\0';
    const char* rel = fe_str(params, num, "path");
    int start = 0;
    int end = 0;
    int has_start = fe_int(params, num, "start", &start);
    int has_end = fe_int(params, num, "end", &end);
    if (!rel || !rel[0]){
        snprintf(output, limit, "[FileEdit] missing required parameter 'path'");
        return;
    }
    if (!has_start){
        snprintf(output, limit, "[FileEdit] missing required parameter 'start'");
        return;
    }
    if (start < 1){
        snprintf(output, limit, "[FileEdit] start must be >= 1 (got %d)", start);
        return;
    }
    if (!has_end) end = start;
    if (end < start){
        snprintf(output, limit, "[FileEdit] end (%d) must be >= start (%d)", end, start);
        return;
    }

    char root[CLAW_SANDBOX_PATH_MAX];
    char full[CLAW_SANDBOX_PATH_MAX];
    if (fe_prepare((claw_profile*)pf, rel, root, sizeof root, full, sizeof full) != FE_OK){
        fe_err_path(output, limit, rel);
        return;
    }

    fe_lines ls;
    int rc = fe_load_lines(full, &ls);
    if (rc != FE_OK){
        fe_report_load_err(rc, rel, output, limit);
        return;
    }
    if (start > (int)ls.count || end > (int)ls.count){
        snprintf(output, limit, "[FileEdit] line range %d-%d is beyond end of file (%zu lines)",
                 start, end, ls.count);
        fe_lines_free(&ls);
        return;
    }

    fe_lines result;
    memset(&result, 0, sizeof result);
    rc = FE_OK;
    for (int i = 0; i < start - 1 && rc == FE_OK; i++)
        if (fe_lines_push(&result, ls.items[i], strlen(ls.items[i])) != 0) rc = FE_ERR_MEM;
    for (size_t i = (size_t)end; i < ls.count && rc == FE_OK; i++)
        if (fe_lines_push(&result, ls.items[i], strlen(ls.items[i])) != 0) rc = FE_ERR_MEM;
    if (rc == FE_OK) rc = fe_write_lines_atomic(full, &result);
    if (rc != FE_OK){
        snprintf(output, limit, "[FileEdit] failed to write file: %s", rel);
    } else {
        snprintf(output, limit, "[FileEdit] deleted %d line(s) (%d-%d); file now has %zu lines",
                 end - start + 1, start, end, result.count);
    }
    fe_lines_free(&result);
    fe_lines_free(&ls);
}

/* ---------------- replace_lines ---------------- */
static void fe_replace_lines(void* pf, claw_toolparameter* params, unsigned int num,
                             char* output, unsigned int limit){
    if (!limit) return;
    output[0] = '\0';
    const char* rel = fe_str(params, num, "path");
    const char* content = fe_str(params, num, "content");
    int start = 0;
    int end = 0;
    int has_start = fe_int(params, num, "start", &start);
    int has_end = fe_int(params, num, "end", &end);
    if (!rel || !rel[0]){
        snprintf(output, limit, "[FileEdit] missing required parameter 'path'");
        return;
    }
    if (!has_start){
        snprintf(output, limit, "[FileEdit] missing required parameter 'start'");
        return;
    }
    if (start < 1){
        snprintf(output, limit, "[FileEdit] start must be >= 1 (got %d)", start);
        return;
    }
    if (!has_end) end = start;
    if (end < start){
        snprintf(output, limit, "[FileEdit] end (%d) must be >= start (%d)", end, start);
        return;
    }

    char root[CLAW_SANDBOX_PATH_MAX];
    char full[CLAW_SANDBOX_PATH_MAX];
    if (fe_prepare((claw_profile*)pf, rel, root, sizeof root, full, sizeof full) != FE_OK){
        fe_err_path(output, limit, rel);
        return;
    }

    fe_lines ls;
    int rc = fe_load_lines(full, &ls);
    if (rc != FE_OK){
        fe_report_load_err(rc, rel, output, limit);
        return;
    }
    if (start > (int)ls.count || end > (int)ls.count){
        snprintf(output, limit, "[FileEdit] line range %d-%d is beyond end of file (%zu lines)",
                 start, end, ls.count);
        fe_lines_free(&ls);
        return;
    }

    fe_lines add;
    memset(&add, 0, sizeof add);
    if (content && content[0] != '\0'){
        rc = fe_split(content, strlen(content), &add);
        if (rc != FE_OK){
            fe_report_load_err(rc == FE_ERR_LINES ? FE_ERR_LINES : FE_ERR_MEM, "content", output, limit);
            fe_lines_free(&ls);
            return;
        }
    }

    fe_lines result;
    memset(&result, 0, sizeof result);
    rc = FE_OK;
    for (int i = 0; i < start - 1 && rc == FE_OK; i++)
        if (fe_lines_push(&result, ls.items[i], strlen(ls.items[i])) != 0) rc = FE_ERR_MEM;
    for (size_t i = 0; i < add.count && rc == FE_OK; i++)
        if (fe_lines_push(&result, add.items[i], strlen(add.items[i])) != 0) rc = FE_ERR_MEM;
    for (size_t i = (size_t)end; i < ls.count && rc == FE_OK; i++)
        if (fe_lines_push(&result, ls.items[i], strlen(ls.items[i])) != 0) rc = FE_ERR_MEM;
    if (rc == FE_OK) rc = fe_write_lines_atomic(full, &result);
    if (rc != FE_OK){
        snprintf(output, limit, "[FileEdit] failed to write file: %s", rel);
    } else {
        snprintf(output, limit,
                 "[FileEdit] replaced line(s) %d-%d with %zu line(s); file now has %zu lines",
                 start, end, add.count, result.count);
    }
    fe_lines_free(&add);
    fe_lines_free(&result);
    fe_lines_free(&ls);
}

static const claw_tool fileedit_tools[] = {
    {
        .name = "read_lines",
        .description = "Read a text file line by line. Output format is '<line number>\\t<content>' "
                       "with a trailing '[lines A-B of N]' footer. Use start/end to page through large files.",
        .parameters = "{\"type\":\"object\",\"properties\":{"
                      "\"path\":{\"type\":\"string\",\"description\":\"File path relative to the work directory\"},"
                      "\"start\":{\"type\":\"integer\",\"description\":\"First line to read (1-based, default 1)\"},"
                      "\"end\":{\"type\":\"integer\",\"description\":\"Last line to read, inclusive (default start+199)\"}},"
                      "\"required\":[\"path\"]}",
        .tool = fe_read_lines
    },
    {
        .name = "write_file",
        .description = "Create or overwrite a file with the given content (parent directories are created). "
                       "Content is written verbatim.",
        .parameters = "{\"type\":\"object\",\"properties\":{"
                      "\"path\":{\"type\":\"string\",\"description\":\"File path relative to the work directory\"},"
                      "\"content\":{\"type\":\"string\",\"description\":\"Full file content (use \\\"\\\" for an empty file)\"}},"
                      "\"required\":[\"path\",\"content\"]}",
        .tool = fe_write_file
    },
    {
        .name = "insert_lines",
        .description = "Insert text into an existing file at a line position. "
                       "line=0 inserts before the first line, line=N inserts after line N (1-based), "
                       "line=-1 appends at the end of file.",
        .parameters = "{\"type\":\"object\",\"properties\":{"
                      "\"path\":{\"type\":\"string\",\"description\":\"File path relative to the work directory\"},"
                      "\"line\":{\"type\":\"integer\",\"description\":\"Insert after this 1-based line; 0 = beginning, -1 = end\"},"
                      "\"content\":{\"type\":\"string\",\"description\":\"Text to insert, may contain multiple lines separated by \\\\n; empty string inserts one blank line\"}},"
                      "\"required\":[\"path\",\"line\",\"content\"]}",
        .tool = fe_insert_lines
    },
    {
        .name = "delete_lines",
        .description = "Delete a range of lines (inclusive, 1-based) from an existing file.",
        .parameters = "{\"type\":\"object\",\"properties\":{"
                      "\"path\":{\"type\":\"string\",\"description\":\"File path relative to the work directory\"},"
                      "\"start\":{\"type\":\"integer\",\"description\":\"First line to delete (1-based)\"},"
                      "\"end\":{\"type\":\"integer\",\"description\":\"Last line to delete, inclusive (default = start)\"}},"
                      "\"required\":[\"path\",\"start\"]}",
        .tool = fe_delete_lines
    },
    {
        .name = "replace_lines",
        .description = "Replace a range of lines (inclusive, 1-based) with new text. "
                       "An omitted or empty content deletes the range.",
        .parameters = "{\"type\":\"object\",\"properties\":{"
                      "\"path\":{\"type\":\"string\",\"description\":\"File path relative to the work directory\"},"
                      "\"start\":{\"type\":\"integer\",\"description\":\"First line to replace (1-based)\"},"
                      "\"end\":{\"type\":\"integer\",\"description\":\"Last line to replace, inclusive (default = start)\"},"
                      "\"content\":{\"type\":\"string\",\"description\":\"Replacement text, may contain multiple lines separated by \\\\n\"}},"
                      "\"required\":[\"path\",\"start\"]}",
        .tool = fe_replace_lines
    }
};

static const claw_toolkit tk = {
    .count = sizeof(fileedit_tools) / sizeof(fileedit_tools[0]),
    .name = "FileEdit",
    .tools = fileedit_tools
};

char toolkit_fileedit_register(void){
    return claw_toolkit_register(&tk);
}
