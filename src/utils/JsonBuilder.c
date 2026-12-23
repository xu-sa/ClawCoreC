#include <stdlib.h>
#include <string.h>
#include <stdio.h>

#include <CCoreMem.h>
#include <ccoreAPI.h>
#include <ccoreUtils.h>

typedef enum {
    parser_state_msg_start,
    parser_state_msg,
    parser_state_tool_start,
    parser_state_tool,
    parser_state_finished
} parser_state;

typedef struct {
    const char* ptr;
    unsigned int len;
} ClawJsonSeg;

#define LIT(out_, str_)   do { (out_)->ptr = (str_); (out_)->len = (unsigned int)strlen(str_); } while (0)
/* Raw field: already JSON structure (tool_calls / parameters), no escaping. */
#define FIELD(out_, str_) do { const char* _s = (str_) ? (str_) : ""; (out_)->ptr = _s; (out_)->len = (unsigned int)strlen(_s); } while (0)
#define NUM(t_, out_, fmt_, val_) do { \
    int _n = snprintf((t_)->numscratch, sizeof((t_)->numscratch), (fmt_), (val_)); \
    (out_)->ptr = (t_)->numscratch; \
    (out_)->len = (unsigned int)(_n > 0 ? _n : 0); \
} while (0)

/* Escape one JSON string value into the per-instance t->esc buffer.
 * Fast path: if nothing needs escaping, point directly at the source, so
 * large base64 images / plain text cause no allocation or copy. Peak memory
 * is only the largest single escaped field, never the whole payload. */
static void FieldEsc(Claw_JsonBuilder_t* t, ClawJsonSeg* out, const char* s)
{
    if (!s) { out->ptr = ""; out->len = 0; return; }
    unsigned int len = (unsigned int)strlen(s);
    unsigned int need = claw_json_escape_len(s);
    if (need == len) {
        out->ptr = s;
        out->len = len;
        return;
    }
    if (need + 1 > t->esc_cap) {
        unsigned int cap = t->esc_cap ? t->esc_cap : 64;
        while (cap < need + 1) {
            if (cap > 0x7FFFFFFFu) { cap = need + 1; break; }
            cap <<= 1;
        }
        char* nd = (char*)CLAW_REALLOC(t->esc, cap);
        if (!nd) { out->ptr = ""; out->len = 0; return; }
        t->esc = nd;
        t->esc_cap = cap;
    }
    if (!claw_json_escape(s, t->esc, t->esc_cap)) {
        out->ptr = "";
        out->len = 0;
        return;
    }
    out->ptr = t->esc;
    out->len = need;
}
#define FIELD_ESC(out_, str_) FieldEsc(t, (out_), (str_))

static const char* ReasoningEffortStr(char v)
{
    switch (v) {
    case 1: return "low";
    case 2: return "high";
    case 3: return "high";
    default: return NULL;
    }
}

static void OptField(Claw_JsonBuilder_t* t, ClawJsonSeg* out, const char* name, const char* value)
{
    if (value) {
        int n = snprintf(t->numscratch, sizeof t->numscratch, ",\"%s\":\"%s\"", name, value);
        out->ptr = t->numscratch;
        out->len = (unsigned int)(n > 0 ? n : 0);
    } else {
        out->ptr = "";
        out->len = 0;
    }
}

static int HeaderSegment(Claw_JsonBuilder_t* t, unsigned int idx, ClawJsonSeg* out)
{
    switch (idx) {
    case 0:  LIT(out, "{\"max_tokens\":"); return 1;
    case 1:  NUM(t, out, "%d", (int)t->pf->parameter.max_tokens); return 1;
    case 2:  LIT(out, ",\"model\":\""); return 1;
    case 3:  FIELD_ESC(out, t->pf->llm.model); return 1;
    case 4:  LIT(out, "\",\"temperature\":"); return 1;
    case 5:  NUM(t, out, "%.2f", (double)t->pf->parameter.temperature); return 1;
    case 6:  LIT(out, ",\"top_p\":"); return 1;
    case 7:  NUM(t, out, "%.2f", (double)t->pf->parameter.top_p); return 1;
    case 8:
             OptField(t, out, "tool_choice",
                      t->pf->ToolkitCount ? (t->pf->parameter.tool_choice ? "auto" : "none") : NULL);
             return 1;
    case 9:  OptField(t, out, "reasoning_effort",
                      ReasoningEffortStr(t->pf->parameter.ReasoningEffort));
             return 1;
    case 10: LIT(out, ",\"stream\":"); return 1;
    case 11: LIT(out, t->pf->parameter.stream ? "true" : "false"); return 1;
    case 12: LIT(out, ",\"messages\":[{\"role\":\"system\",\"content\":\""); return 1;
    case 13: FIELD_ESC(out, t->pf->parameter.SystemPrompt ? t->pf->parameter.SystemPrompt : CLAW_PROMPT_DEFAULT); return 1;
    case 14: LIT(out, "\"}"); return 1;
    default: return 0;
    }
}

static int MsgSegment(Claw_JsonBuilder_t* t, unsigned int idx, ClawJsonSeg* out)
{
    claw_msg* msg = &t->state.Atmsg;
    switch (msg->type) {
    case claw_message_type_llm:
        if (msg->llm.llm_toolcall) {
            switch (idx) {
            case 0: LIT(out, ",{\"role\":\"assistant\",\"content\":\""); return 1;
            case 1: FIELD_ESC(out, msg->content); return 1;
            case 2:
                if (msg->llm.llm_reasoning && msg->llm.llm_reasoning[0])
                    LIT(out, "\",\"reasoning_content\":\"");
                else
                    LIT(out, "");
                return 1;
            case 3:
                if (msg->llm.llm_reasoning && msg->llm.llm_reasoning[0])
                    FIELD_ESC(out, msg->llm.llm_reasoning);
                else
                    LIT(out, "");
                return 1;
            case 4: LIT(out, "\",\"tool_calls\":"); return 1;
            case 5: FIELD(out, msg->llm.llm_toolcall); return 1; /* raw JSON array */
            case 6: LIT(out, "}"); return 1;
            default: return 0;
            }
        } else {
            switch (idx) {
            case 0: LIT(out, ",{\"role\":\"assistant\",\"content\":\""); return 1;
            case 1: FIELD_ESC(out, msg->content); return 1;
            case 2:
                if (msg->llm.llm_reasoning && msg->llm.llm_reasoning[0])
                    LIT(out, "\",\"reasoning_content\":\"");
                else
                    LIT(out, "");
                return 1;
            case 3:
                if (msg->llm.llm_reasoning && msg->llm.llm_reasoning[0])
                    FIELD_ESC(out, msg->llm.llm_reasoning);
                else
                    LIT(out, "");
                return 1;
            case 4: LIT(out, "\"}"); return 1;
            default: return 0;
            }
        }
    case claw_message_type_user:
        if (msg->user.user_img && msg->user.user_id) {
            switch (idx) {
            case 0: LIT(out, ",{\"role\":\"user\",\"name\":\""); return 1;
            case 1: FIELD_ESC(out, msg->user.user_id); return 1;
            case 2: LIT(out, "\",\"content\":[{\"type\":\"text\",\"text\":\""); return 1;
            case 3: FIELD_ESC(out, msg->content); return 1;
            case 4: LIT(out, "\"},{\"type\":\"image_url\",\"image_url\":{\"url\":\""); return 1;
            case 5: FIELD_ESC(out, msg->user.user_img); return 1;
            case 6: LIT(out, "\"}}]}"); return 1;
            default: return 0;
            }
        } else if (msg->user.user_img) {
            switch (idx) {
            case 0: LIT(out, ",{\"role\":\"user\",\"content\":[{\"type\":\"text\",\"text\":\""); return 1;
            case 1: FIELD_ESC(out, msg->content); return 1;
            case 2: LIT(out, "\"},{\"type\":\"image_url\",\"image_url\":{\"url\":\""); return 1;
            case 3: FIELD_ESC(out, msg->user.user_img); return 1;
            case 4: LIT(out, "\"}}]}"); return 1;
            default: return 0;
            }
        } else if (msg->user.user_id) {
            switch (idx) {
            case 0: LIT(out, ",{\"role\":\"user\",\"name\":\""); return 1;
            case 1: FIELD_ESC(out, msg->user.user_id); return 1;
            case 2: LIT(out, "\",\"content\":\""); return 1;
            case 3: FIELD_ESC(out, msg->content); return 1;
            case 4: LIT(out, "\"}"); return 1;
            default: return 0;
            }
        } else {
            switch (idx) {
            case 0: LIT(out, ",{\"role\":\"user\",\"content\":\""); return 1;
            case 1: FIELD_ESC(out, msg->content); return 1;
            case 2: LIT(out, "\"}"); return 1;
            default: return 0;
            }
        }
    case claw_message_type_tool:
        switch (idx) {
        case 0: LIT(out, ",{\"role\":\"tool\",\"tool_call_id\":\""); return 1;
        case 1: FIELD_ESC(out, msg->tool_id); return 1;
        case 2: LIT(out, "\",\"content\":\""); return 1;
        case 3: FIELD_ESC(out, msg->content); return 1;
        case 4: LIT(out, "\"}"); return 1;
        default: return 0;
        }
    case claw_message_type_system:
        switch (idx) {
        case 0: LIT(out, ",{\"role\":\"system\",\"content\":\""); return 1;
        case 1: FIELD_ESC(out, msg->content); return 1;
        case 2: LIT(out, "\"}"); return 1;
        default: return 0;
        }
    default:
        return 0;
    }
}

static int ToolSegment(Claw_JsonBuilder_t* t, unsigned int idx, ClawJsonSeg* out)
{
    const claw_tool* tool = t->pf->toolkits[t->state.AtKit]->tools + t->state.AtTool;
    switch (idx) {
    case 0: LIT(out, (t->state.AtKit == 0 && t->state.AtTool == 0
                     ? "{\"type\":\"function\",\"function\":{\"name\":\""
                     : ",{\"type\":\"function\",\"function\":{\"name\":\"")); return 1;
    case 1: FIELD_ESC(out, tool->name); return 1;
    case 2: LIT(out, "\",\"description\":\""); return 1;
    case 3: FIELD_ESC(out, tool->description); return 1;
    case 4: LIT(out, "\",\"parameters\":"); return 1;
    case 5: FIELD(out, tool->parameters); return 1; /* raw JSON schema object */
    case 6: LIT(out, "}}"); return 1;
    default: return 0;
    }
}

static int GetSegment(Claw_JsonBuilder_t* t, unsigned int idx, ClawJsonSeg* out)
{
    switch (t->state.code) {
    case parser_state_msg_start:
        return HeaderSegment(t, idx, out);
    case parser_state_msg:
        return MsgSegment(t, idx, out);
    case parser_state_tool_start:
        if (idx != 0) return 0;
        LIT(out, "],\"tools\":[");
        return 1;
    case parser_state_tool:
        return ToolSegment(t, idx, out);
    case parser_state_finished:
        if (idx != 0) return 0;
        LIT(out, "]}");
        return 1;
    default:
        return 0;
    }
}

static int AdvanceBlock(Claw_JsonBuilder_t* t)
{
    switch (t->state.code) {
    case parser_state_msg_start:
        t->state.code = parser_state_msg;
        t->state.blk_idx = 0;
        memset(&t->state.Atmsg, 0, sizeof(claw_msg));
        claw_GetMsg(t->pf, t->state.blk_idx, &t->state.Atmsg);
        break;
    case parser_state_msg:
        if (t->state.blk_idx + 1 >= t->pf->Memory->UseCount) {
            t->state.code = parser_state_tool_start;
        } else {
            t->state.blk_idx++;
            claw_GetMsg(t->pf, t->state.blk_idx, &t->state.Atmsg);
        }
        break;
    case parser_state_tool_start:
        if (t->pf->ToolkitCount != 0 || !t->pf->parameter.tool_choice) {
            t->state.AtKit = 0;
            t->state.AtTool = 0;
            if (t->pf->toolkits[t->state.AtKit] == NULL &&
                !claw_tool_iterate(t->pf->toolkits, CLAW_MAX_PROFILE_TOOLKITS,
                                   &t->state.AtKit, &t->state.AtTool))
                t->state.code = parser_state_finished;
            else
                t->state.code = parser_state_tool;
        } else {
            t->state.code = parser_state_finished;
        }
        break;
    case parser_state_tool:
        if (!claw_tool_iterate(t->pf->toolkits, CLAW_MAX_PROFILE_TOOLKITS,
                               &t->state.AtKit, &t->state.AtTool))
            t->state.code = parser_state_finished;
        break;
    case parser_state_finished:
        return 0;
    default:
        return 0;
    }
    t->state.seg = 0;
    t->state.seg_off = 0;
    return 1;
}

static void ResetWalker(Claw_JsonBuilder_t* t)
{
    t->state.code = parser_state_msg_start;
    t->state.blk_idx = 0;
    t->state.AtKit = 0;
    t->state.AtTool = 0;
    t->state.seg = 0;
    t->state.seg_off = 0;
}

void Claw_Utils_JsonBuilder_GetSize(Claw_JsonBuilder_t* t)
{
    if (!t) return;
    t->total = 0;
    t->sent = 0;
    ResetWalker(t);

    /* FieldEsc fills t->esc for one field at a time; drop any previous one. */
    if (t->esc) { CLAW_FREE(t->esc); t->esc = NULL; t->esc_cap = 0; }

    for (;;) {
        ClawJsonSeg s;
        if (!GetSegment(t, t->state.seg, &s)) {
            if (!AdvanceBlock(t)) break;
            continue;
        }
        t->total += s.len;
        t->state.seg++;
    }

    /* Size pass is done; Build() will re-escape each field as it streams it.
     * Free here so a caller that never reaches Build() does not leak. */
    if (t->esc) { CLAW_FREE(t->esc); t->esc = NULL; t->esc_cap = 0; }
    ResetWalker(t);
}

unsigned int Claw_Util_JsonBuilder_Build(char* buffer, unsigned int bfsize, Claw_JsonBuilder_t* t)
{
    if (!t || !buffer || bfsize == 0) return 0;
    unsigned int wrote = 0;
    while (wrote < bfsize) {
        ClawJsonSeg s;
        if (!GetSegment(t, t->state.seg, &s)) {
            if (!AdvanceBlock(t)) break;
            continue;
        }
        unsigned int space = bfsize - wrote;
        unsigned int rem = (t->state.seg_off < s.len) ? (s.len - t->state.seg_off) : 0;
        unsigned int n = rem < space ? rem : space;
        if (n) {
            memcpy(buffer + wrote, s.ptr + t->state.seg_off, n);
            wrote += n;
            t->state.seg_off += n;
        }
        if (t->state.seg_off >= s.len) {//move forward 
            t->state.seg_off = 0;
            t->state.seg++;
        }
    }
    /* Last segment "]}": once completely emitted, release the one-field
     * escape scratch so streaming leaves no allocation behind. */
    if (t->state.code == parser_state_finished && t->state.seg != 0 && t->esc) {
        CLAW_FREE(t->esc);
        t->esc = NULL;
        t->esc_cap = 0;
    }
    return wrote;
}
