#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <stdio.h>
#include <CCoreMem.h>
#include <ccoreUtils.h>
#define indexAextendB(a,b) (a+b)
#define BLKTYPE(it) (it.AtBlk->type)
#define NUGGETCNT(ctx,it) (*(ctx->Mem + indexAextendB(it.AtBlk->From,0)))
#define indexLength(from,to) (to-from+1)
#pragma pack(push, 1)
// unsigned long count_11=0;
#pragma pack(pop)

static inline void CcoreIterate(CcoreMemIterator* it){
    if(!it->AtChunk)return;
    if(it->InChunkAbsIndex==CcoreMemChunkCap-1){
        it->AtChunk=it->AtChunk->next;
        it->AtBlk=it->AtChunk?it->AtChunk->BlkArray:NULL;
        it->InChunkAbsIndex=0;
    }else
    {
        it->AtBlk++;
        it->InChunkAbsIndex++;
    }
}

static char CcoreMem_GetPosition(CCoreMem* ctx,unsigned int ValidIndex,CcoreMemIterator* it){
    if(!ctx|!ctx->FirstChunk|!ctx->Mem|ctx->UseCount<=ValidIndex)return CcoreMemERROR;
    it->AtChunk=ctx->FirstChunk;
    it->InChunkAbsIndex=0;
    it->AtBlk=ctx->FirstChunk->BlkArray;
    it->index=0;
    CcoreMemIterator* cached=(CcoreMemIterator*)(ctx->cache+1);
    if(*(ctx->cache+0)&&cached->index<=ValidIndex+1){
        *it=*cached;
        it->index--;
    }

    while(1){
        if(!it->AtBlk)return CcoreMemERROR;
        if(BLKTYPE((*it))!=0)it->index++;
        if(it->index==ValidIndex+1)break;
        CcoreIterate(it);
        // count_11++;
    }
    
    *(ctx->cache+0)=1;
    *cached=*it;
    // memcpy(ctx->cache+1,it,sizeof(CcoreMemIterator));
    return CcoreMemOK;
}

char CcoreMem_Init(CCoreMem* ctx,unsigned char mem_page){
    if(ctx->UseCount!=0||ctx->Mem)return CcoreMemERROR;
    if(mem_page<=CcoreMemReservedPage){
        printf("Too less Pages, default to CcoreMemReservedPage+1");
        mem_page=CcoreMemReservedPage+1;
    }
    ctx->FirstChunk=CLAW_CALLOC(sizeof(CcoreMemChunk),1);
    ctx->UseCount=0;
    ctx->MemSize=CcoreMemPAGE*mem_page;
    // ctx->MemBufSize=CcoreMemPAGE*buf_page;
    ctx->MemRestFrom=0;
    ctx->MemRestTo=ctx->MemSize-1;
    ctx->Mem=CLAW_CALLOC(ctx->MemSize,1);
    // ctx->MemBuf=calloc(ctx->MemBufSize,1);
    // ctx->cache=calloc(sizeof(CcoreMemIterator)+1,1);
    if(!ctx->Mem||!ctx->FirstChunk)return CcoreMemNOMEM;
    ctx->FirstChunk->ChunkIndex=0;
    return CcoreMemOK;
}

char CcoreMem_DeInit(CCoreMem* ctx,char flag){
    *(ctx->cache)=0;
    ctx->MemRestFrom=0;
    ctx->MemRestTo=ctx->MemSize-1;
    ctx->MemUsedSize=0;
    ctx->RemvCount=0;
    ctx->UseCount=0;
    CcoreMemChunk* first=ctx->FirstChunk;
    if(first){
        CcoreMemChunk* i=first->next;
        while (i)
        {
            first->next=i->next;
            CLAW_FREE(i);
            i=first->next;
        }
        first->next=NULL;
        first->ChunkIndex=0;
        first->InUse=0;
        // first->BlockOccupied=0;
        memset(first->BlkArray,0,sizeof(first->BlkArray));
    }
    if(!flag)return CcoreMemOK;
    CLAW_FREE(first);
    CLAW_FREE(ctx->Mem);
    // free(ctx->cache);
    // free(ctx->MemBuf);
    memset(ctx,0,sizeof(CCoreMem));
    // printf("\nTotal Iteration count : %d\n",iii);
    return CcoreMemOK;
}
 
// static char CcoreMem_RemoveBlock_(CCoreMem* ctx,unsigned int index,char flag){

char CcoreMem_RemoveBlock(CCoreMem* ctx,unsigned int index){
    CcoreMemIterator pos={0};
    if(CcoreMemOK!=CcoreMem_GetPosition(ctx,index,&pos))return CcoreMemERROR;
    ctx->RemvCount++;
    if(pos.AtChunk->InUse>0)pos.AtChunk->InUse--;
    // pos.AtChunk->BlockOccupied=pos.AtChunk->InUse;
    BLKTYPE(pos)=0;
    *(ctx->cache)=0;
    ctx->UseCount--;
    unsigned int cleanupsize=indexLength(pos.AtBlk->From,pos.AtBlk->To);
    ctx->MemUsedSize-=cleanupsize;
    if(ctx->RemvCount==CcoreMemAutoDeletion){CcoreMem_Compact(ctx);ctx->RemvCount=0;}
    if(index==0){//try to extend available space indicator
        CcoreMemIterator pos2={0};
        if(ctx->MemRestTo==ctx->MemSize-1)ctx->MemRestFrom=0;//pointer jump back to start
        if(CcoreMem_GetPosition(ctx,0,&pos2)==CcoreMemOK){
            if(pos2.AtBlk->From==0)ctx->MemRestTo=ctx->MemSize-1;
            else if(pos2.AtBlk->From!=pos.AtBlk->To+1)ctx->MemRestTo=pos2.AtBlk->From-1;
            else ctx->MemRestTo=pos.AtBlk->To;
        }
        else ctx->MemRestTo=ctx->MemSize-1;
        // printf("CcoreMem_RemoveBlock(): Cleaned up %dKb of Ram, available ram %.3f , total free ram %.3f\n",
        //     cleanupsize/1024,
        //     (float)indexLength(ctx->MemRestFrom,ctx->MemRestTo)/ctx->MemSize,
        //     (float)(ctx->MemSize-ctx->MemUsedSize)/ctx->MemSize
        // );
    }
    return CcoreMemOK;
}

// char CcoreMem_RemoveBlock(CCoreMem* ctx,unsigned int index){
//     return CcoreMem_RemoveBlock_(ctx,index,index==0?1:0);
// }

char CcoreMem_Compact(CCoreMem* ctx){
    if(!ctx||!ctx->FirstChunk)return CcoreMemERROR;
    char cks=0;
    unsigned int blks=0;
    *(ctx->cache)=0;
    {
        //move chunk elements to empty slots to compact structure (scan the whole chunk chain)
        CcoreMemIterator EmptySlot={0};
        CcoreMemIterator it={
            .AtBlk=ctx->FirstChunk->BlkArray,
            .AtChunk=ctx->FirstChunk,
            .InChunkAbsIndex=0
        };
        while(it.AtChunk)
        {
            char type=BLKTYPE(it);
            if(type==0){
                if(!EmptySlot.AtBlk){
                    EmptySlot.AtBlk=it.AtBlk;
                    EmptySlot.AtChunk=it.AtChunk;
                    EmptySlot.InChunkAbsIndex=it.InChunkAbsIndex;
                }
                blks++;
            }else if(EmptySlot.AtBlk){
                BLKTYPE(EmptySlot)=type;
                EmptySlot.AtBlk->From=it.AtBlk->From;
                EmptySlot.AtBlk->To=it.AtBlk->To;
                EmptySlot.AtChunk->InUse++;
                it.AtChunk->InUse--;
                BLKTYPE(it)=0;
                CcoreIterate(&EmptySlot);
            }
            CcoreIterate(&it);
        }
    }
    {
        //delete empty chunks
        CcoreMemChunk* left=ctx->FirstChunk;
        CcoreMemChunk* right=(CcoreMemChunk*)left->next;
        while (right)
        {
            if(right->InUse==0){
                // printf("CcoreMem_Compact():Remove Empty Chunk at Ck.%d\n",right->ChunkIndex);
                left->next=right->next;
                cks++;
                CLAW_FREE(right);
            }else{
                left=right;
            }
            right=(CcoreMemChunk*)left->next;
        }
        char idx=0;
        for (CcoreMemChunk* i = ctx->FirstChunk; i!=NULL; i=(CcoreMemChunk*)i->next)
        {
            i->ChunkIndex=idx;
            i->InUse=0;
            if(i->next){//非末尾 chunk 在压缩后必然填满 40 槽，无需逐槽统计
                i->InUse=CcoreMemChunkCap;
            }else{
                for(char slot=0; slot<CcoreMemChunkCap; slot++)
                    if(i->BlkArray[slot].type!=0)i->InUse++;
            }
            // i->BlockOccupied=i->InUse;
            idx++;
        }
        // printf("CcoreMem_Compact(): Completed Cleaning, Cleaned %dCks %dBlks, Remaining %dCks %dBlks\n",cks,blks,idx,ctx->UseCount);   
    }
    ctx->RemvCount=0;
    return CcoreMemOK;
}

char CcoreMem_AddBlock(CCoreMem* ctx,CcoreMemNugget** values,unsigned char count,char type){
    if(!values||!ctx||type==0||count==0)return CcoreMemERROR;
    CcoreMemIterator last={0};
    // printf("Add a new block")
    //metadata:
    //0: block nuggets count
    //1: name size of nugget 0
    //2: value size of nugget 0, byte 0 (most significant)
    //3: value size of nugget 0, byte 1
    //4: value size of nugget 0, byte 2
    //5: value size of nugget 0, byte 3 (least significant)
    //6: name size of nugget 1
    //7: value size of nugget 1, byte 0 ... and so on
    //....
    int metadata_size=5*count+1;
    char metadata[metadata_size]; 
    memset(metadata,0,metadata_size); 
    metadata[0]=count;
    unsigned int Query=metadata_size;
    for (unsigned char ngt_i = 0; ngt_i<count;ngt_i++){
         
        unsigned int sz=(*(values+ngt_i))->size;
        unsigned int nameSz=strlen((*(values+ngt_i))->memberName)+1;
        
        if(sz<=1){(*(values+ngt_i))->memberPtr="NULL";sz=5;(*(values+ngt_i))->size=5;}
        if(nameSz<=1){(*(values+ngt_i))->memberName="Defaultstring";nameSz=14;}
        if(nameSz>0xFF)
        return CcoreMemERROR;
        if(sz>ctx->MemSize)
        return CcoreMemERROR;
        Query+=sz+nameSz;
        metadata[1+ngt_i*5]|=nameSz&0xFF;
        metadata[2+ngt_i*5]|=(sz>>24)&0xFF;
        metadata[3+ngt_i*5]|=(sz>>16)&0xFF;
        metadata[4+ngt_i*5]|=(sz>>8)&0xFF;
        metadata[5+ngt_i*5]|=sz&0xFF;
    }
    if(Query>=ctx->MemSize)return CcoreMemERROR;
    //make sure enough space for this block is available
    char cleanup=0;
    while (indexLength(ctx->MemRestFrom,ctx->MemRestTo)<=Query)
    {
        // printf("\nCleaning up due to memory Insufficience : %.3f rest ; %.3f needed \n",
        //     (float)indexLength(ctx->MemRestFrom,ctx->MemRestTo)/ctx->MemSize,
        //     (float)Query/ctx->MemSize
        // );
        cleanup=1;
        // CcoreMem_RemoveBlock_(ctx,0,1);
        if(CcoreMem_RemoveBlock(ctx,0)==CcoreMemERROR)return CcoreMemERROR;
    }
    //locate the block to be recorded on
    if(ctx->UseCount!=0)
    {
        if(CcoreMem_GetPosition(ctx,ctx->UseCount-1,&last)!=CcoreMemOK)return CcoreMemERROR;
        if(last.InChunkAbsIndex==CcoreMemChunkCap-1&&!last.AtChunk->next){
            CcoreMemChunk* new_chunk=CLAW_CALLOC(sizeof(CcoreMemChunk),1);
            if(!new_chunk)return CcoreMemNOMEM;
            last.AtChunk->next=new_chunk;
            new_chunk->ChunkIndex=last.AtChunk->ChunkIndex+1;
        }
        CcoreIterate(&last);
        if(!last.AtChunk||!last.AtBlk)return CcoreMemERROR;
    }else{
        last.AtBlk=ctx->FirstChunk->BlkArray;
        last.AtChunk=ctx->FirstChunk;
        last.InChunkAbsIndex=0;
    }

    {
        if(!ctx->Mem||Query>ctx->MemSize-CcoreMemReservedPage*CcoreMemPAGE)return CcoreMemERROR;        
        last.AtBlk->From=ctx->MemRestFrom;
        //write the meta data
        unsigned int ofsFrom=last.AtBlk->From;
        unsigned int ofsTo=indexAextendB(ofsFrom,metadata_size-1);
        if(ofsTo>ofsFrom)memcpy(ctx->Mem+ofsFrom,metadata,metadata_size);
        else  return CcoreMemERROR;
        for (char ngt_i = 0; ngt_i<count;ngt_i++)
        {
            //write the name of value
            ofsFrom=indexAextendB(ofsTo,1);
            ofsTo=indexAextendB(ofsFrom,metadata[1+ngt_i*5]-1);
            if(ofsTo>=ofsFrom)memcpy(ctx->Mem+ofsFrom,(*(values+ngt_i))->memberName,metadata[1+ngt_i*5]); 
            else return CcoreMemERROR;
            //write the true value
            ofsFrom=indexAextendB(ofsTo,1);
            ofsTo=indexAextendB(ofsFrom,(*(values+ngt_i))->size-1);
            if(ofsTo>=ofsFrom)memcpy(ctx->Mem+ofsFrom,(*(values+ngt_i))->memberPtr,(*(values+ngt_i))->size);
            else return CcoreMemERROR;
             
        }
        last.AtBlk->To=ofsTo;
        ctx->MemRestFrom=indexAextendB(ofsTo,1);
    }

    ctx->UseCount++;
    last.AtChunk->InUse++;
    // last.AtChunk->BlockOccupied=last.AtChunk->InUse;
    BLKTYPE(last)=type;
    ctx->MemUsedSize+=Query;
    // *(ctx->cache)=0;
    // printf("CcoreMem_AddBlock():Add Block at Ck.%d AbsIdx.%d type:%u count:%d\n",last.AtChunk->ChunkIndex,last.InChunkAbsIndex,BLKTYPE(last),NUGGETCNT(ctx,last));
    return cleanup?CcoreMemNOMEM:CcoreMemOK;
}

char CcoreMem_GetBlock(CCoreMem* ctx,unsigned int index,unsigned char* count_,CcoreMemNugget* outputs){
    if(!ctx)return 0;
    CcoreMemIterator target={0};
    if(CcoreMem_GetPosition(ctx,index,&target)!=CcoreMemOK)return 0;
    char type=BLKTYPE(target);
    unsigned char count=NUGGETCNT(ctx,target);
    if(!outputs||!count_)return type;
    if(count>(*count_)||count==0)return 0;
    unsigned char metadata[count*5];
    unsigned int from=indexAextendB( target.AtBlk->From,1);
    unsigned int to=indexAextendB( from,count*5-1);
    if(to>from)memcpy(metadata,ctx->Mem+from,count*5);
    else return 0;
    for (unsigned int i = 0; i < count; i++)
    {
        CcoreMemNugget* o=outputs+i;
        char nameSz=metadata[0+i*5]&0xff;
        o->size=((unsigned int)metadata[1+i*5]<<24)
               |((unsigned int)metadata[2+i*5]<<16)
               |((unsigned int)metadata[3+i*5]<<8)
               |((unsigned int)metadata[4+i*5]);
        from=indexAextendB( to,1);
        to=indexAextendB( from,nameSz-1);
        if(to>from)o->memberName=ctx->Mem+from;
        else return 0;
        from=indexAextendB( to,1);
        to=indexAextendB(from,o->size-1);
        if(to>from)o->memberPtr=ctx->Mem+from;//memcpy(o->memberPtr,ctx->Mem+from,o->size);
        else return 0;
    }
    return type;
}
 