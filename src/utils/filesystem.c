
#include <ccoreAPI.h>
#include <CCoreMem.h>
#include <ccoreUtils.h>
#include <cJSON.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifndef CLAW_FS_PATH_MAX
#define CLAW_FS_PATH_MAX 512
#endif
#ifndef CLAW_FS_NAME_MAX
#define CLAW_FS_NAME_MAX 256
#endif
#ifndef CLAW_FS_MAX_ITEMS_PER_DIR
#define CLAW_FS_MAX_ITEMS_PER_DIR 32
#endif
#define CLAW_FS_MAX_ENTRIES 64
#define CLAW_FS_REMOVE(p)       remove(p)
typedef struct {
    void* handle;                  // Entry pointer
    // char  name[CLAW_FS_NAME_MAX];  // Current Entry name
    char* name;
#ifdef CLAW_WINDOWS
    WIN32_FIND_DATAA find_data;
    int   first;                  
#endif
} claw_fs_dir_t;
#if defined(CLAW_LINUX) || defined(CLAW_ESP32)
#include <dirent.h>
#include <sys/stat.h>
#include <sys/types.h>

static int claw_fs_dir_next(claw_fs_dir_t* d){
    if (!d->handle) return 0;
    struct dirent* e = readdir((DIR*)d->handle);
    if (!e) return 0;
    d->name=e->d_name;
    // snprintf(d->name, CLAW_FS_NAME_MAX, "%s", e->d_name);
    return 1;
}

static int claw_fs_dir_is_dir(const claw_fs_dir_t* d, const char* dir){
    static char path[CLAW_FS_PATH_MAX];
    snprintf(path, sizeof path, "%s/%s", dir, d->name);
    struct stat st;
    return (stat(path, &st) == 0 && S_ISDIR(st.st_mode)) ? 1 : 0;
}

#define CLAW_FS_OPEN_DIR(d,p)   do { (d).handle = opendir(p); } while (0)
#define CLAW_FS_READ_DIR(d)     claw_fs_dir_next(&(d))
#define CLAW_FS_CLOSE_DIR(d)    do { if ((d).handle) closedir((DIR*)(d).handle); (d).handle = NULL; } while (0)
#define CLAW_FS_MKDIR(p)        mkdir((p), 0755)

#if defined(CLAW_ESP32)
#ifndef CLAW_FS_ROOT
#define CLAW_FS_ROOT "/claw"
#endif
#endif


#elif defined(CLAW_WINDOWS)
#include <windows.h>
#include <direct.h>
static int claw_fs_dir_next(claw_fs_dir_t* d){
    if (!d->handle) return 0;
    if (d->first){
        d->first = 0;
    } else {
        if (!FindNextFileA((HANDLE)d->handle, &d->find_data)) return 0;
    }
    snprintf(d->name, CLAW_FS_NAME_MAX, "%s", d->find_data.cFileName);
    return 1;
}
static int claw_fs_dir_is_dir(const claw_fs_dir_t* d, const char* dir){
    (void)dir;
    return (d->find_data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
}
#define CLAW_FS_OPEN_DIR(d,p)   do { \
    char _claw_fs_pat[CLAW_FS_PATH_MAX]; \
    snprintf(_claw_fs_pat, sizeof _claw_fs_pat, "%s\\*", (p)); \
    (d).handle = FindFirstFileA(_claw_fs_pat, &(d).find_data); \
    (d).first = 1; \
    if ((d).handle == INVALID_HANDLE_VALUE) (d).handle = NULL; \
} while (0)
#define CLAW_FS_READ_DIR(d)     claw_fs_dir_next(&(d))
#define CLAW_FS_CLOSE_DIR(d)    do { if ((d).handle) FindClose((HANDLE)(d).handle); (d).handle = NULL; } while (0)
#define CLAW_FS_MKDIR(p)        _mkdir(p)
#endif

extern GeneralMutex ClawMutex5;
static char claw_fs_g_root[CLAW_FS_PATH_MAX];                      
static char claw_fs_g_dirpath[CLAW_FS_PATH_MAX];                   
static char claw_fs_g_tag[CLAW_FS_NAME_MAX];                   
static char claw_fs_g_names[CLAW_FS_MAX_ENTRIES][CLAW_FS_NAME_MAX];  //file/folders in a folder
static char claw_fs_g_timestamp[CLAW_TIMESTAMP_MAX];
//Root resolution order:
//  1. pf->Root (caller-managed; lets the host choose which user owns which profiles)
//  2. legacy environment defaults below (kept for backward compatibility when Root is NULL/empty)
//CLAW_FS_ROOT on ESP32
//$CLAW_DATA_DIR on windows/linux
//$LOCALAPPDATA/claw on windows
//%USERPROFILE/.claw on windows 
//$XDG_DATA_HOME/claw on linux 
//$HOME/.local/share/claw on linux
static void claw_util_file_root(claw_profile* pf, char* buf, unsigned int size){
    if (pf && pf->Root && pf->Root[0]){
        snprintf(buf, size, "%s", pf->Root);
        return;
    }
#if defined(CLAW_ESP32)
    // claw_fs_esp32_ensure_mounted();
    snprintf(buf, size, "%s", CLAW_FS_ROOT);
#else
    const char* env = getenv("CLAW_DATA_DIR");
    if (env && *env){ snprintf(buf, size, "%s", env); return; }
#if defined(CLAW_WINDOWS)
    env = getenv("LOCALAPPDATA");
    if (env && *env){ snprintf(buf, size, "%s/claw", env); return; }
    env = getenv("USERPROFILE");
    if (env && *env){ snprintf(buf, size, "%s/.claw", env); return; }
#else
    env = getenv("XDG_DATA_HOME");
    if (env && *env){ snprintf(buf, size, "%s/claw", env); return; }
    env = getenv("HOME");
    if (env && *env){ snprintf(buf, size, "%s/.local/share/claw", env); return; }
#endif
    snprintf(buf, size, ".claw");
#endif
}

//PATH
//Layout (per filesystem.txt):
//  <Root>/<ProfileID>/Profile
//  <Root>/<ProfileID>/<chat>.chat
static int claw_fs_profile_dir(claw_profile* pf, char* buf, unsigned int size){
    claw_util_file_root(pf, claw_fs_g_root, sizeof claw_fs_g_root);
    return snprintf(buf, size, "%s/%u", claw_fs_g_root, pf->ID);
}

static int claw_fs_chat_dir(claw_profile* pf, char* buf, unsigned int size){
    return claw_fs_profile_dir(pf, buf, size);
}

/* 公开 path builder：<Root>/<ID>/image 与 <Root>/<ID>/work，供上层写 image/work 文件用 */
void claw_util_file_image_dir(claw_profile* pf, char* buf, unsigned int size){
    claw_util_file_root(pf, claw_fs_g_root, sizeof claw_fs_g_root);
    snprintf(buf, size, "%s/%u/image", claw_fs_g_root, pf->ID);
}

void claw_util_file_work_dir(claw_profile* pf, char* buf, unsigned int size){
    claw_util_file_root(pf, claw_fs_g_root, sizeof claw_fs_g_root);
    snprintf(buf, size, "%s/%u/work", claw_fs_g_root, pf->ID);
}

// File Operation

static int claw_fs_sep(char c){
#ifdef CLAW_WINDOWS
    return c == '/' || c == '\\';
#else
    return c == '/';
#endif
}

static void claw_fs_mkdir_p(const char* path){
    snprintf(claw_fs_g_root, sizeof claw_fs_g_root, "%s", path);
    size_t len = strlen(claw_fs_g_root);
    while (len && claw_fs_sep(claw_fs_g_root[len - 1])) claw_fs_g_root[--len] = '\0';
    for (char* p = claw_fs_g_root + 1; *p; p++){
        if (claw_fs_sep(*p)){
            char c = *p;
            *p = '\0';
            CLAW_FS_MKDIR(claw_fs_g_root);
            *p = c;
        }
    }
    CLAW_FS_MKDIR(claw_fs_g_root);
}

static char* claw_fs_read_file(const char* path){
    FILE* f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (sz < 0){ fclose(f); return NULL; }
    char* buf = (char*)CLAW_MALLOC((size_t)sz + 1);
    if (!buf){ fclose(f); return NULL; }
    size_t r = fread(buf, 1, (size_t)sz, f);
    fclose(f);
    if (r != (size_t)sz){ CLAW_FREE(buf); return NULL; }
    buf[sz] = '\0';
    return buf;
}

static int claw_fs_write_file(const char* path, const char* data){
    FILE* f = fopen(path, "wb");
    if (!f) return -1;
    size_t n = strlen(data);
    size_t w = fwrite(data, 1, n, f);
    fclose(f);
    return (w == n) ? 0 : -1;
}

static int claw_fs_cmp(const void* a, const void* b){
    return strcmp((const char*)a, (const char*)b);
}

static int claw_fs_collect(const char* dir, const char* ext, char names[][CLAW_FS_NAME_MAX], int max){
    claw_fs_dir_t d;
    memset(&d, 0, sizeof d);
    CLAW_FS_OPEN_DIR(d, dir);
    if (!d.handle) return 0;
    int n = 0;
    while (CLAW_FS_READ_DIR(d) && n < max){
        //Skip "." and ".."
        if (d.name[0] == '.' && (d.name[1] == '\0' || (d.name[1] == '.' && d.name[2] == '\0')))
            continue;
        size_t l = strlen(d.name);
        if (ext){
            size_t el = strlen(ext);
            if (l < el || strcmp(d.name + l - el, ext) != 0)
                continue;
            if (claw_fs_dir_is_dir(&d, dir))
                continue;
            snprintf(names[n], CLAW_FS_NAME_MAX, "%.*s", (int)(l - el), d.name);//neglect 'ext' 
        } else {
            if (!claw_fs_dir_is_dir(&d, dir))
                continue;
            snprintf(names[n], CLAW_FS_NAME_MAX, "%s", d.name);
        }
        n++;
    }
    CLAW_FS_CLOSE_DIR(d);
    qsort(names, (size_t)n, sizeof names[0], claw_fs_cmp);
    return n;
}

// static int claw_fs_collect_files(const char* dir, char names[][CLAW_FS_NAME_MAX], int max){
//     claw_fs_dir_t d;
//     memset(&d, 0, sizeof d);
//     CLAW_FS_OPEN_DIR(d, dir);
//     if (!d.handle) return 0;
//     int n = 0;
//     while (CLAW_FS_READ_DIR(d) && n < max){
//         if (d.name[0] == '.' && (d.name[1] == '\0' || (d.name[1] == '.' && d.name[2] == '\0')))
//             continue;
//         if (claw_fs_dir_is_dir(&d, dir))
//             continue;
//         snprintf(names[n], CLAW_FS_NAME_MAX, "%s", d.name);
//         n++;
//     }
//     CLAW_FS_CLOSE_DIR(d);
//     qsort(names, (size_t)n, sizeof names[0], claw_fs_cmp);
//     return n;
// }

static int claw_fs_chat_tag_by_index(claw_profile* pf, const char* arg, char* tag, unsigned int tagSize){
    int idx = atoi(arg);
    if (idx < 1) return -1;
    claw_fs_chat_dir(pf, claw_fs_g_dirpath, sizeof claw_fs_g_dirpath);
    int n = claw_fs_collect(claw_fs_g_dirpath, ".chat", claw_fs_g_names, CLAW_FS_MAX_ENTRIES);
    if (idx > n) return -1;
    snprintf(tag, tagSize, "%s", claw_fs_g_names[idx - 1]);
    return 0;
}

//A chat tag is embedded into a path, so reject anything that could escape
//pf->Root (path separators, drive letters, Windows-reserved characters).
static int claw_fs_tag_valid(const char* tag){
    if (!tag || !*tag) return 0;
    if (tag[0] == '.' && (tag[1] == '\0' || (tag[1] == '.' && tag[2] == '\0'))) return 0;
    for (const char* p = tag; *p; p++){
        switch (*p){
            case '/': case '\\': case ':': case '*': case '?': case '"': case '<': case '>': case '|':
                return 0;
            default: break;
        }
    }
    return 1;
}

static void claw_fs_prune_oldest(const char* dir, const char* ext, unsigned int keep){
    if (!keep) return;
    int n = claw_fs_collect(dir,ext,claw_fs_g_names,CLAW_FS_MAX_ENTRIES);
    int i = 0;
    
    while (n > (int)keep && i < n){
        static char path[CLAW_FS_PATH_MAX];
        snprintf(path, sizeof path, "%s/%s%s", dir, claw_fs_g_names[i], ext ? ext : "");
        CLAW_FS_REMOVE(path);
        i++;
        n--;
    }
}

//Profile Serialization

static cJSON* claw_fs_profile_to_json(claw_profile* pf){
    cJSON* o = cJSON_CreateObject();
    cJSON_AddNumberToObject(o, "id", pf->ID);
    cJSON_AddStringToObject(o, "api", pf->llm.api?pf->llm.api:"None");
    cJSON_AddStringToObject(o, "model", pf->llm.model?pf->llm.model:"None");
    cJSON_AddNumberToObject(o, "provider", pf->llm.Provider);
    // if (pf->parameter.SystemPrompt)
    //     cJSON_AddStringToObject(o, "prompt", pf->parameter.SystemPrompt);
    cJSON_AddNumberToObject(o, "max_tokens", pf->parameter.max_tokens);
    cJSON_AddNumberToObject(o, "temperature", pf->parameter.temperature);
    cJSON_AddNumberToObject(o, "top_p", pf->parameter.top_p);
    cJSON_AddNumberToObject(o, "memory_page", pf->parameter.MemoryPage);
    cJSON_AddNumberToObject(o, "max_message", pf->parameter.MaxMessage);
    cJSON_AddNumberToObject(o, "reasoning_effort", pf->parameter.ReasoningEffort);
    cJSON_AddNumberToObject(o, "tool_choice", pf->parameter.tool_choice);
    cJSON_AddNumberToObject(o, "stream", pf->parameter.stream);
    return o;
}

static void claw_fs_json_to_profile(claw_profile* pf, cJSON* o){
    cJSON* it;
    if ((it = cJSON_GetObjectItem(o, "api")) && cJSON_IsString(it))
        {
            if(pf->llm.api)CLAW_FREE(pf->llm.api);
            pf->llm.api=CLAW_STRDUP(it->valuestring);
        }    
    // snprintf(pf->llm.api, sizeof pf->llm.api, "%s", it->valuestring);
    if ((it = cJSON_GetObjectItem(o, "model")) && cJSON_IsString(it))
        snprintf(pf->llm.model, sizeof pf->llm.model, "%s", it->valuestring);
    if ((it = cJSON_GetObjectItem(o, "provider")) && cJSON_IsNumber(it))
        pf->llm.Provider = (char)it->valuedouble;
    // if ((it = cJSON_GetObjectItem(o, "prompt")) && cJSON_IsString(it)){
    //     char* sp = strdup(it->valuestring);
    //     if (sp){
    //         if(pf->parameter.SystemPrompt)free(pf->parameter.SystemPrompt);
    //         pf->parameter.SystemPrompt = sp;
    //     }
    // }else {
    //     if(pf->parameter.SystemPrompt)free(pf->parameter.SystemPrompt);
    //     pf->parameter.SystemPrompt=NULL;
    // }
    if ((it = cJSON_GetObjectItem(o, "max_tokens")) && cJSON_IsNumber(it))
        pf->parameter.max_tokens = (unsigned int)it->valuedouble;
    if ((it = cJSON_GetObjectItem(o, "temperature")) && cJSON_IsNumber(it))
        pf->parameter.temperature = (float)it->valuedouble;
    if ((it = cJSON_GetObjectItem(o, "top_p")) && cJSON_IsNumber(it))
        pf->parameter.top_p = (float)it->valuedouble;
    if ((it = cJSON_GetObjectItem(o, "memory_page")) && cJSON_IsNumber(it))
        pf->parameter.MemoryPage = (unsigned char)it->valuedouble;
    if ((it = cJSON_GetObjectItem(o, "max_message")) && cJSON_IsNumber(it))
        pf->parameter.MaxMessage = (unsigned char)it->valuedouble;
    if ((it = cJSON_GetObjectItem(o, "reasoning_effort")) && cJSON_IsNumber(it))
        pf->parameter.ReasoningEffort = (char)it->valuedouble;
    if ((it = cJSON_GetObjectItem(o, "tool_choice")) && cJSON_IsNumber(it))
        pf->parameter.tool_choice = (char)it->valuedouble;
    if ((it = cJSON_GetObjectItem(o, "stream")) && cJSON_IsNumber(it))
        pf->parameter.stream = (char)it->valuedouble;
}

//chat Serialization

static cJSON* claw_fs_chat_to_json(claw_profile* pf){
    cJSON* root = cJSON_CreateObject();
    cJSON_AddNumberToObject(root, "id", pf->ID);
    cJSON* arr = cJSON_CreateArray();
    cJSON_AddItemToObject(root, "messages", arr);
    if (pf->Memory){
        for (unsigned int i = 0; i < pf->Memory->UseCount; i++){
            claw_msg msg = {0};
            char type = claw_GetMsg(pf, i, &msg);
            if (!type) continue;
            cJSON* m = cJSON_CreateObject();
            cJSON_AddNumberToObject(m, "type", type);
            if (msg.content) cJSON_AddStringToObject(m, "content", msg.content);
            if (msg.tool_id) cJSON_AddStringToObject(m, "tool_id", msg.tool_id);
            if (msg.user.user_id) cJSON_AddStringToObject(m, "user_id", msg.user.user_id);
            if (msg.user.user_img) cJSON_AddStringToObject(m, "user_img", msg.user.user_img);
            if (msg.llm.llm_toolcall) cJSON_AddStringToObject(m, "llm_toolcall", msg.llm.llm_toolcall);
            if (msg.llm.llm_reasoning) cJSON_AddStringToObject(m, "llm_reasoning", msg.llm.llm_reasoning);
            if (msg.llm.finsih_reason) cJSON_AddStringToObject(m, "finish_reason", msg.llm.finsih_reason);
            cJSON_AddItemToArray(arr, m);
        }
    }
    return root;
}

static int claw_fs_json_to_chat(claw_profile* pf, cJSON* root){
    cJSON* arr = cJSON_GetObjectItem(root, "messages");
    if (!arr || !cJSON_IsArray(arr)) return -1;
    CcoreMem_DeInit(pf->Memory, 0);
    cJSON* m;
    cJSON_ArrayForEach(m, arr){
        cJSON* it;
        claw_msg msg = {0};
        if ((it = cJSON_GetObjectItem(m, "type")) && cJSON_IsNumber(it)) msg.type = (char)it->valuedouble;
        if ((it = cJSON_GetObjectItem(m, "content"))) msg.content = cJSON_GetStringValue(it);
        if ((it = cJSON_GetObjectItem(m, "tool_id"))) msg.tool_id = cJSON_GetStringValue(it);
        if ((it = cJSON_GetObjectItem(m, "user_id"))) msg.user.user_id = cJSON_GetStringValue(it);
        //Image is provided as a one-time data
        if ((it = cJSON_GetObjectItem(m, "llm_toolcall"))) msg.llm.llm_toolcall = cJSON_GetStringValue(it);
        if ((it = cJSON_GetObjectItem(m, "llm_reasoning"))) msg.llm.llm_reasoning = cJSON_GetStringValue(it);
        if ((it = cJSON_GetObjectItem(m, "finish_reason"))) msg.llm.finsih_reason = cJSON_GetStringValue(it);
        claw_AddMsg(pf, &msg);
    }
    return 0;
}

//profile

// char claw_util_file_list_profile(claw_profile* pf, const char* arg, char* output, unsigned int OutputSize){
//     (void)arg;
//         if(!ClawMutex5)MUTEX_CREATE(ClawMutex5);
//     MUTEX_LOCK(ClawMutex5);
//     claw_util_file_root(pf, claw_fs_g_dirpath, sizeof claw_fs_g_dirpath);
//     int n = claw_fs_collect(claw_fs_g_dirpath, '.claw' , claw_fs_g_names, CLAW_FS_MAX_ENTRIES);
//     if (n == 0){
//         if(output)snprintf(output, OutputSize, "No profiles cached (dir: %s).", claw_fs_g_dirpath);
//     } else {
//         unsigned int off = 0;
//         off += if(output)snprintf(output + off, OutputSize - off, "Profiles (%d):\n", n);
//         for (int i = 0; i < n; i++){
//             if (off >= OutputSize) break;
//             off += if(output)snprintf(output + off, OutputSize - off, "  %d. %s\n", i + 1, claw_fs_g_names[i]);
//         }
//     }
//     MUTEX_UNLOCK(ClawMutex5);
//     return 0;
// }

char claw_util_file_save_profile(claw_profile* pf, const char* arg, char* output, unsigned int OutputSize){
    (void)arg;
    char r = 1;
        if(!ClawMutex5)MUTEX_CREATE(ClawMutex5);
    MUTEX_LOCK(ClawMutex5);
    int i = claw_fs_profile_dir(pf, claw_fs_g_dirpath, sizeof claw_fs_g_dirpath);
    claw_fs_mkdir_p(claw_fs_g_dirpath);
    snprintf(claw_fs_g_dirpath+i, sizeof claw_fs_g_dirpath - i, "/profile.claw");
    cJSON* o = claw_fs_profile_to_json(pf);
    char* js = cJSON_Print(o);
    cJSON_Delete(o);
    if (!js){ if(output)snprintf(output, OutputSize, "Failed to serialize profile."); goto out; }
    int rc = claw_fs_write_file(claw_fs_g_dirpath, js);
    CLAW_FREE(js);
    if (rc != 0){ if(output)snprintf(output, OutputSize, "Failed to write"); goto out; }
    int ofs=snprintf(output, OutputSize, "Profile %u saved", pf->ID);
    r = 0;
    snprintf(claw_fs_g_dirpath+i,sizeof claw_fs_g_dirpath -i,"/agent.claw");
    rc=claw_fs_write_file(claw_fs_g_dirpath,pf->parameter.SystemPrompt?pf->parameter.SystemPrompt:CLAW_PROMPT_DEFAULT);
    // if (rc != 0){ if(output)snprintf(output+ofs, OutputSize-ofs, " , however failed to write initial prompt to %s", claw_fs_g_dirpath); goto out; }
    // if(output)snprintf(output+ofs, OutputSize-ofs,", Initial prompt saved to %s",claw_fs_g_dirpath);
    if (rc != 0){ if(output)snprintf(output+ofs, OutputSize-ofs, " , however failed to write initial prompt"); goto out; }
    if(output)snprintf(output+ofs, OutputSize-ofs,", Initial prompt saved");

out:
    MUTEX_UNLOCK(ClawMutex5);
    return r;
}

char claw_util_file_load_profile(claw_profile* pf, const char* arg, char* output, unsigned int OutputSize){
    (void)arg;
        if(!ClawMutex5)MUTEX_CREATE(ClawMutex5);
    char r = 1;
    MUTEX_LOCK(ClawMutex5);
    int i = claw_fs_profile_dir(pf, claw_fs_g_dirpath, sizeof claw_fs_g_dirpath);
    snprintf(claw_fs_g_dirpath+i, sizeof claw_fs_g_dirpath - i , "/profile.claw");
    char* data = claw_fs_read_file(claw_fs_g_dirpath);
    if (!data){ if(output)snprintf(output, OutputSize, "Profile file not found: %s", claw_fs_g_dirpath); goto out; }
    cJSON* o = cJSON_Parse(data);
    CLAW_FREE(data);
    if (!o){ if(output)snprintf(output, OutputSize, "Failed to parse %s", claw_fs_g_dirpath); goto out; }
    claw_fs_json_to_profile(pf, o);
    cJSON_Delete(o);
    int ofs=snprintf(output, OutputSize, "Profile %u loaded from %s", pf->ID, claw_fs_g_dirpath);
    r=0;
    snprintf(claw_fs_g_dirpath+i, sizeof claw_fs_g_dirpath - i , "/agent.claw");
    data=claw_fs_read_file(claw_fs_g_dirpath);
    if(!data){if(output)snprintf(output+ofs,OutputSize-ofs,",However failed to Load Prompt, which falls back to default");goto out;}
    if(output)snprintf(output+ofs,OutputSize-ofs,", Initial Prompt loaded from %s",claw_fs_g_dirpath);
    pf->parameter.SystemPrompt=data;
out:
    MUTEX_UNLOCK(ClawMutex5);
    return r;
}

//chat

char claw_util_file_list_chat(claw_profile* pf, const char* arg, char* output, unsigned int OutputSize){
    (void)arg;
    if(!ClawMutex5)MUTEX_CREATE(ClawMutex5);
    MUTEX_LOCK(ClawMutex5);
    claw_fs_chat_dir(pf, claw_fs_g_dirpath, sizeof claw_fs_g_dirpath);
    int n = claw_fs_collect(claw_fs_g_dirpath, ".chat", claw_fs_g_names, CLAW_FS_MAX_ENTRIES);
    if (n == 0){
        if(output)snprintf(output, OutputSize, "No chats cached for profile %u (dir: %s).", pf->ID, claw_fs_g_dirpath);
    } else {
        unsigned int off = 0;
        off += snprintf(output + off, OutputSize - off, "Chats for profile %u (%d):\n", pf->ID, n);
        for (int i = 0; i < n; i++){
            if (off >= OutputSize) break;
            const char* nm = claw_fs_g_names[i][0] ? claw_fs_g_names[i] : "(unnamed)";
            off += snprintf(output + off, OutputSize - off, "  %d. %s\n", i + 1, nm);
        }
    }
    MUTEX_UNLOCK(ClawMutex5);
    return 0;
}

char claw_util_file_save_chat(claw_profile* pf, const char* arg, char* output, unsigned int OutputSize){
    char r = 1;
    if(!ClawMutex5)MUTEX_CREATE(ClawMutex5);
    MUTEX_LOCK(ClawMutex5);
    int i = claw_fs_chat_dir(pf, claw_fs_g_dirpath, sizeof claw_fs_g_dirpath);
    claw_fs_mkdir_p(claw_fs_g_dirpath);
    int w;
    if (arg && *arg){
        if (!claw_fs_tag_valid(arg)){
            if(output)snprintf(output, OutputSize, "Invalid chat tag '%s'", arg);
            goto out;
        }
        if (!claw_time_prefix(claw_fs_g_timestamp, sizeof claw_fs_g_timestamp)){
            if(output)snprintf(output, OutputSize, "Failed to build chat timestamp");
            goto out;
        }
        w = snprintf(claw_fs_g_dirpath+i,sizeof claw_fs_g_dirpath-i,"/%s_%s.chat",claw_fs_g_timestamp,arg);
    } else {
        w = snprintf(claw_fs_g_dirpath+i,sizeof claw_fs_g_dirpath-i,"/default.chat");
    }
    if (w < 0 || (size_t)w >= sizeof claw_fs_g_dirpath - (size_t)i){
        if(output)snprintf(output, OutputSize, "Chat tag is too long");
        goto out;
    }
    cJSON* o = claw_fs_chat_to_json(pf);
    char* js = cJSON_Print(o);
    cJSON_Delete(o);
    if (!js){ if(output)snprintf(output, OutputSize, "Failed to serialize chat.(OOM)"); goto out; }
    int rc = claw_fs_write_file(claw_fs_g_dirpath, js);
    CLAW_FREE(js);
    if (rc != 0){ if(output)snprintf(output, OutputSize, "Failed to write %s", claw_fs_g_dirpath + i + 1); goto out; }
    if(output)snprintf(output, OutputSize, "Chat saved to %s", claw_fs_g_dirpath + i + 1);
    r = 0;
    claw_fs_chat_dir(pf, claw_fs_g_dirpath, sizeof claw_fs_g_dirpath);
    claw_fs_prune_oldest(claw_fs_g_dirpath, ".chat", CLAW_FS_MAX_ITEMS_PER_DIR);
out:
    MUTEX_UNLOCK(ClawMutex5);
    return r;
}

char claw_util_file_load_chat(claw_profile* pf, const char* arg, char* output, unsigned int OutputSize){
    char r = 1;
        if(!ClawMutex5)MUTEX_CREATE(ClawMutex5);
    MUTEX_LOCK(ClawMutex5);
    if (!arg || !*arg){ if(output)snprintf(output, OutputSize, "load needs a <number>"); goto out; }
    if (claw_fs_chat_tag_by_index(pf, arg, claw_fs_g_tag, sizeof claw_fs_g_tag) != 0){
        if(output)snprintf(output, OutputSize, "No chat at index %s", arg);
        goto out;
    }
    int i = claw_fs_chat_dir(pf, claw_fs_g_dirpath,sizeof claw_fs_g_dirpath);
    snprintf(claw_fs_g_dirpath+i,sizeof claw_fs_g_dirpath -i ,"/%s.chat",claw_fs_g_tag);
    char* data = claw_fs_read_file(claw_fs_g_dirpath);
    if (!data){ if(output)snprintf(output, OutputSize, "Failed to read %s", claw_fs_g_dirpath); goto out; }
    cJSON* o = cJSON_Parse(data);
    CLAW_FREE(data);
    if (!o){ if(output)snprintf(output, OutputSize, "Failed to parse %s", claw_fs_g_dirpath); goto out; }
    if (claw_fs_json_to_chat(pf, o) != 0){
        cJSON_Delete(o);
        if(output)snprintf(output, OutputSize, "Failed to load chat %s", claw_fs_g_dirpath);
        goto out;
    }
    cJSON_Delete(o);
    if(output)snprintf(output, OutputSize, "Chat '%s' loaded (rewrites current chat).", claw_fs_g_tag);
    r = 0;
out:
    MUTEX_UNLOCK(ClawMutex5);
    return r;
}

char claw_util_file_delete_chat(claw_profile* pf, const char* arg, char* output, unsigned int OutputSize){
    char r = 1;
        if(!ClawMutex5)MUTEX_CREATE(ClawMutex5);
    MUTEX_LOCK(ClawMutex5);
    if (!arg || !*arg){ if(output)snprintf(output, OutputSize, "delete needs a <number>"); goto out; }
    if (claw_fs_chat_tag_by_index(pf, arg, claw_fs_g_tag, sizeof claw_fs_g_tag) != 0){
        if(output)snprintf(output, OutputSize, "No chat at index %s", arg);
        goto out;
    }
    int i = claw_fs_chat_dir(pf, claw_fs_g_dirpath,sizeof claw_fs_g_dirpath);
    snprintf(claw_fs_g_dirpath+i,sizeof claw_fs_g_dirpath -i ,"/%s.chat",claw_fs_g_tag);
    if (CLAW_FS_REMOVE(claw_fs_g_dirpath) != 0){if(output)snprintf(output, OutputSize, "Failed to delete %s", claw_fs_g_tag); goto out; }
    if(output)snprintf(output, OutputSize, "Chat '%s' deleted.", claw_fs_g_tag);
    r = 0;
out:
    MUTEX_UNLOCK(ClawMutex5);
    return r;
}
