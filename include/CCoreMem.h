#ifndef CCOREMEM_H
#define CCOREMEM_H
#define CcoreMemChunkCap 40
#define CcoreMemPAGE 1024*10
#define CcoreMemAutoDeletion 21
#define CcoreMemReservedPage 2
#define CcoreMemOK 0
#define CcoreMemERROR 1
#define CcoreMemNOMEM 2
#ifdef __cplusplus
extern "C" {
#endif 

//a nugget object can be used to describe one member from 'user data structure' which supports value(int, char,etc.)/pointer(only one layer ,for instance : char* int* etc.)
//Commonly used as a array to record the totall user structure ,each records one member 
//@param _memberPtr_ -> point to the member value(use 'ptr=&value') or to the address where member pointer is pointing to (use 'ptr=value')
//@param _size_ -> to the exact size of the member/data where member pointer is pointing to(if is string , dont forget to add the last '\0' while using strlen())
//@param _memberName_ -> any char* string to present the name of this member
typedef struct 
{
    char* memberName;
    void* memberPtr;
    unsigned int size;
}CcoreMemNugget;

typedef struct 
{
    char type;
    unsigned int From;
    unsigned int To;
}CcoreMemBlock;

typedef struct 
{
    char ChunkIndex;
    unsigned int InUse;
    // unsigned int BlockOccupied;//deprecated: chunk expansion now uses physical slot index, no longer maintained
    void* next;
    CcoreMemBlock BlkArray[CcoreMemChunkCap];//system prompt excluded 
}CcoreMemChunk;
typedef struct 
{
    CcoreMemBlock* AtBlk;
    CcoreMemChunk* AtChunk;
    char InChunkAbsIndex;
    unsigned int index;
}CcoreMemIterator;

//Warning : Use with Mutex/Semaphore in Multi-thread Scenario 

typedef struct CCoreMem
{
    CcoreMemChunk* FirstChunk;
    char* Mem;
    unsigned char cache[sizeof(CcoreMemIterator)+1];
    unsigned int MemSize;//Total pool size
    unsigned int UseCount; //actual stored block count
    unsigned int RemvCount;//removed block count before GC
    unsigned int MemRestFrom;//from A to B are spare spaces
    unsigned int MemRestTo;
    unsigned int MemUsedSize; //Actual Allocated memory size for blocks
}CCoreMem;


// char CcoreMem_Init(CCoreMem* ctx,char mem_page,char Buf_page);

//allocate base memory pool to store data and set members to initial values
//Size of a Single page can be defined using CcoreMemPAGE
//@param _mem_page_ -> How many pages of Memory buffer will be allocated
//@param _Buf_page_ -> Buffer 
char CcoreMem_Init(CCoreMem* ctx,unsigned char mem_page);
//To Add a block with metadata by nuggets pieces,metadata presents nugget count and each nugget definition 
//@param _intput_ -> nugget array which describes the Completed user data structure(no more than secondary pointer is allowed)
//@param _count_ -> how many members the target user structure has / array length
//@param _type_ ->  the type of this block
char CcoreMem_AddBlock(CCoreMem* ctx,CcoreMemNugget** inputs,unsigned char count,char type);

//tag one block as empty it from indexing , so it appear to be invisible/deleted , and ready to be freed in recycling operation (GC) which can be triggered automatically once ctx->RemvCount reaches CcoreMemAutoDeletion
//@param _index_ -> refers to index of blocks with type != 0 , Increases Regarding the moment the block is added, the sooner it is addded the higher the index is  
char CcoreMem_RemoveBlock(CCoreMem* ctx,unsigned int index);

//to get a nugget array from iterator , user can determind the structure of nugget array based on what's returned firstly in GetPosition()
//@param _index_ -> target iterator index the same as which is defined in CcoreMem_RemoveBlock()
//@param _count_ -> how many nugget slots are Available in this array, must be more or equal to the block's nuggets count , leave NULL to get only the type of block
//@param _outputs_ -> nugget array, data will be present in each pointer in this array , leave NULL to get only the type of block
//@param return -> 0 for error , >=1 for user defined block type
char CcoreMem_GetBlock(CCoreMem* ctx,unsigned int index,unsigned char* count,CcoreMemNugget* outputs);

//Manually perform memory structure compacting and free memory partially 
char CcoreMem_Compact(CCoreMem* ctx);

//delete all heap memory allocated on context
//@param flag: 1 to force deinitialize , 0 to only reset usage but keep allocated memory
char CcoreMem_DeInit(CCoreMem* ctx,char flag);

#ifdef __cplusplus
}

#endif

#endif