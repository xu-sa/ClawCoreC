#ifndef CCOREUTILS_H
#define CCOREUTILS_H
#include <ccoreAPI.h>
#define ClawPrint(...) do { \
    char __buf__[20]={0};\
    claw_time_prefix(__buf__,20);\
    fprintf(stdout, "[%s-%s]: ",__buf__, __func__); \
    fprintf(stdout, __VA_ARGS__);\
    fflush(stdout);\
} while (0)

typedef struct 
{
    char* tool_id;
    char* content;
    struct
    {
        char* llm_reasoning;
        char* llm_toolcall;
        char* finsih_reason;
        unsigned int tokenin;
        unsigned int tokenout;
    }llm;
    struct 
    {
        char* user_id;
        char* user_img;
    }user;
    char type;

}claw_msg;
typedef enum{
    claw_round_state_OK,
    claw_round_state_END,
    claw_round_state_Unknown,
    claw_round_state_ToolFalse,
    claw_round_state_ToolOutput,
    
    claw_round_state_NoMem,
    claw_round_state_NoInternet,
    claw_round_state_FalsePayload
}claw_round_state;
typedef enum{
    claw_message_type_empty,
    claw_message_type_system,
    claw_message_type_user,
    claw_message_type_llm,
    claw_message_type_tool
}claw_message_type;
typedef claw_toolkit** claw_toolkit_iterator; 


char claw_AddMsg(claw_profile* pf,claw_msg* msg);
char claw_GetMsg(claw_profile* pf,unsigned int index,claw_msg* output);
char* Claw_Command(claw_profile* pf, const char* input);
char Claw_CleanUp(claw_profile* pf,char flag);

claw_tool* claw_tool_find(claw_profile* pf,char* name);
claw_toolkit_iterator claw_toolkit_find(  claw_toolkit** Base,unsigned char Sz,char* name);
char claw_tool_iterate(claw_toolkit** Base,unsigned char TkSz,unsigned char *AtKit,unsigned char* AtTool);

#ifndef PLATFORM_MACRO
#define PLATFORM_MACRO
#include <stdlib.h>
#include <string.h>
#define CLAW_MALLOC(size)       malloc(size)
#define CLAW_CALLOC(n, size)    calloc((n), (size))
#define CLAW_REALLOC(ptr, size) realloc((ptr), (size))
#define CLAW_FREE(ptr)          free(ptr)
static inline char* CLAW_STRDUP(const char* s){
    size_t n = strlen(s) + 1;
    char* p = (char*)CLAW_MALLOC(n);
    if (p) memcpy(p, s, n);
    return p;
}

#ifdef CLAW_LINUX
#include <pthread.h>
#include <semaphore.h>

#define MUTEX_CREATE(x) do {pthread_mutex_t *m = malloc(sizeof(*m));if (m) pthread_mutex_init(m, NULL);(x) = m;} while (0)
#define MUTEX_LOCK(x)   do { if ((x)) pthread_mutex_lock((pthread_mutex_t *)(x)); } while (0)
#define MUTEX_UNLOCK(x) do { if ((x)) pthread_mutex_unlock((pthread_mutex_t *)(x)); } while (0)
#define MUTEX_DESTROY(x) do { if ((x)) { pthread_mutex_destroy((pthread_mutex_t *)(x)); free(x); (x) = NULL; } } while (0)

#define SEM_CREATE(x, queue, start) do {(x) = malloc(sizeof(sem_t));if ((x)) sem_init((sem_t *)(x), 0, (start));} while (0)
#define SEM_WAIT(x)     do { if ((x)) sem_wait((sem_t *)(x)); } while (0)
#define SEM_POST(x)     do { if ((x)) sem_post((sem_t *)(x)); } while (0)
#define SEM_DESTROY(x)   do { if ((x)) { sem_destroy((sem_t *)(x)); free(x); (x) = NULL; } } while (0)

#define ClawMainLoop(name,parameter) void* name(void* parameter)
#define THREAD_CREATE(x, fn, arg) if(!x)do { \
    pthread_t *_t = (pthread_t *)malloc(sizeof(pthread_t)); \
    if (_t && pthread_create(_t, NULL, (fn), (arg)) == 0) { (x) = (void *)_t; } \
    else { free(_t); (x) = NULL; } \
} while (0)
#define THREAD_JOIN(x)    do { if ((x)) { pthread_join(*(pthread_t *)(x), NULL); free(x); (x) = NULL; } } while (0)
#define THREAD_DETACH(x)  do { if ((x)) { pthread_detach(*(pthread_t *)(x)); free(x); (x) = NULL; } } while (0)
#define THREAD_DESTROY(x) do { if ((x)) { free(x); (x) = NULL; } } while (0)

typedef pthread_mutex_t *GeneralMutex;
#elif CLAW_WINDOWS
#include <winsock2.h>
#include <windows.h>
#include <process.h>

#define SEM_CREATE(x, queue, start) \
    do { (x) = (void *)CreateSemaphore(NULL, (start), (queue), NULL); } while (0)
#define MUTEX_CREATE(x) \
    do { (x) = (void *)CreateMutex(NULL, FALSE, NULL); } while (0)
#define SEM_WAIT(x)     do { if ((x)) WaitForSingleObject((HANDLE)(x), INFINITE); } while (0)
#define SEM_POST(x)     do { if ((x)) ReleaseSemaphore((HANDLE)(x), 1, NULL); } while (0)
#define MUTEX_LOCK(x)   do { if ((x)) WaitForSingleObject((HANDLE)(x), INFINITE); } while (0)
#define MUTEX_UNLOCK(x) do { if ((x)) ReleaseMutex((HANDLE)(x)); } while (0)
#define SEM_DESTROY(x)   do { if ((x)) { CloseHandle((HANDLE)(x)); (x) = NULL; } } while (0)
#define MUTEX_DESTROY(x) SEM_DESTROY(x)

#define ClawMainLoop(name, parameter) DWORD WINAPI name(LPVOID parameter)
#define THREAD_CREATE(x, fn, arg) do { \
    (x) = (void *)CreateThread(NULL, 0, (fn), (arg), 0, NULL); \
} while (0)
#define THREAD_JOIN(x)    do { if ((x)) { WaitForSingleObject((HANDLE)(x), INFINITE); CloseHandle((HANDLE)(x)); (x) = NULL; } } while (0)
#define THREAD_DETACH(x)  do { if ((x)) { CloseHandle((HANDLE)(x)); (x) = NULL; } } while (0)
#define THREAD_DESTROY(x) THREAD_DETACH(x)

typedef HANDLE GeneralMutex; 
#elif CLAW_ESP32
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "sdkconfig.h"
#include "esp_heap_caps.h"
#ifdef CONFIG_SPIRAM
#undef CLAW_MALLOC
#undef CLAW_CALLOC
#undef CLAW_REALLOC
#undef CLAW_FREE
#define CLAW_HEAP_CAPS          (MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT)
#define CLAW_MALLOC(size)       heap_caps_malloc((size), CLAW_HEAP_CAPS)
#define CLAW_CALLOC(n, size)    heap_caps_calloc((n), (size), CLAW_HEAP_CAPS)
#define CLAW_REALLOC(ptr, size) heap_caps_realloc((ptr), (size), CLAW_HEAP_CAPS)
#define CLAW_FREE(ptr)          heap_caps_free(ptr)
#endif

#define SEM_CREATE(x, queue, start) \
    do { (x) = (void *)xSemaphoreCreateCounting((queue), (start)); } while (0)
#define MUTEX_CREATE(x) \
    do { (x) = (void *)xSemaphoreCreateMutex(); } while (0)
#define SEM_WAIT(x)     do { if ((x)) xSemaphoreTake((SemaphoreHandle_t)(x), portMAX_DELAY); } while (0)
#define SEM_POST(x)     do { if ((x)) xSemaphoreGive((SemaphoreHandle_t)(x)); } while (0)
#define MUTEX_LOCK(x)   do { if ((x)) xSemaphoreTake((SemaphoreHandle_t)(x), portMAX_DELAY); } while (0)
#define MUTEX_UNLOCK(x) do { if ((x)) xSemaphoreGive((SemaphoreHandle_t)(x)); } while (0)
#define SEM_DESTROY(x)   do { if ((x)) { vSemaphoreDelete((SemaphoreHandle_t)(x)); (x) = NULL; } } while (0)
#define MUTEX_DESTROY(x) SEM_DESTROY(x)

#define ClawMainLoop(name, parameter) void name(void *parameter)
#ifndef CLAW_THREAD_STACK
#define CLAW_THREAD_STACK    4096
#endif
#define CLAW_THREAD_NAMETAG "ClawThread"
#ifndef CLAW_THREAD_PRIORITY
#define CLAW_THREAD_PRIORITY 5
#endif
#define THREAD_CREATE(x, fn, arg) do { \
    TaskHandle_t _t = NULL; \
    if (xTaskCreate((TaskFunction_t)(fn),CLAW_THREAD_NAMETAG, CLAW_THREAD_STACK, (arg), CLAW_THREAD_PRIORITY, &_t) == pdPASS) \
        (x) = (void *)_t; \
    else (x) = NULL; \
} while (0)
#define THREAD_JOIN(x)    do { (void)(x); } while (0)
#define THREAD_DETACH(x)  do { (void)(x); } while (0)
#define THREAD_DESTROY(x) do { if ((x)) { vTaskDelete((TaskHandle_t)(x)); (x) = NULL; } } while (0)

typedef SemaphoreHandle_t GeneralMutex; 
#else
// #error "Claw: undefined platform, define CLAW_LINUX / CLAW_WINDOWS / CLAW_ESP32"
#endif
#endif


/* ------------------------------------------------------------------
* LLM provider metadata (defined in Ccoredata.c)
*
* Providers differ in more than their URL: some expose /models, some
 * expose a balance endpoint, and the JSON shape of those endpoints
 * differs.  The table therefore declares capabilities ("caps") and a
 * *dialect* for each response kind.  The command layer and parsers
 * dispatch on the dialect, not on the provider name, so adding a
 * provider that speaks an existing dialect is a one-line table change.
 *
 * API keys are always sent the OpenAI way (Authorization: Bearer);
 * Anthropic's x-api-key / Gemini's ?key= are not supported.
 * ------------------------------------------------------------------ */
#define CLAW_CAP_MODELS  0x01u
#define CLAW_CAP_BALANCE 0x02u

typedef enum {
    CLAW_MODELS_OPENAI = 0,   /* {"data":[{"id":"..."}]} — DeepSeek/OpenAI/Moonshot/SiliconFlow/... */
    CLAW_MODELS_OPENROUTER    /* data[].id + context_length + architecture.{input,output}_modalities */
} ClawModelsDialect;

typedef enum {
    CLAW_BALANCE_UNSUPPORTED = 0,
    CLAW_BALANCE_DEEPSEEK,
    CLAW_BALANCE_OPENROUTER_CREDITS,
    CLAW_BALANCE_SILICONFLOW,
    CLAW_BALANCE_MOONSHOT
} ClawBalanceDialect;

typedef struct {
    const char* name;
    const char* chat_url;
    const char* models_url;     /* NULL when unsupported */
    const char* balance_url;    /* NULL when unsupported */
    unsigned short caps;        /* CLAW_CAP_* */
    unsigned char models_dialect;
    unsigned char balance_dialect;
} ClawProvider;
#define cmd_provider(pf) claw_provider_get((unsigned char)pf->llm.Provider)
const ClawProvider* claw_provider_get(unsigned char index);
unsigned char claw_provider_count(void);

/* ClawModel.Modality bits */
#define CLAW_MODALITY_INPUT_TEXT   (1u << 0)
#define CLAW_MODALITY_INPUT_IMAGE  (1u << 1)
#define CLAW_MODALITY_OUTPUT_TEXT  (1u << 2)
#define CLAW_MODALITY_OUTPUT_IMAGE (1u << 3)

typedef struct{
    char* name;               /* heap-owned after claw_util_model_parser() */
    char Modality;            /* CLAW_MODALITY_* bits */
    unsigned int WindowSize;  /* context window in tokens, 0 = unknown */
}ClawModel;

/* Human-readable balance, normalised across the supported dialects. */
typedef struct {
    char available;           /* account/key reports itself usable */
    char has_currency;
    char currency[8];
    double total;             /* total/available balance */
    double granted;           /* granted/voucher part */
    double topped_up;         /* topped-up/cash/charged part */
    double used;              /* OpenRouter total_usage */
} ClawBalance;


//parsers.c

char claw_util_llm_parser(char *payload,   claw_msg *output);
/* Returns the number of models stored (<=max), or -1 on parse error.
* Name strings are heap-allocated; release with claw_util_model_free(). */
int  claw_util_model_parser(const char* payload, ClawModel* outputs, int max, unsigned char dialect);
void claw_util_model_free(ClawModel* outputs, int count);
char claw_util_balance_parser(const char* payload, unsigned char dialect, ClawBalance* output);

//JsonEscape.c
/* Return the escaped length (excluding NUL) of src as a JSON string value. */
unsigned int claw_json_escape_len(const char* src);
/* Escape src into dst (without surrounding quotes), NUL-terminated.
 * dst_size must be >= claw_json_escape_len(src) + 1; returns NULL if too small. */
char* claw_json_escape(const char* src, char* dst, unsigned int dst_size);
/* Decode JSON escape sequences (\n, \", \\, \uXXXX, ...) in place.
 * The result only shrinks, so src is modified and returned. */
char* claw_json_unescape(char* src);
/* UTF-8 helpers (also used by toolkits):
 * sanitize in place: drop an incomplete trailing sequence, replace other
 * invalid bytes with '?'; returns s. */
CCORE_API char* claw_utf8_sanitize(char* s);
/* Longest prefix of s (<= max_bytes) that ends on a UTF-8 character
 * boundary; use before "%.*s" truncation. */
CCORE_API unsigned int claw_utf8_valid_len(const char* s, unsigned int max_bytes);

//Toolexecutor.c
unsigned char claw_util_parseparam(void* r,claw_toolparameter* array,unsigned int Size);
char claw_util_toolexecute(claw_profile* pf,   claw_msg* msg);
//JsonBuilder.c
typedef struct {
    claw_profile* pf;
    unsigned int total;
    unsigned int sent;
    struct 
    {
        claw_msg Atmsg;
        unsigned int blk_idx; // current message index while in parser_state_msg
        unsigned int seg_off; // bytes already emitted of the current segment
        char code;            // current block type (parser_state_msg_start/msg/tool_start/tool/finished)
        unsigned char AtKit;           // current toolkit index while in parser_state_tool
        unsigned char seg;             // segment index within the current block
        unsigned char AtTool;
    }state;
    char numscratch[64];      // holds one formatted numeric segment while it is current
    char* esc;                // per-instance escaped string buffer (grown lazily, freed by caller)
    unsigned int esc_cap;     // allocated capacity of esc
} Claw_JsonBuilder_t;
void Claw_Utils_JsonBuilder_GetSize(Claw_JsonBuilder_t* t);
unsigned int Claw_Util_JsonBuilder_Build(char* dest,unsigned int bfsize,Claw_JsonBuilder_t* t);

//httphandler.c
/* POST to the profile's chat_url.
 * - stream_payload != NULL: stream the request body from the JsonBuilder
 *   (this call sets stream_payload->pf = pf and runs GetSize).
 * - stream_payload == NULL: send raw_payload as-is; when raw_payload is
 *   NULL or empty, an empty JSON object "{}" is sent.
 * *response receives the raw response body (caller frees); returns HTTP code. */
int claw_util_Httppost(claw_profile* pf, Claw_JsonBuilder_t* stream_payload,
                       const char* raw_payload, char**response);
int claw_util_Httpget(claw_profile* pf,const char *url, char **response);

//timestamp.c
#ifndef CLAW_TIMESTAMP_MAX
#define CLAW_TIMESTAMP_MAX 15
#endif

char* claw_time_prefix(char* buf, unsigned int size);


#endif
