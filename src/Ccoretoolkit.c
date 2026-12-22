#include <ccoreAPI.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <ccoreUtils.h>
extern GeneralMutex ClawMutex6;

claw_toolkit* ClawToolKits[CLAW_MAX_TOOLKITS]={0};//Global Toolkits
unsigned char ClawToolKits_count=0;

char claw_toolkit_register(const claw_toolkit *tools) {
    if(!tools)return ClawError;
    if(!ClawMutex6)MUTEX_CREATE((ClawMutex6));
    MUTEX_LOCK(ClawMutex6);
    claw_toolkit_iterator it=claw_toolkit_find(ClawToolKits,CLAW_MAX_TOOLKITS,tools->name);
    if(it)goto fail;//it exists
    it=NULL;
    it=claw_toolkit_find(ClawToolKits,CLAW_MAX_TOOLKITS,NULL);
    if(it)(*it)=(claw_toolkit*)tools;
    else goto fail;//no empty slot
    ClawToolKits_count++;
    MUTEX_UNLOCK(ClawMutex6);
    return ClawOK;
    fail:
    MUTEX_UNLOCK(ClawMutex6);
    return ClawError;
}

char claw_toolkit_unregister(char* toolKitName){
    if(!toolKitName)return ClawError;
    if(!ClawMutex6)MUTEX_CREATE((ClawMutex6));
    MUTEX_LOCK(ClawMutex6);
    claw_toolkit_iterator it=claw_toolkit_find(ClawToolKits,CLAW_MAX_TOOLKITS,toolKitName);
    if(it)*it=NULL;
    else goto fail;
    ClawToolKits_count--;
    MUTEX_UNLOCK(ClawMutex6);
    return ClawOK;
    fail:
    MUTEX_UNLOCK(ClawMutex6);
    return ClawError;
}

char claw_profile_enable_toolkit(claw_profile* pf,char* name){
    if(!ClawMutex6)MUTEX_CREATE((ClawMutex6));
    MUTEX_LOCK(ClawMutex6);
    claw_toolkit_iterator it=claw_toolkit_find(ClawToolKits,CLAW_MAX_TOOLKITS,name);
    claw_toolkit_iterator it2=claw_toolkit_find(pf->toolkits,CLAW_MAX_PROFILE_TOOLKITS,name);
    if(!it||it2)goto fail;
    it2=claw_toolkit_find(pf->toolkits,CLAW_MAX_PROFILE_TOOLKITS,NULL);
    if(!it2)goto fail;
    *it2=*it;
    pf->ToolCount+=(*it)->count;
    pf->ToolkitCount++;
    MUTEX_UNLOCK(ClawMutex6);
    return ClawOK;
    fail:
    MUTEX_UNLOCK(ClawMutex6);
    return ClawError;
}

char claw_profile_disable_toolkit(claw_profile* pf,char* ToolKitName){
    if(!ClawMutex6)MUTEX_CREATE((ClawMutex6));
    MUTEX_LOCK(ClawMutex6);
    claw_toolkit_iterator it=claw_toolkit_find(pf->toolkits,CLAW_MAX_PROFILE_TOOLKITS,ToolKitName);
    if(!it)goto fail;
    pf->ToolCount-=(*it)->count;
    pf->ToolkitCount--;
    *it=NULL;
    MUTEX_UNLOCK(ClawMutex6);
    return ClawOK;
    fail:
    MUTEX_UNLOCK(ClawMutex6);
    return ClawError;
}

char claw_profile_assign_toolkit(claw_profile* pf,const claw_toolkit* tk){
    if(!tk||!tk->count||!tk->name||!tk->tools)return ClawError;
    if(!ClawMutex6)MUTEX_CREATE((ClawMutex6));
    MUTEX_LOCK(ClawMutex6);
    claw_toolkit_iterator it=claw_toolkit_find(pf->toolkits,CLAW_MAX_PROFILE_TOOLKITS,tk->name);
    if(it)goto fail;
    it=NULL;
    it=claw_toolkit_find(pf->toolkits,CLAW_MAX_PROFILE_TOOLKITS,NULL);
    if(!it)goto fail;
    *it=(claw_toolkit*)tk;
    pf->ToolkitCount++;
    pf->ToolCount+=tk->count;
    MUTEX_UNLOCK(ClawMutex6);
    return ClawOK;
    fail:
    MUTEX_UNLOCK(ClawMutex6);
    return ClawError;
}

claw_toolkit_iterator claw_toolkit_find(claw_toolkit** Base,unsigned char Sz,char* name){
    claw_toolkit_iterator it=NULL;
    for (unsigned char i= 0; i <Sz; i++)
    {
        claw_toolkit** tk=Base+i;
        if((*tk)==NULL)
        {
            if(name)continue;
            else {//Empty slot
                it=tk;
                break;
            }
        }
        if((name)&&((*tk)->name)&&!strcmp((*tk)->name,name))
        {//Matched item
            it=tk;
            break;
        }
    }
    return it;
}

char claw_tool_iterate(claw_toolkit** Base,unsigned char Sz,unsigned char *AtKit,unsigned char* AtTool){
    unsigned int kit = *AtKit;
 
    if (kit < Sz && Base[kit] && Base[kit]->count &&
        (unsigned int)*AtTool + 1 < (unsigned int)Base[kit]->count) {
        *AtTool = *AtTool + 1;
        return 1;
    }
   
    for (kit = kit + 1; kit < Sz; kit++) {
        if (Base[kit] && Base[kit]->count) {
            *AtKit = (unsigned char)kit;
            *AtTool = 0;
            return 1;
        }
    }
    *AtKit = (unsigned char)Sz;
    *AtTool = 0;
    return 0;
}

// char claw_tool_iterate(claw_toolkit** Base,unsigned char Sz,unsigned char *AtKit,unsigned char* AtTool){
//     while (*AtKit<Sz)
//     {
//         if(
//             !Base[*AtKit]||
//             Base[*AtKit]->count-1==*AtTool
//         ){
//             *AtKit=*AtKit+1;
//             *AtTool=0;
//             continue;
//         }
//         *AtTool=*AtTool+1;
//         break;
//     }
//     return *AtKit<Sz;
// }