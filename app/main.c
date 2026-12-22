#include <ccoreAPI.h>
#include "./toolkits/scheduler/scheduler.h"
#if defined(CLAW_LINUX)
#include "./toolkits/bash/bash.h"
#include "./toolkits/fileedit/fileedit.h"
#endif
#include <stdio.h>
#include <string.h>
#include <cJSON.h>
#include <stdlib.h>
#define BF1SIZE 1024

char Bf1[BF1SIZE]={0};

void Responder1(void* Whom,unsigned int ID,char* S){
    //char* bf=calloc(1024*10,1);
    //snprintf(bf,1024*10,"{\"reply\":\"%s\"}",S);
    //cJSON* root=cJSON_Parse(bf);
    //if(!root){printf("[%d] : %s\n",ID,S);free(bf);return;}
    //cJSON* reply_=cJSON_GetObjectItem(root,"reply");
    //printf("[%d] : %s\n",ID,reply_->valuestring);
    printf("[%d] : %s\n",ID,S);
    //free(bf);
    //cJSON_Delete(root);
}

void Cleaner1(void* v){ 
    claw_event* evt=v;
    if(evt->Img)free(evt->Img);

}

/* Scheduler 触发示例：把到期任务文本作为 SystemRound 投递到对应 profile 的队列。
 * 真实应用中按需要设置 Whom / ChannelResponse（参考 ESPclaw1 的 telegrambot_trigger）。 */
static void SchedulerCleanup(void* v){
    claw_event* evt=(claw_event*)v;
    if(evt && evt->payload)free(evt->payload);
}

static void SchedulerTrigger(void* pf_,const char* task_text){
    claw_profile* pf=(claw_profile*)pf_;
    if(!pf||!task_text||!task_text[0])return;
    size_t len=strlen(task_text);
    char* payload=(char*)malloc(len+1);
    if(!payload)return;
    memcpy(payload,task_text,len+1);
    claw_event evt={0};
    evt.type=claw_event_UserRound;
    evt.payload=payload;
    evt.ChannelResponse=Responder1;
    evt.CleanUp=SchedulerCleanup;
    evt.UserName="Scheduler";
    evt.Whom=&pf->ID;
    if(claw_profile_PostEvent(pf,&evt)!=ClawOK)free(payload);
}

int main(){
    // toolkit_files_register();
    toolkit_scheduler_register();
    scheduler_set_trigger(SchedulerTrigger);
#if defined(CLAW_LINUX)
    toolkit_bash_register();
    toolkit_fileedit_register();
#endif
    
    claw_profile pro1={
        .ID=1,
        .Root=NULL,
        .llm.api=NULL,
        .llm.model="deepseek-v4-flash",
        .llm.Provider=CLAW_PROVIDER_DEEPSEEK,
        .parameter.max_tokens=8000,
        .parameter.stream=0,
        .parameter.temperature=0.9,
        .parameter.tool_choice=1,
        .parameter.ReasoningEffort=0,
        .parameter.top_p=1,
        .parameter.MemoryPage=50,
        .parameter.MaxMessage=50
    };    
    claw_profile_enable_toolkit(&pro1,"Scheduler");
    claw_profile_enable_toolkit(&pro1,"Bash");
    claw_profile_enable_toolkit(&pro1,"FileEdit");
    claw_profile_run(&pro1,NULL,ClawShared);
    
    while (1)
    {
        printf("\n>>");
        fgets(Bf1,BF1SIZE,stdin);
        Bf1[strlen(Bf1)-1]='\0';
        if(!strcmp(Bf1,"/exit0"))break;
        claw_event evt={
            .type=Bf1[0]=='/'?claw_event_UserCommand:claw_event_UserRound,
            .payload=Bf1,
            // .Img=read_img,
            .ChannelResponse=Responder1,
            .CleanUp=Cleaner1,
            .UserName="UserA",
            .Whom=&(pro1.ID)
        };
        claw_profile_PostEvent(&pro1,&evt);
        
    }
    claw_profile_stop(&pro1);
    scheduler_clear(&pro1);
    toolkit_scheduler_shutdown();
    // claw_profile_stop(&pro1);
    // claw_profile_stop(&pro2);
    return 0;
}
