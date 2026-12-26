#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <stdint.h>
#include <ccoreAPI.h>
#include <CCoreMem.h>
#include <ccoreUtils.h>

extern GeneralMutex ClawMutex7;
extern GeneralMutex ClawMutex1;
typedef struct EventQueue
{
    claw_event PendingEvents[CLAW_MAX_PENDING_EVENT];
    void* thread;
    GeneralMutex Mutex;
    void* SemaphoreState;
    void* SemaphoreIn;
    void* SemaphoreOut;
    
    char count;
    unsigned char In;
    unsigned char Out;
    unsigned int ID;
}EventQueue;

static EventQueue ClawMainQueue={
    .PendingEvents={0},
    .thread=NULL,
    .Mutex=NULL,
    .SemaphoreState=NULL,
    .SemaphoreIn=NULL,
    .SemaphoreOut=NULL,
    .Mutex=NULL,
    .In=0,
    .count=0,
    .Out=0,
    .ID=0
};

char Claw_CleanUp(claw_profile* pf,char flag){
    if(flag>>0 & 0x01)//remove earliest round to save memory,need parameter count
    {
        CcoreMem_RemoveBlock(pf->Memory,0);
        char i=CcoreMem_GetBlock(pf->Memory,0,NULL,NULL);
        while (i=CcoreMem_GetBlock(pf->Memory,0,NULL,NULL)!=claw_message_type_user&&i!=claw_message_type_llm)
        if(CcoreMem_RemoveBlock(pf->Memory,0)==CcoreMemERROR)break;
    }
    
    if(flag>>3 & 0x01)//remove Latest round
    {
        for (
            char tp = claw_message_type_empty;
            tp!=claw_message_type_user&&tp!=claw_message_type_system;
            tp=CcoreMem_GetBlock(pf->Memory,pf->Memory->UseCount-1,NULL,NULL)
        )if(CcoreMem_RemoveBlock(pf->Memory,pf->Memory->UseCount-1)==CcoreMemERROR)break;
        CcoreMem_RemoveBlock(pf->Memory,pf->Memory->UseCount-1);
    }

    if(flag>>1 & 0x01)//fix potentially corrupted message sequence
    {
    char current=0;
    char previous=claw_message_type_system;
    unsigned int ct=pf->Memory->UseCount;
    for (unsigned char i = 0; i < ct; i++){
        current=CcoreMem_GetBlock(pf->Memory,i,NULL,NULL);
        switch (current)
        {
            case claw_message_type_llm:
                if(previous==current)CcoreMem_RemoveBlock(pf->Memory,i);
                else previous=current;
                break;
            case claw_message_type_system:
                if(previous==current)CcoreMem_RemoveBlock(pf->Memory,i);
                else previous=current;
                previous=current;    
                break;
            case claw_message_type_user:
                if(previous==current)CcoreMem_RemoveBlock(pf->Memory,i);
                else previous=current;
                break;
            case claw_message_type_tool:
                if(previous==claw_message_type_user||previous==claw_message_type_system)CcoreMem_RemoveBlock(pf->Memory,i);
                else previous=current;
                break;
        }
    }
    current=CcoreMem_GetBlock(pf->Memory,pf->Memory->UseCount-1,NULL,NULL);
    while (
        current==claw_message_type_tool||
        current==claw_message_type_user
    ){
        CcoreMem_RemoveBlock(pf->Memory,pf->Memory->UseCount-1);
        current=CcoreMem_GetBlock(pf->Memory,pf->Memory->UseCount-1,NULL,NULL);    
    }
    }
    
    if(flag>>2 & 0x01)CcoreMem_Compact(pf->Memory);//conduct cleanup operation to compress memory usage
    return ClawOK;
}

static char Claw_UpdatePool_tool(claw_profile* pf,claw_msg* msg){
    if(!msg||!pf)return claw_round_state_Unknown;
    if(msg->llm.llm_toolcall)return claw_util_toolexecute(pf,msg)==1?claw_round_state_ToolOutput:claw_round_state_ToolFalse;
    return claw_round_state_END;
}

static char Claw_UpdatePool_user(claw_profile* pf,claw_msg* msg,char** Raw){
    if(!pf||!msg)return claw_round_state_Unknown;
    msg->type=claw_message_type_llm;
    char flag=0;
    char* ret_json=NULL;
    Claw_JsonBuilder_t jb={0};
    int ret=claw_util_Httppost(pf,&jb,NULL,&ret_json);
    if(ret!=200){
        msg->content="...";
        msg->llm.llm_toolcall=NULL;
        flag=claw_round_state_NoInternet;
        goto end;
    }
    if(claw_util_llm_parser(ret_json,msg)!=ClawOK){
        msg->content="...";
        msg->llm.llm_toolcall=NULL;
        flag=claw_round_state_FalsePayload;
        goto end;
    }
end:
    if(Raw)*Raw=ret_json;
    else if(ret_json)CLAW_FREE(ret_json);
    return flag;
}

static char Claw_UpdatePool_system(claw_profile* pf,claw_msg* msg,char** Raw){
    return Claw_UpdatePool_user(pf,msg,Raw);
}

static void ProcessRound(claw_event* evt){
    claw_round_state state=claw_round_state_OK;
    claw_msg msg={.type=claw_message_type_user};
    char* RawData=NULL;
    while(state==claw_round_state_OK||state==claw_round_state_ToolOutput){
        
        switch (msg.type)
        {
        case claw_message_type_llm:
            state=Claw_UpdatePool_tool(evt->profile,&msg);
            break;
        case claw_message_type_system:
            state=Claw_UpdatePool_system(evt->profile,&msg,&RawData);
            break;
        case claw_message_type_user:
            state=Claw_UpdatePool_user(evt->profile,&msg,&RawData);
            break;
        case claw_message_type_tool:
            state=Claw_UpdatePool_user(evt->profile,&msg,&RawData);
            break;
        default:
            state=claw_round_state_Unknown;
            break;
        }
        if(
            state!=claw_round_state_END&&//skip this event since it should not do anything
            msg.type!=claw_message_type_tool//skip tool output since Claw_UpdatePool_tool handles it already
        )claw_AddMsg(evt->profile,&msg);
        // state=claw_round_state_NoMem;
        switch (state)
        {
        case claw_round_state_OK://continue
            ((claw_profile*)evt->profile)->tokenin+=msg.llm.tokenin;
            ((claw_profile*)evt->profile)->tokenout+=msg.llm.tokenout;
            if(evt->ChannelResponse)evt->ChannelResponse(evt->Whom,((claw_profile*)evt->profile)->ID,msg.content);
            break;
        case claw_round_state_END://exit
            break;
        case claw_round_state_NoInternet://exit
            if(evt->ChannelResponse)evt->ChannelResponse(evt->Whom,((claw_profile*)evt->profile)->ID,RawData);
            break;
        case claw_round_state_NoMem://exit
            if(evt->ChannelResponse)evt->ChannelResponse(evt->Whom,((claw_profile*)evt->profile)->ID,"[Failed when processing, round is aborted early , Cause : cant not allocate a suitable block(OOM)]\n");
            break;
        case claw_round_state_FalsePayload://exit
            if(evt->ChannelResponse)evt->ChannelResponse(evt->Whom,((claw_profile*)evt->profile)->ID,"[Failed when processing, round is aborted early , Cause : Failed to parse payload returned from server, probably too many ToolCall]\n");
            break;
        case claw_round_state_Unknown://exit
            if(evt->ChannelResponse)evt->ChannelResponse(evt->Whom,((claw_profile*)evt->profile)->ID,"[Failed when processing, round is aborted early , Cause : The context is corrupted]\n");
            break;
        case claw_round_state_ToolFalse://exit
            if(evt->ChannelResponse)evt->ChannelResponse(evt->Whom,((claw_profile*)evt->profile)->ID,"[Failed when processing, round is aborted early , Cause : Tool payload cant be parsed, use /context reverse to clean up corrupted block]\n");
            break;
        case claw_round_state_ToolOutput://continue and refill RawData
            if(RawData)CLAW_FREE(RawData);
            RawData=NULL;
            break;
        }
        
    }
    if(RawData)CLAW_FREE(RawData);
}

static ClawMainLoop(ClawQueueLoop,p){
    char _i=1;    
    EventQueue* Q=p;
    if(!Q||Q->count!=0){
        ClawPrint("Error: Thread [%d] is running Already!\n",Q->ID);
        goto finish;
    }else{
        Q->count=1;
        SEM_POST((Q->SemaphoreState));
    }
    while (Q->count)
    {
        SEM_WAIT((Q->SemaphoreOut));
        MUTEX_LOCK((Q->Mutex));
        claw_event evt=Q->PendingEvents[Q->Out];
        Q->Out=(Q->Out+1)%CLAW_MAX_PENDING_EVENT;
        claw_profile* pf=(claw_profile*)evt.profile;
        if(!pf->state&&evt.type!=claw_event_new_connection)evt.type=claw_event_noprofile;//skipped
        MUTEX_UNLOCK((Q->Mutex));
        switch (evt.type)
        {
        case claw_event_UserRound:
            {
                claw_msg msg={0};
                msg.type=claw_message_type_user;
                msg.content=evt.payload;
                msg.user.user_id=evt.UserName;
                msg.user.user_img=evt.Img;
                if(claw_AddMsg(pf,&msg)!=ClawOK){
                    if(evt.ChannelResponse)evt.ChannelResponse(evt.Whom,pf->ID,"[Failed to start new User round: cant add a new block]\n");
                }
                else ProcessRound(&evt);
            }
            break;
        case claw_event_UserCommand://Run commands here
            {
                char* output = Claw_Command(pf,evt.payload);
                if(!output)output="[Failed to execute command]";
                if(evt.ChannelResponse)evt.ChannelResponse(evt.Whom,pf->ID,output);
                //Claw_Command Must lock this and will not release it , for the static buffer is used later outside Claw_Command
                MUTEX_UNLOCK(ClawMutex1);
            }
            break;
        //Not Supported By most LLM provider . so go through UserRound
        // case claw_event_SystemRound:
        //     {
        //         claw_msg msg={0};
        //         msg.type=claw_message_type_system;
        //         msg.content=evt.payload;
        //         if(claw_AddMsg(pf,&msg)!=ClawOK){if(evt.ChannelResponse)evt.ChannelResponse(evt.Whom,pf->ID,"[Failed to start new System round: cant add a new block]\n");}
        //         else ProcessRound(&evt);
        //     }
        //     break;
        case claw_event_disconnect:
            Q->count-=1;
            CcoreMem_DeInit(pf->Memory,1);
            CLAW_FREE(pf->Memory);
            if(pf->parameter.SystemPrompt)CLAW_FREE(pf->parameter.SystemPrompt);
            if(pf->llm.api)CLAW_FREE(pf->llm.api);
            pf->llm.api=NULL;
            pf->parameter.SystemPrompt=NULL;
            pf->Memory=NULL;
            pf->state=0;
            pf->tokenin=0;
            pf->tokenout=0;
            SEM_POST((pf->Queue->SemaphoreState));
            ClawPrint("Queue Thread [%d]: profile %d detached and deinitiated, current count: %d\n",Q->ID,pf->ID,Q->count);
            break;
        case claw_event_new_connection:
            if(!pf->state)
            {
                if(_i)_i=0;
                else Q->count+=1;
                pf->Memory=CLAW_CALLOC(sizeof(CCoreMem),1);
                CcoreMem_Init(pf->Memory,pf->parameter.MemoryPage);
                if(!pf->Memory||!pf->Memory->Mem){
                    ClawPrint("Queue Thread [%d]: Profile [%d] failed to initiate\n",Q->ID,pf->ID);    
                }else  pf->state=1;
                pf->tokenin=0;
                pf->tokenout=0;
                ClawPrint("Queue Thread [%d]: New profile [%d] attached and initiated, current count: %d\n",Q->ID,pf->ID,Q->count);
            }else{
                ClawPrint("Queue Thread [%d]: Profile [%d] is attached and running already\n",Q->ID,pf->ID);
            }
            SEM_POST((pf->Queue->SemaphoreState));
            break;
        default:
            ClawPrint("Queue Thread [%d]: False Event was skipped: Type : %d , ID : %d\n",Q->ID,evt.type,pf->ID);
            break;
        }
        if(evt.CleanUp)evt.CleanUp(&evt);
        SEM_POST((Q->SemaphoreIn));
    }
    finish:
    #ifndef CLAW_ESP32
    return 0;
    #else
    vTaskDelete(NULL);
    #endif
}

char claw_profile_PostEvent(claw_profile* pf,claw_event* event){
    if(!ClawMutex7)MUTEX_CREATE(ClawMutex7);
    EventQueue* Q=pf->Queue;//?pf->Queue:&ClawMainQueue;
    if(!Q||!Q->Mutex||Q->count==0)return ClawError;
    SEM_WAIT((Q->SemaphoreIn));
    MUTEX_LOCK((Q->Mutex));
    event->profile=pf;
    Q->PendingEvents[Q->In]=*event;
    Q->In=(Q->In+1)%CLAW_MAX_PENDING_EVENT;
    MUTEX_UNLOCK((Q->Mutex));
    SEM_POST((Q->SemaphoreOut));
    MUTEX_UNLOCK(ClawMutex7);
    return ClawOK;
}

void claw_profile_run(claw_profile* pf,EventQueue* q,char mode){
    static unsigned int IDs=1;
    if(!ClawMutex7)MUTEX_CREATE(ClawMutex7);
    MUTEX_LOCK((ClawMutex7));
    if(!pf->Queue){//Initialize/Bind to a EventQueue
        if(q)pf->Queue=q;
        else if(mode){
            pf->Queue=CLAW_CALLOC(sizeof(EventQueue),1);
            pf->Queue->ID=IDs;
            IDs++;
        }
        else pf->Queue=&ClawMainQueue;
        if(!pf->Queue->Mutex)MUTEX_CREATE((pf->Queue->Mutex));
        if(!pf->Queue->SemaphoreIn)SEM_CREATE((pf->Queue->SemaphoreIn),CLAW_MAX_PENDING_EVENT,CLAW_MAX_PENDING_EVENT);
        if(!pf->Queue->SemaphoreOut)SEM_CREATE((pf->Queue->SemaphoreOut),CLAW_MAX_PENDING_EVENT,0);
        if(!pf->Queue->SemaphoreState)SEM_CREATE((pf->Queue->SemaphoreState),1,0);
    }
    if(pf->Queue->count==0){//start a new thread on EventQueue
        THREAD_CREATE(pf->Queue->thread,ClawQueueLoop,pf->Queue);
        if(!pf->Queue->thread){goto fail;}
        SEM_WAIT((pf->Queue->SemaphoreState));
        ClawPrint("Queue Thread [%d] is initialized\n",pf->Queue->ID);
    }
    {//block till event is done
        claw_event evt={
            .type=claw_event_new_connection,
            // .Id=pf->ID
        };
        claw_profile_PostEvent(pf,&evt);
        SEM_WAIT((pf->Queue->SemaphoreState));
    }
    MUTEX_UNLOCK((ClawMutex7));
    return;
fail:
    MUTEX_UNLOCK((ClawMutex7));
    ClawPrint("Failed to start a new loop\n");
    return;
}

void claw_profile_stop(claw_profile* pf){
    if(!ClawMutex7)MUTEX_CREATE(ClawMutex7);
    MUTEX_LOCK((ClawMutex7));    
    if(!pf->state){MUTEX_UNLOCK((ClawMutex7));return;}
    char count=pf->Queue->count;
    {//block till event is done    
        claw_event Evt={
            .type=claw_event_disconnect,
            // .Id=pf->ID
        };
        claw_profile_PostEvent(pf,&Evt);
        SEM_WAIT((pf->Queue->SemaphoreState));
    }
    if(count==1){//Last count, the thread is terminated afterward
        THREAD_JOIN(pf->Queue->thread);
        SEM_DESTROY((pf->Queue->SemaphoreIn));
        SEM_DESTROY((pf->Queue->SemaphoreOut));
        unsigned int Id=pf->Queue->ID;
        if(Id!=0)CLAW_FREE(pf->Queue);
        ClawPrint("Queue Thread [%d] is deleted\n",Id);
    }
    pf->Queue=NULL;
    MUTEX_UNLOCK((ClawMutex7));
}

char claw_AddMsg(claw_profile* pf,claw_msg* msg){
    // unsigned char msg_count=pf->Memory->UseCount;
    CcoreMemNugget* array[4]={0};
    unsigned char count=0;
    if(!msg->content||msg->type==0)return ClawError;
    CcoreMemNugget ngs_msg={
        .memberName="msg",
        .memberPtr=msg->content,
        .size=msg->content?strlen(msg->content)+1:0
    };
    array[count++]=&ngs_msg;

    char flag=0;
    switch (msg->type)
    {
    case claw_message_type_llm:
    {
        CcoreMemNugget ngs_llmtoolcall={
            .memberName="llmtoolcall",
            .memberPtr=msg->llm.llm_toolcall,
            .size=msg->llm.llm_toolcall?strlen(msg->llm.llm_toolcall)+1:0
        };
        CcoreMemNugget ngs_llmreasoning={
            .memberName="llmreasoning",
            .memberPtr=msg->llm.llm_reasoning,
            .size=(msg->llm.llm_reasoning&&msg->llm.llm_reasoning[0])?strlen(msg->llm.llm_reasoning)+1:0
        };
        if(ngs_llmtoolcall.memberPtr)array[count++]=&ngs_llmtoolcall;
        //Do not add reasoning content to memory , and it is not converted yet
        // if(ngs_llmreasoning.memberPtr&&ngs_llmreasoning.size>0)array[count++]=&ngs_llmreasoning;
        flag=CcoreMem_AddBlock(pf->Memory,array,count,claw_message_type_llm);
    }
        break;
    case claw_message_type_tool:
    {
        CcoreMemNugget ngs_toolid={
            .memberName="toolid",
            .memberPtr=msg->tool_id,
            .size=msg->tool_id?strlen(msg->tool_id)+1:0
        };
        if(ngs_toolid.memberPtr)array[count++]=&ngs_toolid;
        else return ClawError;
        flag=CcoreMem_AddBlock(pf->Memory,array,count,claw_message_type_tool);
    }
        break;
    case claw_message_type_user:
    {
        CcoreMemNugget ngs_Id={
            .memberName="Id",
            .memberPtr=msg->user.user_id,
            .size=msg->user.user_id?strlen(msg->user.user_id)+1:0
        };
        CcoreMemNugget ngs_userimg={0};
        if(msg->user.user_img){
            unsigned char imgref[sizeof(uintptr_t)+1]={0};
            uintptr_t addr=(uintptr_t)msg->user.user_img;
            memcpy(imgref,&addr,sizeof(addr));
            imgref[sizeof(addr)]=2;//one for GetSize one for Building
            ngs_userimg.memberName="userimg";
            ngs_userimg.memberPtr=imgref;
            ngs_userimg.size=sizeof(imgref);
        }
        if(ngs_Id.memberPtr)array[count++]=&ngs_Id;
        if(ngs_userimg.memberPtr)array[count++]=&ngs_userimg;
        flag=CcoreMem_AddBlock(pf->Memory,array,count,claw_message_type_user);
    }
        break;
    case claw_message_type_system:
    {
        flag=CcoreMem_AddBlock(pf->Memory,array,count,claw_message_type_system);
    }
        break;
    default:
        return ClawError;
    }
    if(pf->Memory->UseCount>=pf->parameter.MaxMessage||flag==CcoreMemNOMEM)Claw_CleanUp(pf,0x01);
    
    return flag!=CcoreMemERROR?ClawOK:ClawError;

}

char claw_GetMsg(claw_profile* pf,unsigned int index,claw_msg* output){
    CcoreMemNugget array[4]={0};
    unsigned char count=4;
    char type=CcoreMem_GetBlock(pf->Memory,index,&count,array);
    if(type==0)return 0;
    memset(output, 0, sizeof(*output));
    output->type=type;
    output->content=array[0].memberPtr;
    switch (type)
    {
    case claw_message_type_llm:
        for (unsigned char i = 1; i < count; i++)
        {
            char* name = array[i].memberName;
            if(!name)continue;
            if(strcmp(name,"llmtoolcall")==0){
                output->llm.llm_toolcall=array[i].memberPtr;
            }else if(strcmp(name,"llmreasoning")==0){
                output->llm.llm_reasoning=array[i].memberPtr;
            }
        }
        
        break; 
    case claw_message_type_user:
        output->user.user_id=NULL;
        output->user.user_img=NULL;
        for (unsigned char i = 1; i < count; i++)
        {
            char* name = array[i].memberName;
            if(!name)continue;
            if(strcmp(name,"Id")==0){
                output->user.user_id=array[i].memberPtr;
            }else 
            if(strcmp(name,"userimg")==0){
                if(array[i].size>=sizeof(uintptr_t)+1){
                    uintptr_t addr=0;
                    memcpy(&addr,array[i].memberPtr,sizeof(addr));
                    if(((char*)array[i].memberPtr)[sizeof(addr)]!=0){//reference - 1
                        output->user.user_img=(char*)addr;
                        ((char*)array[i].memberPtr)[sizeof(addr)]--;
                    }else
                    {
                        output->user.user_img=NULL;
                    }
                }else{
                    output->user.user_img=NULL;
                }
            }
        }
        break;
    case claw_message_type_tool:
        for (unsigned char i = 1; i < count; i++)
        {
            char* name = array[i].memberName;
            if(!name)continue;
            if(strcmp(name,"toolid")==0){
                output->tool_id=array[i].memberPtr;
            }
        }
        break;
    default:
        break;
    }
    return type;
}
