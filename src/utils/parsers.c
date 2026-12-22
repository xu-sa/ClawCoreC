#include <ccoreAPI.h>
#include <ccoreUtils.h>
#include <stdlib.h>
#include <string.h>
#include <jsmn.h>      /* used by claw_util_llm_parser() only */
#include <cJSON.h>
#include <stdio.h>

/* ======================================================================
 * LLM chat response parser (jsmn, in-place, no allocations)
 * ====================================================================== */
#define MAXTOKEN 256
static const char* keys[]={
    "role",
    "content",
    "reasoning_content",
    "tool_calls",
    "finish_reason",
    "prompt_tokens",
    "completion_tokens"
};

enum{
    ROLE,
    CONTENT,
    REASONING_CONTENT,
    TOOL_CALLS,
    FINISH_REASON,
    PROMPT_TOKENS,
    COMPLETION_TOKENS
}TokenName;

static jsmntok_t tokens[MAXTOKEN]={0};

extern GeneralMutex ClawMutex2;

char claw_util_llm_parser(char *payload, claw_msg *output)
{
    if(!ClawMutex2)MUTEX_CREATE(ClawMutex2);
    MUTEX_LOCK(ClawMutex2);
    if (!payload || !output) goto fail;
    memset(output, 0, sizeof(*output));
    output->type=claw_message_type_llm;
    size_t len = strlen(payload);

    char** key=(char**)keys+0;
    unsigned int keylen=strlen(*key);

    if (len == 0) goto fail;
    jsmn_parser parser;
    jsmn_init(&parser);
    int r = jsmn_parse(&parser, payload, len, tokens,MAXTOKEN);
    if (
        (r <= 0 && r!=-2 )||
        tokens[0].type != JSMN_OBJECT
    ) goto fail;
    for(char** key=(char**)keys;key<(char**)keys+7;key++){
        keylen=strlen(*key);
    for (jsmntok_t* token = tokens; token < tokens+r; token+=1)
    {
        if(
            token->type == JSMN_STRING &&
            (size_t)(token->end - token->start) == keylen &&
            strncmp(payload + token->start, *key, keylen) == 0
        ){
            jsmntok_t* value=token+1;
            payload[value->end]='\0';
            switch (key-(char**)keys)
            {
            case ROLE:
                // output->type=claw_message_type_llm;
                break;
            case CONTENT:
                output->content=payload+value->start;
                break;
            case TOOL_CALLS:
                output->llm.llm_toolcall=payload+value->start;
                break;
            case REASONING_CONTENT:
                /* reasoning_content can be null when thinking mode is off */
                // if (value->type == JSMN_STRING)
                //     output->llm.llm_reasoning=payload+value->start;
                break;
            case FINISH_REASON:
                output->llm.finsih_reason=payload+value->start;
                break;
            case PROMPT_TOKENS:
                output->llm.tokenin=atoi(payload+value->start);
                break;
            case COMPLETION_TOKENS:
                output->llm.tokenout=atoi(payload+value->start);
                break;
            }
            break;
        }
    }
    }
    output->content=claw_json_unescape(output->content);
    // if(output->llm.llm_reasoning)
    //     output->llm.llm_reasoning=claw_json_unescape(output->llm.llm_reasoning);
    MUTEX_UNLOCK(ClawMutex2);
    return output->content==NULL?ClawError:ClawOK;
fail:
    MUTEX_UNLOCK(ClawMutex2);
    // ClawPrint("\n\nError Payload : %s\n\n",payload);
    return ClawError;
}

/* ======================================================================
 * Small cJSON helpers shared by the model-list and balance parsers.
 * Both responses are small documents, so cJSON is used instead of the
 * hand-written jsmn tree walkers (simpler, safer, easier to extend).
 * ====================================================================== */

/* String member of an object, or NULL when missing / not a string. */
static const char* json_str(cJSON* obj, const char* key)
{
    cJSON* v = cJSON_GetObjectItem(obj, key);
    return (cJSON_IsString(v) && v->valuestring) ? v->valuestring : NULL;
}

/* Unsigned integer member: accepts JSON number or numeric string.
 * Missing/invalid/negative values return 0. */
static unsigned int json_uint(cJSON* obj, const char* key)
{
    cJSON* v = cJSON_GetObjectItem(obj, key);
    if (!v) return 0;
    if (cJSON_IsNumber(v)) {
        if (v->valuedouble <= 0) return 0;
        if (v->valuedouble > 4294967295.0) return 0xFFFFFFFFu;
        return (unsigned int)v->valuedouble;
    }
    if (cJSON_IsString(v) && v->valuestring) {
        long n = strtol(v->valuestring, NULL, 10);
        return n > 0 ? (unsigned int)n : 0;
    }
    return 0;
}

/* Floating point member: accepts JSON number or numeric string. */
static double json_double(cJSON* obj, const char* key)
{
    cJSON* v = cJSON_GetObjectItem(obj, key);
    if (!v) return 0.0;
    if (cJSON_IsNumber(v)) return v->valuedouble;
    if (cJSON_IsString(v) && v->valuestring) return strtod(v->valuestring, NULL);
    return 0.0;
}

/* Heap copy of a string (portable replacement for strdup). */
static char* json_strdup(const char* s)
{
    size_t n = strlen(s);
    char* p = (char*)malloc(n + 1);
    if (!p) return NULL;
    memcpy(p, s, n + 1);
    return p;
}

/* ======================================================================
 * Model list parser (cJSON)
 *
 * Supported root shapes:
 *   [ {...}, ... ]                      plain array
 *   { "data":   [ {...}, ... ] }        OpenAI / DeepSeek / Moonshot / xAI / ...
 *   { "models": [ {...}, ... ] }        legacy / proxy style
 *
 * Per entry:
 *   id (or name)                        model name (must be a non-empty string)
 *   context_length (or context_window)  context window in tokens
 *   modality (optional, default INPUT_TEXT|OUTPUT_TEXT):
 *     architecture.input_modalities[]   "text" / "image"    (OpenRouter)
 *     architecture.output_modalities[]
 *     input_modalities[] / output_modalities[]              (top-level variant)
 *     architecture.modality or modality                     ("text+image->text")
 *
 * Adding a new dialect: add the enum value in ccoreUtils.h, then extend
 * model_entry_modality() below.
 * ====================================================================== */

static cJSON* model_root_array(cJSON* root)
{
    if (cJSON_IsArray(root)) return root;
    if (!cJSON_IsObject(root)) return NULL;
    cJSON* arr = cJSON_GetObjectItem(root, "data");
    if (cJSON_IsArray(arr)) return arr;
    arr = cJSON_GetObjectItem(root, "models");
    if (cJSON_IsArray(arr)) return arr;
    return NULL;
}

static int json_array_has_str(cJSON* arr, const char* s)
{
    if (!cJSON_IsArray(arr)) return 0;
    cJSON* item = NULL;
    cJSON_ArrayForEach(item, arr) {
        if (cJSON_IsString(item) && item->valuestring &&
            strcmp(item->valuestring, s) == 0)
            return 1;
    }
    return 0;
}

/* Add modality bits from "input_modalities"/"output_modalities" arrays of obj. */
static char model_array_modality(cJSON* obj, char mod)
{
    cJSON* in  = cJSON_GetObjectItem(obj, "input_modalities");
    cJSON* out = cJSON_GetObjectItem(obj, "output_modalities");
    if (json_array_has_str(in, "text"))  mod |= CLAW_MODALITY_INPUT_TEXT;
    if (json_array_has_str(in, "image")) mod |= CLAW_MODALITY_INPUT_IMAGE;
    if (json_array_has_str(out, "text")) mod |= CLAW_MODALITY_OUTPUT_TEXT;
    if (json_array_has_str(out, "image"))mod |= CLAW_MODALITY_OUTPUT_IMAGE;
    return mod;
}

/* Parse one side (tokens separated by '+') of a modality string such as
 * "text+image->text" between [begin, end). */
static char model_side_modality(const char* begin, const char* end, int output)
{
    char mod = 0;
    const char* p = begin;
    while (p < end) {
        while (p < end && (*p == ' ' || *p == '\t')) p++;
        const char* tok = p;
        while (p < end && *p != '+') p++;
        size_t len = (size_t)(p - tok);
        while (len > 0 && (tok[len - 1] == ' ' || tok[len - 1] == '\t')) len--;
        if (len == 4 && strncmp(tok, "text", 4) == 0)
            mod |= output ? CLAW_MODALITY_OUTPUT_TEXT : CLAW_MODALITY_INPUT_TEXT;
        else if (len == 5 && strncmp(tok, "image", 5) == 0)
            mod |= output ? CLAW_MODALITY_OUTPUT_IMAGE : CLAW_MODALITY_INPUT_IMAGE;
        if (p < end) p++;               /* skip '+' */
    }
    return mod;
}

/* Parse a "input->output" modality string (e.g. "text+image->text"). */
static char model_string_modality(const char* s)
{
    if (!s) return 0;
    const char* arrow = strstr(s, "->");
    if (!arrow) return 0;
    return (char)(model_side_modality(s, arrow, 0) |
                  model_side_modality(arrow + 2, s + strlen(s), 1));
}

/* Extract CLAW_MODALITY_* bits from an entry; sources in priority order:
 *   1. architecture.input_modalities / output_modalities arrays
 *   2. top-level input_modalities / output_modalities arrays
 *   3. architecture.modality / top-level modality string ("text+image->text")
 * Returns 0 when the entry carries no modality information. */
static char model_entry_modality(cJSON* entry)
{
    char mod = 0;
    cJSON* arch = cJSON_GetObjectItem(entry, "architecture");
    if (cJSON_IsObject(arch))
        mod = model_array_modality(arch, mod);
    if (!mod)
        mod = model_array_modality(entry, mod);
    if (!mod) {
        const char* s = NULL;
        if (cJSON_IsObject(arch)) s = json_str(arch, "modality");
        if (!s) s = json_str(entry, "modality");
        if (s) mod = model_string_modality(s);
    }
    return mod;
}

void claw_util_model_free(ClawModel* outputs, int count)
{
    if (!outputs) return;
    for (int i = 0; i < count; i++) {
        free(outputs[i].name);
        outputs[i].name = NULL;
    }
}

/* Returns the number of models stored (<= max), or -1 on parse error.
 * Name strings are heap-allocated; release with claw_util_model_free().
 * On failure (-1) any names already allocated by this call are released. */
int claw_util_model_parser(const char* payload, ClawModel* outputs, int max, unsigned char dialect)
{
    (void)dialect;   /* modality fields are auto-detected across dialects */
    if (!payload || !outputs || max <= 0) return -1;

    cJSON* root = cJSON_Parse(payload);
    if (!root) return -1;

    cJSON* arr = model_root_array(root);
    if (!arr) {
        cJSON_Delete(root);
        return -1;
    }
    int n = 0;
    cJSON* entry = NULL;
    cJSON_ArrayForEach(entry, arr) {
        if (n >= max) break;
        if (!cJSON_IsObject(entry)) continue;

        /* Name: prefer "id", fall back to "name" (must be non-empty). */
        const char* name = json_str(entry, "id");
        if (!name || !name[0]) name = json_str(entry, "name");
        if (!name || !name[0]) continue;

        char* copy = json_strdup(name);
        if (!copy) {
            claw_util_model_free(outputs, n);
            cJSON_Delete(root);
            return -1;
        }

        ClawModel* m = &outputs[n];
        m->name = copy;
        m->Modality = 0;
        m->WindowSize = json_uint(entry, "context_length");
        if (!m->WindowSize) m->WindowSize = json_uint(entry, "context_window");

        char mod = model_entry_modality(entry);
        if (mod) m->Modality = mod;
        n++;
    }

    cJSON_Delete(root);
    return n;
}

/* ======================================================================
 * Balance parser (cJSON)
 *
 * Each provider returns a small JSON document with its own layout; the
 * per-dialect functions below normalise it into ClawBalance:
 *   DEEPSEEK            is_available, balance_infos[0].{currency,
 *                       total_balance, granted_balance, topped_up_balance}
 *   OPENROUTER_CREDITS  data.{total_credits, total_usage}
 *   SILICONFLOW         data.{totalBalance, balance, chargeBalance} (CNY)
 *   MOONSHOT            data.{available_balance, voucher_balance,
 *                       cash_balance} (CNY)
 *
 * Adding a new dialect: add the enum value in ccoreUtils.h + a parser
 * function + one `case` in claw_util_balance_parser().
 * ====================================================================== */

static void balance_set_currency(ClawBalance* b, const char* cur)
{
    if (!cur || !cur[0]) return;
    snprintf(b->currency, sizeof b->currency, "%s", cur);
    b->has_currency = 1;
}

static char balance_parse_deepseek(cJSON* root, ClawBalance* b)
{
    cJSON* avail = cJSON_GetObjectItem(root, "is_available");
    if (cJSON_IsBool(avail)) b->available = cJSON_IsTrue(avail) ? 1 : 0;

    cJSON* infos = cJSON_GetObjectItem(root, "balance_infos");
    cJSON* info = cJSON_IsArray(infos) ? cJSON_GetArrayItem(infos, 0) : NULL;
    if (!cJSON_IsObject(info)) return ClawError;

    balance_set_currency(b, json_str(info, "currency"));
    b->total = json_double(info, "total_balance");
    b->granted = json_double(info, "granted_balance");
    b->topped_up = json_double(info, "topped_up_balance");
    return ClawOK;
}

static char balance_parse_openrouter(cJSON* root, ClawBalance* b)
{
    cJSON* data = cJSON_GetObjectItem(root, "data");
    if (!cJSON_IsObject(data)) return ClawError;

    b->total = json_double(data, "total_credits");
    b->used = json_double(data, "total_usage");
    return ClawOK;
}

static char balance_parse_siliconflow(cJSON* root, ClawBalance* b)
{
    cJSON* data = cJSON_GetObjectItem(root, "data");
    if (!cJSON_IsObject(data)) return ClawError;

    b->total = json_double(data, "totalBalance");
    b->granted = json_double(data, "balance");
    b->topped_up = json_double(data, "chargeBalance");
    balance_set_currency(b, "CNY");
    return ClawOK;
}

static char balance_parse_moonshot(cJSON* root, ClawBalance* b)
{
    cJSON* data = cJSON_GetObjectItem(root, "data");
    if (!cJSON_IsObject(data)) return ClawError;

    b->total = json_double(data, "available_balance");
    b->granted = json_double(data, "voucher_balance");
    b->topped_up = json_double(data, "cash_balance");
    balance_set_currency(b, "CNY");
    return ClawOK;
}

char claw_util_balance_parser(const char* payload, unsigned char dialect, ClawBalance* output)
{
    if (!payload || !output) return ClawError;
    memset(output, 0, sizeof(*output));
    output->available = 1;

    cJSON* root = cJSON_Parse(payload);
    if (!root) return ClawError;

    char rc;
    switch (dialect) {
    case CLAW_BALANCE_DEEPSEEK:           rc = balance_parse_deepseek(root, output);   break;
    case CLAW_BALANCE_OPENROUTER_CREDITS: rc = balance_parse_openrouter(root, output); break;
    case CLAW_BALANCE_SILICONFLOW:        rc = balance_parse_siliconflow(root, output);break;
    case CLAW_BALANCE_MOONSHOT:           rc = balance_parse_moonshot(root, output);   break;
    default:                              rc = ClawError;                             break;
    }

    cJSON_Delete(root);
    return rc;
}
