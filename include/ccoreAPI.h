#ifndef CLAW_CORE_H
#define CLAW_CORE_H

#define CLAW_TOOL_NAME 64
#define CLAW_MAX_TOOLKITS 64
#define CLAW_MAX_PROFILE_TOOLKITS 16
#define CLAW_MAX_PENDING_EVENT 5


#define CLAW_PROVIDER_DEEPSEEK 0
#define CLAW_PROVIDER_OPENAI 1
#define CLAW_PROVIDER_OPENROUTER 2
#define CLAW_PROVIDER_SILLICONFLOW 3
#define CLAW_PROVIDER_MOONSHOT 4

#ifdef CLAW_WINDOWS
  #ifdef CCORE_EXPORTS
    #define CCORE_API __declspec(dllexport)
  #else
    #define CCORE_API __declspec(dllimport)
  #endif
#else
  #define CCORE_API
#endif

#define CLAW_PROMPT_DEFAULT "You are a helpful AI assistant"
#define ClawError 0
#define ClawOK 1

//some of the variable+resouces are designed in two ways: Global Reserved/per profile Dedicated. 
//by using ClawDedicated/ClawShared to determine the resource given to the profile in specific operation
#define ClawDedicated 1 
#define ClawShared 0

#ifdef __cplusplus
extern "C" {
#endif
// typedef struct claw_profile claw_profile;
typedef enum{
    claw_event_noprofile,
    claw_event_UserRound,
    claw_event_UserCommand,//Most of parameter/state of a profile can be edit using this 
    claw_event_SystemRound,
    claw_event_disconnect,//by posting this,EventLoop counter will deduct 1
    claw_event_new_connection//counter plus 1
}claw_event_type;

typedef struct 
{
    char* Name;//name of parameter
    char* valuestring;
    int valueint;
}claw_toolparameter;

typedef struct 
{
    char* name;
    char* description;
    char* parameters;
    //@param pf : the profile who the tool is excuted as
    //@param parameter : claw_toolparameter list
    //@param num : number of parameters
    //@param output : outpuf buffer of the tool
    //@param limit : buffer size
    void (*tool)(void* pf,claw_toolparameter* parameters,unsigned int num,char* output,unsigned int limit);
}claw_tool;

typedef struct 
{
    char* name;
    char count;
    const claw_tool* tools;//array
}claw_toolkit;

typedef struct 
{
    void* Whom;//transmit to ChannelResponse
    char* payload;//message/command 
    char* UserName;//only effective when type=UserRound
    char* Img;//only effective when type=UserRound
    //Function called when a event is outputing, skipped if is NULL
    //@param output : The output string of LLM or command result, free it manually is forbidden ,
    //               normal LLM replies are plain text (JSON escapes such as \n are already decoded);
    //               failure callbacks may carry a raw response body/JSON string instead
    //@param ID : ID of profile corresponded to this message 
    //@param Whom : the parameter from this event given by caller, all usage is managed by Caller
    void (*ChannelResponse)(void* Whom,unsigned int ID,char* output); 
    void (*CleanUp)(void* evt);//Function called after a round , event is passed to it, skipped if is NULL
    claw_event_type type;
    void* profile;//managed internally
}claw_event;

typedef struct
{
    //Runtime Includes Memory/Queue/Mutex
    struct CCoreMem* Memory;//ClawCoreMem Initialized based on parameter.MemoryPage
    struct EventQueue* Queue;//ClawCore EventLoop thread, when counter==0, thread stops and runtime is freed
    unsigned int tokenin;//totall token flow on this profile
    unsigned int tokenout;
    char state;//whether profile is running or stopped
    claw_toolkit* toolkits[CLAW_MAX_PROFILE_TOOLKITS];
    unsigned char ToolkitCount;
    unsigned int ToolCount;
    struct {
        char* api;
        char model[64];
        unsigned char Provider;//choose from CLAW_PROVIDER_* or set one by posting a command event
    }llm;

    struct
    {
        char* SystemPrompt;//LLM Characteristic/role/Identity/Scene is defined with it , if not set then use CLAW_PROMPT_DEFAULT
        unsigned int max_tokens;//LLM parameter
        float temperature;//LLM parameter
        float top_p;//LLM parameter
        unsigned char MemoryPage;//the number of pages of memory for context, One page is 10Kb by default. Defines the size of pysical memory of chat context , can constrain the amount of message
        unsigned char MaxMessage;//Maximum context Length in terms of amount of messages(tool/user/system/assistant) which constrain the usage of memory together with MemoryPage
        char ReasoningEffort;//LLM paramter chosen from 0/1/2/3
        char tool_choice;//LLM parameter toggle
        char stream; // CURRENTLY not Considered to Apply, leave constant False
    }parameter;
    char ResourceOption; // ClawDedicated=per-call heap(no global lock); ClawShared=file-global 
    //Root resolution order:
    //  1. pf->Root (caller-managed; lets the host choose which user owns which profiles)
    //  2. legacy environment defaults below (kept for backward compatibility when Root is NULL/empty)
    //CLAW_FS_ROOT on ESP32
    //$CLAW_DATA_DIR on windows/linux
    //$LOCALAPPDATA/claw on windows
    //%USERPROFILE/.claw on windows 
    //$XDG_DATA_HOME/claw on linux 
    //$HOME/.local/share/claw on linux
    char* Root;
    //Profile storage structure:
    //Root/
    //    ID/
    //      Profile
    //      chatname1.chat
    //      ..
    unsigned int ID;
}claw_profile;

CCORE_API char claw_toolkit_register(const claw_toolkit* tools);//register a toolkit to Global
CCORE_API char claw_toolkit_unregister(char* toolKitName);//return the tool count of tool been unregistered from global
CCORE_API char claw_profile_enable_toolkit(claw_profile* pf,char* toolkitname);//enable a global toolkit for a profile
CCORE_API char claw_profile_disable_toolkit(claw_profile* pf,char* ToolKitName);//return the tool count of tool been unregistered
CCORE_API char claw_profile_assign_toolkit(claw_profile* pf,const claw_toolkit* tk);//assign a toolkit directly to a profile , skipping the global Toolkit register

//Initiate profile runtime + Create(if no) a new ClawCore EventLoop thread + EventLoop counter+1
//Sequential Block Operation
//@param Queue, A Existing Queue taken from another claw_profile, this can override _flag_
//@param flag : Effective when _Queue_ is not valid, use ClawDedicated to run in a new EventLoop(if no), use ClawShared to use Global EventLoop
CCORE_API void claw_profile_run(claw_profile* pf,struct EventQueue* Queue,char flag);

//Send event to handle 
CCORE_API char claw_profile_PostEvent(claw_profile* pf,claw_event* event);

//Sequential Block Operation
//Opposition of _run(), EventLoop counter-1
CCORE_API void claw_profile_stop(claw_profile* pf);

//filesystem.c
#ifndef CLAW_WINDOWS

char claw_util_file_list_chat(claw_profile* pf,const char* arg,char* output,unsigned int OutputSize)
__attribute__((weak)) ;
char claw_util_file_load_chat(claw_profile* pf,const char* arg,char* output,unsigned int OutputSize)
__attribute__((weak)) ;
char claw_util_file_save_chat(claw_profile* pf,const char* arg,char* output,unsigned int OutputSize)
__attribute__((weak)) ;
char claw_util_file_delete_chat(claw_profile* pf,const char* arg,char* output,unsigned int OutputSize)
__attribute__((weak)) ;

char claw_util_file_list_profile(claw_profile* pf,const char* arg,char* output,unsigned int OutputSize)
__attribute__((weak)) ;
char claw_util_file_load_profile(claw_profile* pf,const char* arg,char* output,unsigned int OutputSize)
__attribute__((weak)) ;
char claw_util_file_save_profile(claw_profile* pf,const char* arg,char* output,unsigned int OutputSize)
__attribute__((weak)) ;

#else
CCORE_API char claw_util_file_list_chat(claw_profile* pf,const char* arg,char* output,unsigned int OutputSize);
CCORE_API char claw_util_file_load_chat(claw_profile* pf,const char* arg,char* output,unsigned int OutputSize);
CCORE_API char claw_util_file_save_chat(claw_profile* pf,const char* arg,char* output,unsigned int OutputSize);
CCORE_API char claw_util_file_delete_chat(claw_profile* pf,const char* arg,char* output,unsigned int OutputSize);

CCORE_API char claw_util_file_list_profile(claw_profile* pf,const char* arg,char* output,unsigned int OutputSize);
CCORE_API char claw_util_file_load_profile(claw_profile* pf,const char* arg,char* output,unsigned int OutputSize);
CCORE_API char claw_util_file_save_profile(claw_profile* pf,const char* arg,char* output,unsigned int OutputSize);
#endif

/* image/work 数据目录 path builder（filesystem.c，供上层写文件用） */
CCORE_API void claw_util_file_image_dir(claw_profile* pf, char* buf, unsigned int size);
CCORE_API void claw_util_file_work_dir (claw_profile* pf, char* buf, unsigned int size);

/* JSON string helpers (parsers.c).
 * claw_json_escape_len() returns the escaped length (excluding NUL) of src.
 * claw_json_escape() writes the JSON-escaped string into dst (NUL terminated);
 * returns dst on success or NULL when dst_size is too small / src is NULL.
 * claw_json_unescape() decodes \", \\, \/, \b, \f, \n, \r, \t and \uXXXX
 * (including UTF-16 surrogate pairs) in place; it only shrinks the string and
 * returns the same pointer. */
CCORE_API unsigned int claw_json_escape_len(const char* src);
CCORE_API char* claw_json_escape(const char* src, char* dst, unsigned int dst_size);
CCORE_API char* claw_json_unescape(char* src);

#ifdef __cplusplus
}
#endif

#endif