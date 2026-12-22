#if defined(CLAW_LINUX) && !defined(_GNU_SOURCE)
#define _GNU_SOURCE
#endif

#include "scheduler.h"
#include <ccoreAPI.h>
#include <ccoreUtils.h>
#include <cJSON.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/*
 * 定时任务工具组（参考 ESPclaw1/main/toolkits/scheduler 的思路适配 ClawCore）：
 *   - register 时启动后台线程；后台线程每 CLAW_SCHED_TICK_MS 检查一次全局任务表；
 *   - 任务归属到 profile 指针，到期（due_ms <= now）后触发并自动删除（一次性任务）；
 *   - 触发与传输层解耦：到点调用宿主通过 scheduler_set_trigger() 注入的回调，
 *     由宿主决定如何投递 SystemRound（Whom / ChannelResponse）。
 *   - 线程与锁使用 ccoreUtils.h 的 PLATFORM_MACRO（Linux/Windows/ESP32 均可编译）。
 */

#ifndef CLAW_SCHED_MAX
#define CLAW_SCHED_MAX 32
#endif
#ifndef CLAW_SCHED_TASK_MAX
#define CLAW_SCHED_TASK_MAX 256
#endif
#ifndef CLAW_SCHED_TICK_MS
#define CLAW_SCHED_TICK_MS 200
#endif
#ifndef CLAW_SCHED_LOAD_MAX
#define CLAW_SCHED_LOAD_MAX (32 * 1024)
#endif
#ifndef CLAW_SCHED_PATH_MAX
#define CLAW_SCHED_PATH_MAX 512
#endif

typedef struct {
    void* profile;                     /* 归属 profile（指针唯一标识） */
    unsigned long long due_ms;         /* 到期时间（单调时钟毫秒） */
    char  task[CLAW_SCHED_TASK_MAX];   /* 触发时投递给 LLM 的文本 */
    char  active;
} sched_task_t;

static sched_task_t s_tasks[CLAW_SCHED_MAX];
static GeneralMutex s_mutex = NULL;
static sched_trigger_fn s_trigger = NULL;
static void* s_thread = NULL;
static volatile int s_run = 0;

/* ------------------------- platform time / sleep ------------------------- */

#if defined(CLAW_LINUX)
#include <time.h>

static void sched_sleep_ms(unsigned int ms){
    struct timespec ts;
    ts.tv_sec = (time_t)(ms / 1000);
    ts.tv_nsec = (long)(ms % 1000) * 1000000L;
    nanosleep(&ts, NULL);
}

static unsigned long long sched_now_ms(void){
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (unsigned long long)ts.tv_sec * 1000ULL + (unsigned long long)ts.tv_nsec / 1000000ULL;
}
#elif defined(CLAW_WINDOWS)

static void sched_sleep_ms(unsigned int ms){
    Sleep(ms);
}

static unsigned long long sched_now_ms(void){
    return (unsigned long long)GetTickCount64();
}
#elif defined(CLAW_ESP32)

static void sched_sleep_ms(unsigned int ms){
    vTaskDelay(pdMS_TO_TICKS(ms));
}

static unsigned long long sched_now_ms(void){
    return (unsigned long long)xTaskGetTickCount() * 1000ULL / (unsigned long long)configTICK_RATE_HZ;
}
#endif

static void sched_lock(void){
    if (!s_mutex) MUTEX_CREATE(s_mutex);
    MUTEX_LOCK(s_mutex);
}

static void sched_unlock(void){
    MUTEX_UNLOCK(s_mutex);
}

/* ------------------------- task table (locked) ------------------------- */

/* 添加一个一次性任务（delay_s 秒后到期）；成功返回 1 */
static int sched_add(void* pf, int delay_s, const char* task){
    if (!pf || !task || !task[0]) return 0;
    if (delay_s < 1) delay_s = 1;

    unsigned long long now = sched_now_ms();
    sched_lock();
    int slot = -1;
    for (int i = 0; i < CLAW_SCHED_MAX; i++){
        if (!s_tasks[i].active){ slot = i; break; }
    }
    if (slot < 0){ sched_unlock(); return 0; }

    s_tasks[slot].profile = pf;
    s_tasks[slot].due_ms = now + (unsigned long long)delay_s * 1000ULL;
    snprintf(s_tasks[slot].task, sizeof s_tasks[slot].task, "%s", task);
    s_tasks[slot].active = 1;
    sched_unlock();
    return 1;
}

/* 某 profile 下是否已有相同文本的任务（sched_load 去重用） */
static int sched_dup(void* pf, const char* task){
    int dup = 0;
    sched_lock();
    for (int i = 0; i < CLAW_SCHED_MAX; i++){
        if (s_tasks[i].active && s_tasks[i].profile == pf &&
            strcmp(s_tasks[i].task, task) == 0){
            dup = 1;
            break;
        }
    }
    sched_unlock();
    return dup;
}

/* ------------------------- background thread ------------------------- */

static ClawMainLoop(sched_thread, arg){
    (void)arg;
    while (s_run){
        sched_sleep_ms(CLAW_SCHED_TICK_MS);
        if (!s_run) break;

        unsigned long long now = sched_now_ms();
        for (int i = 0; i < CLAW_SCHED_MAX; i++){
            void* pf = NULL;
            char text[CLAW_SCHED_TASK_MAX];
            sched_trigger_fn fn = NULL;
            int fire = 0;

            sched_lock();
            if (s_tasks[i].active && now >= s_tasks[i].due_ms){
                fire = 1;
                pf = s_tasks[i].profile;
                memcpy(text, s_tasks[i].task, sizeof text);
                text[sizeof(text) - 1] = '\0';
                s_tasks[i].active = 0;      /* 一次性任务，触发即删除 */
                fn = s_trigger;
            }
            sched_unlock();

            if (fire && fn) fn(pf, text);
        }
    }
#if defined(CLAW_ESP32)
    vTaskDelete(NULL);
#else
    return 0;
#endif
}

static void sched_start(void){
    sched_lock();   /* 确保锁已初始化 */
    sched_unlock();
    if (s_run || s_thread) return;
    s_run = 1;
    THREAD_CREATE(s_thread, sched_thread, NULL);
    if (!s_thread){
        s_run = 0;
        ClawPrint("Scheduler: failed to create scheduler thread\n");
    }
}

void scheduler_set_trigger(sched_trigger_fn fn){
    sched_lock();
    s_trigger = fn;
    sched_unlock();
}

void scheduler_clear(void* pf){
    if (!pf) return;
    sched_lock();
    for (int i = 0; i < CLAW_SCHED_MAX; i++){
        if (s_tasks[i].active && s_tasks[i].profile == pf)
            s_tasks[i].active = 0;
    }
    sched_unlock();
}

void toolkit_scheduler_shutdown(void){
    s_run = 0;
    if (s_thread){
        THREAD_JOIN(s_thread);
        s_thread = NULL;
    }
    sched_lock();
    for (int i = 0; i < CLAW_SCHED_MAX; i++) s_tasks[i].active = 0;
    sched_unlock();
}

/* ------------------------- tool helpers ------------------------- */

static const char* sched_param_str(claw_toolparameter* p, unsigned int n, const char* name){
    for (unsigned int i = 0; i < n; i++){
        if (p[i].Name && strcmp(p[i].Name, name) == 0)
            return p[i].valuestring;
    }
    return NULL;
}

static int sched_param_int(claw_toolparameter* p, unsigned int n, const char* name, int* out){
    for (unsigned int i = 0; i < n; i++){
        if (p[i].Name && strcmp(p[i].Name, name) == 0){
            if (p[i].valuestring && p[i].valuestring[0]){
                char* endp = NULL;
                long v = strtol(p[i].valuestring, &endp, 10);
                if (endp && endp != p[i].valuestring && *endp == '\0'){
                    *out = (int)v;
                    return 1;
                }
            }
            *out = p[i].valueint;
            return 1;
        }
    }
    return 0;
}

static void sched_out_cat(char* out, unsigned int limit, const char* fmt, ...){
    size_t len = strlen(out);
    if (len >= limit) return;
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(out + len, limit - len, fmt, ap);
    va_end(ap);
    /* vsnprintf truncates by bytes; make sure no partial UTF-8 sequence remains. */
    claw_utf8_sanitize(out);
}

/* ------------------------- tools ------------------------- */

static void claw_sched_add(void* pf, claw_toolparameter* inputs, unsigned int size,
                           char* output, unsigned int limit){
    if (!limit) return;
    output[0] = '\0';
    int delay = 0;
    if (!sched_param_int(inputs, size, "delay_seconds", &delay)){
        snprintf(output, limit, "missing 'delay_seconds'");
        return;
    }
    const char* task = sched_param_str(inputs, size, "task");
    if (!task || !task[0]){
        snprintf(output, limit, "missing 'task'");
        return;
    }
    if (strlen(task) >= CLAW_SCHED_TASK_MAX){
        snprintf(output, limit, "task text too long (max %d bytes)", CLAW_SCHED_TASK_MAX - 1);
        return;
    }
    if (delay < 1) delay = 1;
    if (sched_add(pf, delay, task))
        snprintf(output, limit, "scheduled in %d s: %s", delay, task);
    else
        snprintf(output, limit, "schedule failed (task list full)");
}

static void claw_sched_list(void* pf, claw_toolparameter* inputs, unsigned int size,
                            char* output, unsigned int limit){
    (void)inputs;
    (void)size;
    if (!limit) return;
    output[0] = '\0';

    int n = 0;
    unsigned long long now = sched_now_ms();
    sched_lock();
    for (int i = 0; i < CLAW_SCHED_MAX; i++){
        if (!s_tasks[i].active || s_tasks[i].profile != pf) continue;
        n++;
        unsigned long long due = s_tasks[i].due_ms;
        int remain = (due > now) ? (int)((due - now + 999ULL) / 1000ULL) : 0;
        sched_out_cat(output, limit, "%d. [in %d s] %s\n", n, remain, s_tasks[i].task);
    }
    sched_unlock();
    if (n == 0) snprintf(output, limit, "no scheduled tasks");
}

static void claw_sched_cancel(void* pf, claw_toolparameter* inputs, unsigned int size,
                              char* output, unsigned int limit){
    if (!limit) return;
    output[0] = '\0';
    int index = 0;
    if (!sched_param_int(inputs, size, "index", &index)){
        snprintf(output, limit, "missing 'index'");
        return;
    }

    sched_lock();
    int n = 0;
    for (int i = 0; i < CLAW_SCHED_MAX; i++){
        if (!s_tasks[i].active || s_tasks[i].profile != pf) continue;
        n++;
        if (n == index){
            s_tasks[i].active = 0;
            sched_unlock();
            snprintf(output, limit, "cancelled task #%d", index);
            return;
        }
    }
    sched_unlock();
    snprintf(output, limit, "no such task #%d", index);
}

static void claw_sched_load(void* pf, claw_toolparameter* inputs, unsigned int size,
                            char* output, unsigned int limit){
    (void)inputs;
    (void)size;
    if (!limit) return;
    output[0] = '\0';
    if (!pf){
        snprintf(output, limit, "no profile");
        return;
    }

    char dir[CLAW_SCHED_PATH_MAX];
    char path[CLAW_SCHED_PATH_MAX + 32];
    claw_util_file_work_dir((claw_profile*)pf, dir, sizeof dir);
    if (snprintf(path, sizeof path, "%s/scheduler.json", dir) >= (int)sizeof path){
        snprintf(output, limit, "workspace path too long");
        return;
    }

    FILE* f = fopen(path, "rb");
    if (!f){
        snprintf(output, limit, "no scheduler.json in workspace");
        return;
    }
    if (fseek(f, 0, SEEK_END) != 0){
        fclose(f);
        snprintf(output, limit, "cannot read scheduler.json");
        return;
    }
    long sz = ftell(f);
    if (sz < 0 || (unsigned long)sz > (unsigned long)CLAW_SCHED_LOAD_MAX){
        fclose(f);
        snprintf(output, limit, "scheduler.json too large (max %d bytes)", CLAW_SCHED_LOAD_MAX);
        return;
    }
    if (fseek(f, 0, SEEK_SET) != 0){
        fclose(f);
        snprintf(output, limit, "cannot read scheduler.json");
        return;
    }
    char* jbuf = (char*)malloc((size_t)sz + 1);
    if (!jbuf){
        fclose(f);
        snprintf(output, limit, "out of memory");
        return;
    }
    size_t rd = fread(jbuf, 1, (size_t)sz, f);
    fclose(f);
    jbuf[rd] = '\0';

    cJSON* obj = cJSON_Parse(jbuf);
    free(jbuf);
    if (!obj){
        snprintf(output, limit, "invalid scheduler.json");
        return;
    }

    cJSON* tasks = cJSON_GetObjectItem(obj, "tasks");
    int loaded = 0, skipped = 0, full = 0;
    if (cJSON_IsArray(tasks)){
        cJSON* t = NULL;
        cJSON_ArrayForEach(t, tasks){
            cJSON* d = cJSON_GetObjectItem(t, "delay_seconds");
            cJSON* m = cJSON_GetObjectItem(t, "task");
            if (!cJSON_IsNumber(d) || !cJSON_IsString(m) || !m->valuestring[0]){
                skipped++;
                continue;
            }
            if (strlen(m->valuestring) >= CLAW_SCHED_TASK_MAX){
                skipped++;
                continue;
            }
            if (sched_dup(pf, m->valuestring)){
                skipped++;
                continue;
            }
            double dv = d->valuedouble;
            if (dv < 1.0) dv = 1.0;
            if (dv > 2147483647.0) dv = 2147483647.0;
            if (!sched_add(pf, (int)dv, m->valuestring)){
                full = 1;
                break;
            }
            loaded++;
        }
    }
    cJSON_Delete(obj);

    if (full) snprintf(output, limit, "loaded %d task(s), task list full (%d skipped)", loaded, skipped);
    else if (skipped) snprintf(output, limit, "loaded %d task(s) (%d skipped)", loaded, skipped);
    else snprintf(output, limit, "loaded %d task(s)", loaded);
}

/* ------------------------- toolkit definition ------------------------- */

static const claw_tool tools[] = {
    {
        .name = "sched_add",
        .description = "Schedule a one-shot task: after delay_seconds the task text is sent to the assistant (as a system round). Relative delay, minimum 1 second.",
        .parameters = "{\"type\":\"object\",\"properties\":{"
                      "\"delay_seconds\":{\"type\":\"integer\",\"description\":\"Delay before firing in seconds (min 1)\"},"
                      "\"task\":{\"type\":\"string\",\"description\":\"Text handed to the assistant when it fires\"}},"
                      "\"required\":[\"delay_seconds\",\"task\"]}",
        .tool = claw_sched_add
    },
    {
        .name = "sched_list",
        .description = "List this profile's pending scheduled tasks with their 1-based index (the index is used by sched_cancel).",
        .parameters = "{\"type\":\"object\",\"properties\":{}}",
        .tool = claw_sched_list
    },
    {
        .name = "sched_cancel",
        .description = "Cancel a pending scheduled task by the 1-based index shown in sched_list.",
        .parameters = "{\"type\":\"object\",\"properties\":{"
                      "\"index\":{\"type\":\"integer\",\"description\":\"1-based index from sched_list\"}},"
                      "\"required\":[\"index\"]}",
        .tool = claw_sched_cancel
    },
    {
        .name = "sched_load",
        .description = "Load scheduled tasks from scheduler.json in the profile work directory. "
                       "Expected JSON: {\"tasks\":[{\"delay_seconds\":N,\"task\":\"...\"}]}. "
                       "Duplicates and overflow are skipped.",
        .parameters = "{\"type\":\"object\",\"properties\":{}}",
        .tool = claw_sched_load
    }
};

static const claw_toolkit tk = {
    .count = sizeof(tools) / sizeof(tools[0]),
    .name = "Scheduler",
    .tools = tools
};

char toolkit_scheduler_register(void){
    sched_start();
    return claw_toolkit_register(&tk);
}
