#include <ccoreAPI.h>
#include <CCoreMem.h>
#include <ccoreUtils.h>
#include <stdlib.h>
#include <stdio.h>
#include <ctype.h>
#include <string.h>
#include <stdint.h>
#define CommandOutputmax 1024*3
#define parametermax 5
#define perparameter 120
#ifdef CLAW_ESP32
#define CLAW_MAX_FETCHED_MODELS 16
#else
#define CLAW_MAX_FETCHED_MODELS 32
#endif
static struct 
{
    char parameters[parametermax][perparameter];
    char Output[CommandOutputmax];
    const char* raw_input;
} ClawCommand;

extern GeneralMutex ClawMutex1;
extern claw_toolkit* ClawToolKits[];
extern unsigned char ClawToolKits_count;

// extern char claw_util_file_save_profile(claw_profile* pf, const char* arg, char* output, unsigned int OutputSize);
// extern char claw_util_file_load_profile(claw_profile* pf, const char* arg, char* output, unsigned int OutputSize);
// extern char claw_util_file_list_chat(claw_profile* pf, const char* arg, char* output, unsigned int OutputSize);
// extern char claw_util_file_save_chat(claw_profile* pf, const char* arg, char* output, unsigned int OutputSize);

static char cmd_help(claw_profile* pf, int argc, char argv[][perparameter]);
static char cmd_tool(claw_profile* pf, int argc, char argv[][perparameter]);
static char cmd_model(claw_profile* pf, int argc, char argv[][perparameter]);
static char cmd_balance(claw_profile* pf, int argc, char argv[][perparameter]);
static char cmd_profile(claw_profile* pf, int argc, char argv[][perparameter]);
static char cmd_context(claw_profile* pf, int argc, char argv[][perparameter]);

static const struct
{
    const char* name;
    const char* help;
    char (*run)(claw_profile* pf, int argc, char argv[][perparameter]);
}
CommandTable[] = {
    {"help",  "Show this help message", cmd_help},
    {"toolkit",
        "modify toolkits"
        "\n\tls - Show available toolkits"
        "\n\noff <name> - disable a toolkit for this profile"
        "\n\ton <name> - enable a toolkit for this profile" , cmd_tool
    },
    // {"model",
    //     "list models of the current provider"
    //     "\n\tls - fetch and list models (no cache is kept)", cmd_model
    // },
    {"fetch",
        "alias of '/model ls (deprecated) , list models of the current provider'", cmd_model
    },
    {"balance",
        "show the account balance of the current provider"
        "\n\traw - print the raw JSON payload instead of parsing it", cmd_balance
    },
    {"profile",
        "manage profile"
        "\n\tstatus - Show current profile status, option marked with '*' can be modified using 'set'"
        "\n\tset <option> <value> - To set a value to option, leave 'value' empty to get hint on each option"
        //"\n\tls - Show profile cached in file"
        "\n\tsave - save current profile as file"
        "\n\tload - load profile from file",cmd_profile
    },
    
    {"context",
        "manage chat context"
        "\n\tls - Show all cached chat from file"
        "\n\tsave <tag> - save chat as file"
        "\n\tload <number> - load a cache file and delete current chat"
        "\n\tdelete <number> - permanently delete a cache file"
        "\n\tcompact - to compact current context"
        "\n\tclean - Clean up context for a new conversation"
        "\n\treverse - to reverse the chat to previous round by deleting last round"
        "\n\tshow [from <n>] - Show a compact summary of the context, optionally starting at message n (1-based)",cmd_context
    },
    {NULL, NULL, NULL}
};

static char cmd_fs_dispatch(char (*hook)(claw_profile*, const char*, char*, unsigned int),claw_profile* pf, const char* arg, const char* what)
{
    ClawCommand.Output[0]='\0';
    if (!hook) {
        snprintf(ClawCommand.Output, CommandOutputmax,"Filesystem backend not available: '%s' needs a user-provided claw_util_file_* implementation.", what);
        return 1;
    }
    if (hook(pf, arg, ClawCommand.Output, CommandOutputmax) != 0) {
        if (!ClawCommand.Output[0])snprintf(ClawCommand.Output, CommandOutputmax,"Filesystem operation '%s' failed.", what);
        return 1;
    }
    if (!ClawCommand.Output[0])snprintf(ClawCommand.Output, CommandOutputmax, "%s: done.", what);
    return 0;
}

static const ClawProvider* cmd_provider(claw_profile* pf)
{
    return claw_provider_get((unsigned char)pf->llm.Provider);
}

static const char* cmd_modality_in(char m)
{
    int t = (m & CLAW_MODALITY_INPUT_TEXT) != 0;
    int i = (m & CLAW_MODALITY_INPUT_IMAGE) != 0;
    if (t && i) return "text,image";
    if (i) return "image";
    if (t) return "text";
    return "?";
}

static const char* cmd_modality_out(char m)
{
    int t = (m & CLAW_MODALITY_OUTPUT_TEXT) != 0;
    int i = (m & CLAW_MODALITY_OUTPUT_IMAGE) != 0;
    if (t && i) return "text,image";
    if (i) return "image";
    if (t) return "text";
    return "?";
}

/* Fetch the current provider's model list, print it, then release it.
 * Nothing is cached across calls.
 * 0 = success, 1 = failure (reason in ClawCommand.Output). */
static char cmd_model_fetch(claw_profile* pf)
{
    const ClawProvider* p = cmd_provider(pf);
    if (!p) {
        snprintf(ClawCommand.Output, CommandOutputmax,
                 "Unknown provider index %d.", (int)(unsigned char)pf->llm.Provider);
        return 1;
    }
    if (!(p->caps & CLAW_CAP_MODELS) || !p->models_url || !p->models_url[0]) {
        snprintf(ClawCommand.Output, CommandOutputmax,
                 "Provider '%s' does not provide a models endpoint.", p->name);
        return 1;
    }

    char* response = NULL;
    int code = claw_util_Httpget(pf, p->models_url, &response);
    if (code != 200 || !response) {
        snprintf(ClawCommand.Output, CommandOutputmax,
                 "Failed to fetch models from %s, HTTP %d%s%.300s",
                 p->name, code,
                 (response && response[0]) ? "\n" : "",
                 (response && response[0]) ? response : "");
        CLAW_FREE(response);
        return 1;
    }

    ClawModel* list = CLAW_CALLOC(CLAW_MAX_FETCHED_MODELS, sizeof(ClawModel));
    if (!list) {
        CLAW_FREE(response);
        snprintf(ClawCommand.Output, CommandOutputmax, "Out of memory while parsing model list.");
        return 1;
    }
    int n = claw_util_model_parser(response, list, CLAW_MAX_FETCHED_MODELS, p->models_dialect);
    if (n <= 0) {
        snprintf(ClawCommand.Output, CommandOutputmax,
                 "Failed to parse model list from %s%s%.300s",
                 p->name, response[0] ? "\n" : "", response);
        CLAW_FREE(list);
        CLAW_FREE(response);
        return 1;
    }
    CLAW_FREE(response);

    unsigned int off = snprintf(ClawCommand.Output, CommandOutputmax,
                                "Models from %s (%d%s):\n",
                                p->name, n,
                                n >= CLAW_MAX_FETCHED_MODELS ? ", capped" : "");
    int shown = 0;
    for (int i = 0; i < n; i++) {
        const ClawModel* m = &list[i];
        char win[16];
        char line[192];
        if (m->WindowSize) snprintf(win, sizeof win, "%uK", (unsigned)(m->WindowSize / 1024));
        else               snprintf(win, sizeof win, "?");
        int l = snprintf(line, sizeof line, "  %2d. %.44s  %s  in:%s out:%s\n",
                         i + 1, m->name, win,
                         cmd_modality_in(m->Modality), cmd_modality_out(m->Modality));
        if (l <= 0) continue;
        if (off + (unsigned int)l + 1 > CommandOutputmax) break;
        memcpy(ClawCommand.Output + off, line, (size_t)l + 1);
        off += (unsigned int)l;
        shown++;
    }
    if (shown < n && off + 48 < CommandOutputmax)
        snprintf(ClawCommand.Output + off, CommandOutputmax - off,
                 "  ... %d more\n", n - shown);

    claw_util_model_free(list, n);
    CLAW_FREE(list);
    return 0;
}

static char cmd_model(claw_profile* pf, int argc, char argv[][perparameter])
{
    const ClawProvider* p = cmd_provider(pf);
    const char* sub = argc > 1 ? argv[1] : NULL;

    if (!strcmp(argv[0], "fetch") || sub) {
        if (!sub || !strcmp(sub, "ls") || !strcmp(sub, "list") || !strcmp(sub, "fetch"))
            return cmd_model_fetch(pf);
        snprintf(ClawCommand.Output, CommandOutputmax,
                 "Unknown option '%s'. Try /model ls.", sub);
        return 1;
    }

    if (!p) {
        snprintf(ClawCommand.Output, CommandOutputmax,
                 "Unknown provider index %d.", (int)(unsigned char)pf->llm.Provider);
        return 1;
    }
    snprintf(ClawCommand.Output, CommandOutputmax,
             "Provider   : %s (%d)\n"
             "Model      : %s\n"
             "Models API : %s\n"
             "Usage      : /model ls (or /fetch)\n",
             p->name, (int)(unsigned char)pf->llm.Provider,
             pf->llm.model[0] ? pf->llm.model : "(not set)",
             ((p->caps & CLAW_CAP_MODELS) && p->models_url) ? p->models_url : "not supported");
    return 0;
}

static char cmd_balance(claw_profile* pf, int argc, char argv[][perparameter])
{
    const ClawProvider* p = cmd_provider(pf);
    if (!p) {
        snprintf(ClawCommand.Output, CommandOutputmax,
                 "Unknown provider index %d.", (int)(unsigned char)pf->llm.Provider);
        return 1;
    }
    if (!(p->caps & CLAW_CAP_BALANCE) || !p->balance_url || !p->balance_url[0]) {
        snprintf(ClawCommand.Output, CommandOutputmax,
                 "Provider '%s' does not expose a balance endpoint.", p->name);
        return 1;
    }

    char* response = NULL;
    int code = claw_util_Httpget(pf, p->balance_url, &response);
    if (code != 200 || !response) {
        snprintf(ClawCommand.Output, CommandOutputmax,
                 "Balance query failed for %s: HTTP %d%s%.400s",
                 p->name, code,
                 (response && response[0]) ? "\n" : "",
                 (response && response[0]) ? response : "");
        CLAW_FREE(response);
        return 1;
    }

    if (argc > 1 && !strcmp(argv[1], "raw")) {
        snprintf(ClawCommand.Output, CommandOutputmax,
                 "Raw balance payload from %s:\n%.2200s", p->name, response);
        CLAW_FREE(response);
        return 0;
    }

    if (p->balance_dialect == CLAW_BALANCE_UNSUPPORTED) {
        snprintf(ClawCommand.Output, CommandOutputmax,
                 "No balance parser for provider '%s'. Raw payload:\n%.2000s", p->name, response);
        CLAW_FREE(response);
        return 0;
    }

    ClawBalance b;
    if (claw_util_balance_parser(response, p->balance_dialect, &b) != ClawOK) {
        snprintf(ClawCommand.Output, CommandOutputmax,
                 "Failed to parse balance payload from %s:\n%.1200s", p->name, response);
        CLAW_FREE(response);
        return 1;
    }
    CLAW_FREE(response);

    const char* cur = b.has_currency ? b.currency : "";
    switch (p->balance_dialect) {
    case CLAW_BALANCE_DEEPSEEK:
        snprintf(ClawCommand.Output, CommandOutputmax,
                 "%s balance: %.2f %s\n\tgranted  : %.2f\n\ttopped-up: %.2f\n\tstatus   : %s",
                 p->name, b.total, cur, b.granted, b.topped_up,
                 b.available ? "available" : "NOT available (check key/account)");
        break;
    case CLAW_BALANCE_OPENROUTER_CREDITS:
        snprintf(ClawCommand.Output, CommandOutputmax,
                 "%s credits: %.2f total, %.2f used, %.2f remaining",
                 p->name, b.total, b.used, b.total - b.used);
        break;
    case CLAW_BALANCE_SILICONFLOW:
        snprintf(ClawCommand.Output, CommandOutputmax,
                 "%s balance: %.2f %s (charged %.2f, granted %.2f)",
                 p->name, b.total, cur, b.topped_up, b.granted);
        break;
    case CLAW_BALANCE_MOONSHOT:
        snprintf(ClawCommand.Output, CommandOutputmax,
                 "%s balance: %.2f %s (cash %.2f, voucher %.2f)",
                 p->name, b.total, cur, b.topped_up, b.granted);
        break;
    default:
        snprintf(ClawCommand.Output, CommandOutputmax,
                 "%s: parsed balance is not formatted for this dialect.", p->name);
        break;
    }
    return 0;
}

#define CMD_SHOW_PREVIEW 48

static char cmd_msg_type_tag(char type)
{
    switch (type) {
    case claw_message_type_system: return 'S';
    case claw_message_type_user:   return 'U';
    case claw_message_type_llm:    return 'L';
    case claw_message_type_tool:   return 'T';
    default:                       return '?';
    }
}

/* Copy a compact single-line preview of src (len bytes) into out.
 * Control characters and whitespace collapse into a single space (leading
 * whitespace is dropped), and a truncated UTF-8 sequence is removed. */
static void cmd_show_preview(const char* src, unsigned int len, char* out, unsigned int outsz)
{
    if (!out || outsz < 4) { if (out && outsz) out[0] = '\0'; return; }
    if (!src) { snprintf(out, outsz, "(null)"); return; }
    unsigned int n = len < CMD_SHOW_PREVIEW ? len : CMD_SHOW_PREVIEW;
    unsigned int o = 0;
    int last_space = 1;
    for (unsigned int i = 0; i < n && o + 4 < outsz; i++) {
        unsigned char c = (unsigned char)src[i];
        if (c <= 0x20 || c == 0x7f) {
            if (last_space) continue;
            last_space = 1;
            out[o++] = ' ';
        } else {
            last_space = 0;
            out[o++] = (char)c;
        }
    }
    while (o > 0 && out[o - 1] == ' ') o--;
    if (len > n) {
        unsigned int back = 0;
        while (back < 3 && back < o && ((unsigned char)out[o - 1 - back] & 0xC0) == 0x80) back++;
        if (o > back) {
            unsigned char lead = (unsigned char)out[o - 1 - back];
            unsigned int need = 1;
            if ((lead & 0xE0) == 0xC0)      need = 2;
            else if ((lead & 0xF0) == 0xE0) need = 3;
            else if ((lead & 0xF8) == 0xF0) need = 4;
            if (need > back + 1) o -= back + 1;
        }
        if (o + 3 < outsz) { out[o++] = '.'; out[o++] = '.'; out[o++] = '.'; }
    }
    while (o > 0 && out[o - 1] == ' ') o--;
    out[o] = '\0';
}

static char cmd_profile(claw_profile* pf, int argc, char argv[][perparameter]){
    char* ret=NULL;
    unsigned int sz=0;
    const ClawProvider* prov=cmd_provider(pf);
    if(argc<2){
        ret="Expect a option";
        goto fail;
    }else
    if(!strcmp(argv[1],"status")){
        snprintf(ClawCommand.Output, CommandOutputmax,
                "\nProfile[%u]\n\t"
                "  memory pool   : %u/%u Kb\n\t"
                "  message block : %u+%u Blks\n\t"
                "  toolkits      : %d\n\t"
                "  TokenIn       : %d K\n\t"
                "  TokenOut      : %d K\n\t"

                "  provider*     : %s(%d)\n\t"
                "  api*          : %.8s*****\n\t"
                "  model*        : %s\n\t"
                "  maxmsg*   : %u Blks\n\t"
                "  toolmode*     : %s\n\t"
                "  reasoning* : %d\n\t"
                "  maxtokens*    : %u\n\t"
                "  topp*         : %.2f\n\t"
                "  temperature*  : %.2f\n\t"
                "  prompt*       : %.20s*****(%dByte)\n\t"
                "  mempage*   : %d",
                pf->ID, 
                pf->Memory->MemUsedSize/1024,pf->Memory->MemSize/1024,
                pf->Memory->UseCount,pf->Memory->RemvCount,
                pf->ToolkitCount, 
                pf->tokenin/1024,
                pf->tokenout/1024,

                prov?prov->name:"Unknown",(int)(unsigned char)pf->llm.Provider,
                pf->llm.api?pf->llm.api:"None",
                pf->llm.model[0]?pf->llm.model:"None",
                pf->parameter.MaxMessage,
                pf->parameter.tool_choice?"on":"off",
                pf->parameter.ReasoningEffort,
                pf->parameter.max_tokens,
                pf->parameter.top_p, 
                pf->parameter.temperature,
                pf->parameter.SystemPrompt?pf->parameter.SystemPrompt:CLAW_PROMPT_DEFAULT,pf->parameter.SystemPrompt?strlen(pf->parameter.SystemPrompt):strlen(CLAW_PROMPT_DEFAULT),
                pf->parameter.MemoryPage
            );
        return 0;
    }
    else
    if(!strcmp(argv[1],"set")){
        int ret_i=0;
        float ret_f=0.0f;
        if(!strcmp(argv[2],"maxtokens")){
            if(argc<4){
                ret="Maximum output tokens(int) from LLM";
                goto fail;
            }
            ret_i=atoi(argv[3]);
            if(ret_i<10000&&ret_i>100)pf->parameter.max_tokens=ret_i;
            else ret="Expected value type is a integer with range 100~10000";
        }else
        if(!strcmp(argv[2],"maxmsg")){
            if(argc<4){
                ret="Maximum block count(Integer) for messages, overflow can trigger spontaneous cleanup";
                goto fail;
            }
            ret_i=atoi(argv[3]);
            if(ret_i<1000&&ret_i>10)pf->parameter.MaxMessage=ret_i;
            else ret="Expected value type is a integer with range 10~1000";
        }else
        if(!strcmp(argv[2],"topp")){
            if(argc<4){ret="float value";goto fail;}
            ret_f=atof(argv[3]);
            if(ret_f>0.2f&&ret_f<2.0f)pf->parameter.top_p=ret_f; 
            else ret="Expected value is a float within range 0.2~2";        
        }
        else 
        if(!strcmp(argv[2],"temperature")){
            if(argc<4){
                ret="float value";
                goto fail;}
            ret_f=atof(argv[3]);
            if(ret_f>0.2f&&ret_f<2.0f)pf->parameter.temperature=ret_f; 
            else ret="Expected value is a float within range 0.2~2";
        }else
        if(!strcmp(argv[2],"toolmode")){
            if(argc<4){
                ret="choose from 'on'/'off', ToolMode decides whether LLM can call tools or not even if toolkits are enabled";
                goto fail;
            }
            if(!strcmp(argv[3],"on"))pf->parameter.tool_choice=1; 
            else if(!strcmp(argv[3],"off"))pf->parameter.tool_choice=0; 
            else ret="Expected value are choosen from 'on'/'off'";
        }else
        if(!strcmp(argv[2],"reasoning")){
            if(argc<4){
                ret="reasoning efforts: 0(default)/1(low)/2(high)/3(highest)";
                goto fail;
            }
            ret_i=atoi(argv[3]);
            if (ret_i>=0&&ret_i<4)pf->parameter.ReasoningEffort=ret_i; 
            else ret="Expected values are 0/1/2/3, while all non-int values will be assigned to 0";
        }else
        if(!strcmp(argv[2],"api")){
            if(argc<4){
                ret="API key refers to the Credential(string) to access LLM server which can be obtained by purchasing on selected provider's offical platform";
                goto fail;
            }
            if(pf->llm.api)CLAW_FREE(pf->llm.api);
            pf->llm.api=CLAW_STRDUP(argv[3]);
            // snprintf(pf->llm.api,sizeof pf->llm.api,"%s",argv[3]);
            ret="API Updated!";
        }else
        if(!strcmp(argv[2],"model")){
            if(argc<4){
                ret="Expected a name of model which can be obtained from command 'model ls'";
                goto fail;
            }
            snprintf(pf->llm.model,sizeof pf->llm.model,"%s",argv[3]);
        }else
        if(!strcmp(argv[2],"provider")){
            if(argc<4){
                sz+=snprintf(ClawCommand.Output+sz,CommandOutputmax-sz,"Available Providers:\n\t");
                for(unsigned char i =0;i<claw_provider_count();i++ ){
                    const ClawProvider* pp=claw_provider_get(i);
                    sz+=snprintf(ClawCommand.Output+sz,CommandOutputmax-sz,"%d. %s\n\t",i+1,pp?pp->name:"?");
                }
                return 0;
            }
            for(unsigned char i =0;i<claw_provider_count();i++ )
            {
                const ClawProvider* pp=claw_provider_get(i);
                if(pp && !strcmp(pp->name,argv[3])){
                    pf->llm.Provider=(char)i;
                    goto success;
                }
            }
            ret_i=atoi(argv[3]);
            for(unsigned char i =0;i<claw_provider_count();i++ )
            {
                if(ret_i-1==(int)i){
                    pf->llm.Provider=(char)i;
                    goto success;
                }
            }
            ret="Out of range (use 1-based index or provider name)";
            goto fail;
        }else
        if(!strcmp(argv[2],"prompt")){
            const char* v = strstr(ClawCommand.raw_input, argv[2]);
            if (v){
                v += strlen(argv[2]);
                while (isspace((unsigned char)*v)) v++;
            }
            if (!v || !*v){
                ret="Prompt defines LLM Characteristic/role/Identity/Scene, e.g. /profile set Prompt You are a helpful assistant";
                goto fail;
            }
            char* sp = CLAW_STRDUP(v);
            if (!sp){
                ret="memory allocation failed";
                goto fail;
            }
            if(pf->parameter.SystemPrompt)CLAW_FREE(pf->parameter.SystemPrompt);
            pf->parameter.SystemPrompt = sp;
            ret="SystemPrompt Updated!";
        }else 
        if(!strcmp(argv[2],"mempage")){
            if(argc<4){
                ret="The Memory In terms of count of Pages(Each Page gives by default 10Kb) Allocated for Context(Image is excluded) . Take Effect When Reloading Context using /context clean";
                goto fail;
            }
            ret_i=atoi(argv[3]);
            if(ret_i<=CcoreMemReservedPage){
                ret="Too less page";
                goto fail;
            }else
            #ifndef CLAW_ESP32
            if(ret_i*CcoreMemPAGE>1000*1024){
                ret="Too many page(is it necessary?)";
                goto fail;
            }
            #else
            if(ret_i*CcoreMemPAGE>200*1024){
                ret="Too many pages(System could collapse)";
                goto fail;
            }
            #endif
            else{
                pf->parameter.MemoryPage=ret_i;
                goto success;
            }
        }
        else {
            ret="No such option for subcommand 'set'";
            goto fail;
        }

    }
    else
    // if(!strcmp(argv[1],"ls")){
    //     return cmd_fs_dispatch(claw_util_file_list_profile, pf, NULL, "list profiles");
    // }
    // else
    if(!strcmp(argv[1],"save")){
        return cmd_fs_dispatch(claw_util_file_save_profile, pf, NULL, "save profile");
    }
    else
    if(!strcmp(argv[1],"load")){
        return cmd_fs_dispatch(claw_util_file_load_profile, pf, NULL, "load profile");
    }
    else {
        ret="No Such Option";
        goto fail;
    }

success:
    snprintf(ClawCommand.Output,CommandOutputmax,"%s",ret?ret:"Succeed !");
    return 0;
fail:
    snprintf(ClawCommand.Output,CommandOutputmax,"Exception in command 'profile': %s",ret?ret:"Unknown Error");
    return 1;
}

static char cmd_context(claw_profile* pf, int argc, char argv[][perparameter]){
    char* ret=NULL;
    if(argc<2){
        ret="Expect a option";
        goto fail;
    }else
    if(!strcmp(argv[1],"ls")){
        return cmd_fs_dispatch(claw_util_file_list_chat, pf, NULL, "list chats");
    }else
    if(!strcmp(argv[1],"save")){
        if(argc<3){
            argv[2][0]='\0';
            // ret="expect a <tag> to save as";
            // goto fail;
        }
        return cmd_fs_dispatch(claw_util_file_save_chat, pf, argv[2], "save chat");
    }else
    if(!strcmp(argv[1],"load")){
        if(argc<3){
            ret="expect a <number> to load";
            goto fail;
        }
        return cmd_fs_dispatch(claw_util_file_load_chat, pf, argv[2], "load chat");
    }else
    if(!strcmp(argv[1],"delete")){
        if(argc<3){
            ret="expect a <number> to delete";
            goto fail;
        }
        return cmd_fs_dispatch(claw_util_file_delete_chat, pf, argv[2], "delete chat");
    }else
    // if(!strcmp(argv[1],"compress")){
    //     if(!pf->Memory){
    //         ret="no memory context";
    //         goto fail;
    //     }
    //     unsigned int before = pf->Memory->RemvCount;
    //     CcoreMem_ReconstructChunk(pf->Memory);
    //     snprintf(ClawCommand.Output, CommandOutputmax,
    //              "Chat compressed: %u empty Blks are removed", before);
    // }else
    if(!strcmp(argv[1],"compact")){
        if(!pf->Memory||pf->Memory->MemUsedSize<1024*4){
            ret="Too less context to compact";
            goto fail;
        }
        claw_msg msg={0};
        msg.type=claw_message_type_user;
        msg.content="**Instruction**:Summarize Current Context with concise phases in your perspective";
        if(claw_AddMsg(pf,&msg)==ClawError){
            ret="Failed when adding a new message";
            goto fail;
        }
        char* ret_=NULL; 
        char tc=pf->parameter.tool_choice;
        pf->parameter.tool_choice=0;
        int ret_code = claw_util_Httppost(pf,&ret_);
        if(ret_==NULL){
            ret="Failed to Receive from server, no payload";
            goto compactfail;
        }
        if(ret_code!=200){
            snprintf(ClawCommand.Output,CommandOutputmax,
                    "Error from server (%d) : %s",ret_code,ret_
            );
            goto compactfail;
        }
        if(claw_util_llm_parser(ret_,&msg)!=ClawOK||!msg.content){
            snprintf(ClawCommand.Output,CommandOutputmax,
                    "Can not parse payload from server : \n%s",ret_
            );
            goto compactfail;
        }
        {
            char* content_=msg.content;
            pf->tokenin+=msg.llm.tokenin;
            pf->tokenout+=msg.llm.tokenout;
            CcoreMem_DeInit(pf->Memory,0);
            msg.type=claw_message_type_user;
            msg.content="Summarize Previous Context with concise phases";
            if(claw_AddMsg(pf,&msg)==ClawError){
                ret="Failed when adding a new message, context is cleaned instead";
                goto compactfail;
            }
            msg.type=claw_message_type_llm;
            msg.content=content_;
            if(claw_AddMsg(pf,&msg)==ClawError){
                ret="Failed when adding a new message, context is cleaned instead";
                goto compactfail;
            }
            snprintf(ClawCommand.Output,CommandOutputmax,
                "Compact Completed!\n%s\n",msg.content
            );
            if(ret_)CLAW_FREE(ret_);
            pf->parameter.tool_choice=tc;
            goto success;
        }
compactfail:
        if(ret_)CLAW_FREE(ret_);
        Claw_CleanUp(pf,0x01<<3);
        pf->parameter.tool_choice=tc;

    }else
    if(!strcmp(argv[1],"clean")){
        CcoreMem_DeInit(pf->Memory,1);
        CcoreMem_Init(pf->Memory,pf->parameter.MemoryPage);
        snprintf(ClawCommand.Output,CommandOutputmax,"Successfully Cleaned and Reloaded context");
        goto success;
    }else
    if(!strcmp(argv[1],"reverse")){
        if(!pf->Memory || pf->Memory->UseCount == 0){
            ret="no chat to reverse";
            goto fail;
        }
        unsigned int before_=pf->Memory->UseCount; 
        Claw_CleanUp(pf,0x01<<3);
        snprintf(ClawCommand.Output, CommandOutputmax,
                 "Reversed to previous round (removed %u blocks).", before_-pf->Memory->UseCount);
    }
    else
    if(!strcmp(argv[1],"show")){
        if(!pf->Memory){
            ret="context is not initialized (profile is not running)";
            goto fail;
        }
        unsigned int total = pf->Memory->UseCount;
        unsigned int from = 1;
        if (argc >= 3){
            const char* arg = argv[2];
            if (!strcmp(arg, "from")){
                if (argc < 4){
                    ret = "missing value for 'from'";
                    goto fail;
                }
                arg = argv[3];
            }
            char* endp = NULL;
            long v = strtol(arg, &endp, 10);
            if (!arg[0] || !endp || *endp != '\0'){
                snprintf(ClawCommand.Output, CommandOutputmax,
                         "Invalid 'from' value '%s' (expect an integer)", arg);
                goto success;
            }
            if (v < 1 || v > (long)total){
                snprintf(ClawCommand.Output, CommandOutputmax,
                         "from %ld is out of range (%u message%s in context)",
                         v, total, total == 1 ? "" : "s");
                goto success;
            }
            from = (unsigned int)v;
        }
        unsigned int counts[5] = {0};
        for (unsigned int i = 0; i < total; i++){
            char t = CcoreMem_GetBlock(pf->Memory, i, NULL, NULL);
            if (t > 0 && t < 5) counts[(unsigned char)t]++;
        }

        unsigned int off = (unsigned int)snprintf(ClawCommand.Output, CommandOutputmax,
            "ctx[%u] %u msg%s %.1f/%.1fKB | S%u U%u L%u T%u rm%u | tok %uK/%uK\n",
            pf->ID, total, total == 1 ? "" : "s",
            (double)pf->Memory->MemUsedSize / 1024.0,
            (double)pf->Memory->MemSize / 1024.0,
            counts[claw_message_type_system], counts[claw_message_type_user],
            counts[claw_message_type_llm], counts[claw_message_type_tool],
            pf->Memory->RemvCount,
            pf->tokenin / 1024, pf->tokenout / 1024);

        if (total == 0){
            if (off + 32 < CommandOutputmax)
                snprintf(ClawCommand.Output + off, CommandOutputmax - off, "  (empty context)\n");
            goto success;
        }

        for (unsigned int i = from - 1; i < total; i++){
            /* Read nuggets directly instead of claw_GetMsg(): claw_GetMsg()
             * consumes one image reference count, which would leave user_img
             * flag at 0 before JsonBuilder's GetSize/Build passes. */
            CcoreMemNugget ngs[8];
            memset(ngs, 0, sizeof ngs);
            unsigned char ncount = 8;
            char type = CcoreMem_GetBlock(pf->Memory, i, &ncount, ngs);
            if (!type) continue;

            const char* content = NULL;
            unsigned int clen = 0;
            const char* tool_id = NULL;
            const char* toolcall = NULL;
            unsigned int tclen = 0;
            int has_img = 0;
            for (unsigned char k = 0; k < ncount; k++){
                const char* name = ngs[k].memberName;
                if (!name) continue;
                if (!strcmp(name, "msg")) {
                    content = ngs[k].memberPtr;
                    clen = ngs[k].size ? ngs[k].size - 1 : 0;
                } else if (!strcmp(name, "toolid")) {
                    tool_id = ngs[k].memberPtr;
                } else if (!strcmp(name, "llmtoolcall")) {
                    toolcall = ngs[k].memberPtr;
                    tclen = ngs[k].size ? ngs[k].size - 1 : 0;
                } else if (!strcmp(name, "userimg")) {//not saved in Memory pool, not gonna happend
                    if (ngs[k].size >= sizeof(uintptr_t) + 1)
                        has_img = ((char*)ngs[k].memberPtr)[sizeof(uintptr_t)] != 0;
                }
            }

            char preview[CMD_SHOW_PREVIEW + 8];
            cmd_show_preview(content, clen, preview, sizeof preview);

            char idpart[32];
            if (tool_id) {
                if (strlen(tool_id) > 12) snprintf(idpart, sizeof idpart, " id=%.12s..", tool_id);
                else                      snprintf(idpart, sizeof idpart, " id=%s", tool_id);
            } else idpart[0] = '\0';
            char tcpart[24];
            if (toolcall) snprintf(tcpart, sizeof tcpart, " tc=%u", tclen);
            else          tcpart[0] = '\0';

            char line[256];
            int l = snprintf(line, sizeof line, "%3u %c %4u %s%s%s%s\n",
                             i + 1, cmd_msg_type_tag(type), clen, preview,
                             has_img ? " img" : "", tcpart, idpart);
            if (l <= 0) continue;
            if (l >= (int)sizeof line) l = (int)sizeof line - 1;
            if (off + (unsigned int)l + 1 > CommandOutputmax) {
                if (off + 18 < CommandOutputmax)
                    snprintf(ClawCommand.Output + off, CommandOutputmax - off,
                             "  ... +%u more\n", total - i);
                break;
            }
            memcpy(ClawCommand.Output + off, line, (size_t)l);
            off += (unsigned int)l;
            ClawCommand.Output[off] = '\0';
        }
        goto success;
    }
    else {
        ret="No Such Option";
        goto fail;
    }
success:
    return 0;
fail:
    snprintf(ClawCommand.Output,CommandOutputmax,"Exception in command 'context': %s",ret);
    return 1;
}

static char cmd_help(claw_profile* pf, int argc, char argv[][perparameter])
{
    unsigned int off = snprintf(ClawCommand.Output, CommandOutputmax, "Commands:\n");
    for (int i = 0; CommandTable[i].name&&CommandOutputmax>off; i++)
        off += snprintf(ClawCommand.Output + off, CommandOutputmax - off,
                        "  /%s - %s\n", CommandTable[i].name, CommandTable[i].help);
    return 1;
}

static char cmd_tool(claw_profile* pf, int argc, char argv[][perparameter]){
    char* err=NULL;
    if(argc<1){
        err="expect a parameter";
        goto fail;
    }
    if(strcmp(argv[1],"ls")==0){
        unsigned int ofs=0;
        int shown=0;
        ofs += snprintf(ClawCommand.Output+ofs,CommandOutputmax-ofs,"\nToolKits:");
        for(unsigned char i = 0;i<CLAW_MAX_TOOLKITS;i++){
            claw_toolkit* tk=ClawToolKits[i];
            if(!tk)continue;
            ofs+=snprintf(ClawCommand.Output+ofs,CommandOutputmax-ofs,
                "\n%s\t%d. %s [%d]: ",claw_toolkit_find(pf->toolkits,CLAW_MAX_PROFILE_TOOLKITS,tk->name)?"🟢":"🔴",++shown,tk->name,tk->count
            );
            if(ofs>=CommandOutputmax)break;
            for(char ii=0;ii<tk->count;ii++){
                ofs += snprintf(ClawCommand.Output+ofs,CommandOutputmax-ofs,
                    "\n    '%s'",(tk->tools+ii)->name
                );
                if(ofs>=CommandOutputmax)break;
            }
        }

    }else
    if(strcmp(argv[1],"off")==0&&argc>1){
        if(claw_profile_disable_toolkit(pf,argv[2])==ClawOK)snprintf(ClawCommand.Output,CommandOutputmax,"Toolkit %s is disabled for this profile",argv[2]);
        else snprintf(ClawCommand.Output,CommandOutputmax,"Toolkit '%s' is not enable/found ,therefore command is aborted",argv[2]);
    }else
    if(strcmp(argv[1],"on")==0&&argc>1){
        if(claw_profile_enable_toolkit(pf,argv[2])==ClawOK)snprintf(ClawCommand.Output,CommandOutputmax,"Toolkit %s is enabled for this profile",argv[2]);
        else snprintf(ClawCommand.Output,CommandOutputmax,"Toolkit '%s' is not found ,therefore command is aborted",argv[2]);
    }else{
        err="undefined parameter";
        goto fail;
    }
    return 0;
fail:
    snprintf(ClawCommand.Output,CommandOutputmax,"Exception in command 'toolkit' : %s",err);
    return 1;
}

char* Claw_Command(claw_profile* pf, const char* input){
    if(!ClawMutex1)MUTEX_CREATE(ClawMutex1);
    MUTEX_LOCK(ClawMutex1);
    ClawCommand.raw_input = input;
    int argc = 0;
    {//parse
    const char *p = input;
    unsigned int n;
    memset(ClawCommand.parameters, 0, sizeof ClawCommand.parameters);

    if (!p)goto fail;
    while (isspace((unsigned char)*p)) p++;
    if (*p == '/') p++;
    if (!*p) goto fail; 

    while (*p && argc < parametermax)
    {
        while (isspace((unsigned char)*p)) p++;
        if (!*p) break;

        n = 0;
        while (*p && !isspace((unsigned char)*p) && n + 1 < perparameter)
            ClawCommand.parameters[argc][n++] = *p++; 
        ClawCommand.parameters[argc][n] = '\0';

        while (*p && !isspace((unsigned char)*p)) p++; 
        argc++;
    }
    }
    //execute
    if (argc == 0) goto fail;

    for (int i = 0; CommandTable[i].name; i++)
    {
        if (strcmp(CommandTable[i].name, ClawCommand.parameters[0]) == 0)
        {
            CommandTable[i].run(pf, argc, ClawCommand.parameters);
            // MUTEX_UNLOCK(ClawMutex1);
            return ClawCommand.Output;
        }
    }

    snprintf(ClawCommand.Output, CommandOutputmax, "unknown command: /%s\n", ClawCommand.parameters[0]);
    //Unlock is now hand over to ClawQueueLoop , where Claw_Command can only be called at 
    // MUTEX_UNLOCK(ClawMutex1);
    return ClawCommand.Output; 
fail:
    // MUTEX_UNLOCK(ClawMutex1);
    return NULL;
}