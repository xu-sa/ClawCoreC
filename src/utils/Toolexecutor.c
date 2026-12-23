#include <ccoreAPI.h>
#include <ccoreUtils.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <cJSON.h>
#define TOOLOUTPUTSIZE 1024*7
#define TOOLPARAMMAX   7
static char ToolOutPut[TOOLOUTPUTSIZE]={0};
extern GeneralMutex ClawMutex4;
char claw_util_toolexecute(claw_profile* pf, claw_msg* msg){
    char Opt=pf->ResourceOption;
    if(Opt==ClawDedicated){
        msg->content=CLAW_CALLOC(1,TOOLOUTPUTSIZE);
    }else{
        msg->content=ToolOutPut;
        if(!ClawMutex4)MUTEX_CREATE(ClawMutex4);
        MUTEX_LOCK(ClawMutex4);
    }
    char* toolcalls = msg->llm.llm_toolcall;
    if (!toolcalls) goto fail;
    cJSON* root = cJSON_Parse(toolcalls);
    if (!root)goto fail;
    cJSON* calls = cJSON_IsArray(root) ? root : cJSON_GetObjectItem(root, "tool_calls");
    if (!cJSON_IsArray(calls)) { cJSON_Delete(root); goto fail;}
    
    msg->type=claw_message_type_tool;
    claw_toolparameter params[TOOLPARAMMAX]={0};
    cJSON* call;
    char a=0;
    cJSON_ArrayForEach(call, calls) {
        a=1;
        char* fail_res=NULL;
        char* jargs=NULL;
        const claw_tool* t = NULL;
        unsigned int pnum = 0;
        // params[] is reused across tool calls; clear stale pointers from the previous call
        memset(params, 0, sizeof(params));
        {//to extract t and jargs
            cJSON* fn   = cJSON_GetObjectItem(call, "function");
            cJSON* id   = cJSON_GetObjectItem(call,"id");
            if (!cJSON_IsObject(fn)||!cJSON_IsString(id)) {ClawPrint("Skipped False tool call with no id\n");continue;}
            msg->tool_id=id->valuestring;
            cJSON* jname = cJSON_GetObjectItem(fn, "name");
            cJSON* jargs_ = cJSON_GetObjectItem(fn, "arguments");
            if (!jargs_||!cJSON_IsString(jargs_)){fail_res="the argument is missing/cant be parsed";goto toolret;}
            if (!jname||!cJSON_IsString(jname)){fail_res="the name of the tool is missing/cant be parsed";goto toolret;}
            const char* name = jname->valuestring;
            for (unsigned int ii = 0; ii < pf->ToolkitCount; ii++) {
                claw_toolkit* tk=pf->toolkits[ii];
                for(unsigned int i=0;i<tk->count;i++)
                {
                    const claw_tool* t_=tk->tools+i;
                    if (strcmp(t_->name, name) == 0) {
                        t = t_;
                        break;
                    }
                }
            }
            if (!t || !t->tool){fail_res="cant find a tool with name that matches";goto toolret;}
            jargs=jargs_->valuestring;
        }
        //to parse jargs to params for toolCall
        cJSON* jargsobj = cJSON_Parse(jargs ? jargs : "{}");
        if (jargsobj&&cJSON_IsObject(jargsobj)) {
            cJSON* item = NULL;
            cJSON_ArrayForEach(item, jargsobj) {
                if (pnum >= TOOLPARAMMAX) break;//ignore exceeded parameters
                params[pnum].Name        = item->string;
                if (cJSON_IsString(item))      params[pnum].valuestring = item->valuestring;
                else if (cJSON_IsNumber(item)) params[pnum].valueint    = (int)item->valuedouble;
                pnum++;
            }
        }
        // ClawPrint("Executing Tool : %s\n",t->name);
        //whether parsed Successfully or not, run the tool anyway, user should handle it
        if (msg->content){
            msg->content[0] = '\0';
            t->tool(pf,params, pnum, msg->content, TOOLOUTPUTSIZE);
            msg->content[TOOLOUTPUTSIZE - 1] = '\0';
        }
        if(jargsobj)cJSON_Delete(jargsobj);
toolret:
        if(fail_res)snprintf(msg->content,TOOLOUTPUTSIZE,"[Failed On this tool]: %s",fail_res);
        /* Guarantee valid UTF-8: a tool may have truncated its output in the
         * middle of a multi-byte character, which would break the JSON request. */
        if(msg->content)claw_utf8_sanitize(msg->content);
        #ifdef ClawTest
        ClawPrint("content: %s\ntoolid: %s\ntype: %d\n",msg->content,msg->tool_id,msg->type);
        #endif
        if(claw_AddMsg(pf,msg)==ClawError)ClawPrint("Failed to Add message");
    }

    cJSON_Delete(root);
    if(Opt==ClawShared)MUTEX_UNLOCK(ClawMutex4);
    return a>0;
fail:
    if(Opt==ClawShared)MUTEX_UNLOCK(ClawMutex4);
    return 0;

}
