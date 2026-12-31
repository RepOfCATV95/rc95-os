#include "../fs/include/rc95ldr_wim_provider.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
static void *TestAllocate(void *C,size_t N){(void)C;return malloc(N);}
static void TestFree(void *C,void *P){(void)C;free(P);}
#define CHECK(x) do { if(!(x)){fprintf(stderr,"WIM provider test failed at %d: %s\n",__LINE__,#x);return 1;} } while(0)
/* A catalogue-only WIM with two metadata resources. Directory trees are
 * deliberately not loaded here; the selector only consumes the validated
 * header and catalogue, including the XML one-based INDEX sequence. */
static void Put32(uint8_t *P,uint32_t V)
{
    P[0]=(uint8_t)V;P[1]=(uint8_t)(V>>8);
    P[2]=(uint8_t)(V>>16);P[3]=(uint8_t)(V>>24);
}
static void Resource(uint8_t *P,uint32_t Length,uint32_t Offset,uint8_t Flags)
{
    Put32(P,Length);P[7]=Flags;Put32(P+8,Offset);Put32(P+16,Length);
}
static size_t MakeBootCatalogue(uint8_t *Image,uint32_t BootIndex)
{
    static const char Xml[]="<WIM><IMAGE INDEX=\"1\"><NAME>RC95-OS</NAME></IMAGE>"
        "<IMAGE INDEX=\"2\"><NAME>RC95-OS Boot Environment</NAME></IMAGE></WIM>";
    unsigned I;
    memset(Image,0,512);
    memcpy(Image,WIM_HEADER_SIGNATURE,8);
    Put32(Image+8,WIM_HEADER_MIN_SIZE);Put32(Image+12,0x10d00);
    Image[40]=1;Image[42]=1;Put32(Image+44,2);
    Resource(Image+48,100,210,0);
    Resource(Image+72,sizeof(Xml)-1,310,0);
    Put32(Image+120,BootIndex);
    if(BootIndex>=1 && BootIndex<=2)
        Resource(Image+96,1,207+BootIndex,WIM_RESOURCE_FLAG_METADATA);
    for(I=0;I<2;I++){
        uint8_t *Entry=Image+210+I*50;
        Resource(Entry,1,208+I,WIM_RESOURCE_FLAG_METADATA);
        Entry[24]=1;Put32(Entry+26,1);
    }
    memcpy(Image+310,Xml,sizeof(Xml)-1);
    return 310+sizeof(Xml)-1;
}
int main(void)
{
    RC95LDR_WIM_CONTEXT C; RC95LDR_WIM_ALLOCATOR A; RC95LDR_VOLUME V;
    uint8_t BadImage[WIM_HEADER_MIN_SIZE]; WIM_HEADER_INFO H; size_t Count=99;
    memset(&C,0,sizeof(C)); memset(&V,0,sizeof(V)); memset(BadImage,0,sizeof(BadImage));
    A.Context=NULL; A.Allocate=TestAllocate; A.Free=TestFree;
    CHECK(Rc95LdrWimMountMemory(&C,BadImage,sizeof(BadImage),0,0,0,&A,&V,&H,NULL)==Rc95LdrCorruptData);
    CHECK(C.Reader==NULL && C.Root==NULL && C.Mounted==0);
    CHECK(Rc95LdrWimGetImageCount(&C,&Count)==WIM_READER_INVALID_ARGUMENT);
    CHECK(Rc95LdrWimFindImageByName(&C,"RC95-OS",&Count)==Rc95LdrInvalidParameter);
    CHECK(Rc95LdrWimFindBootImage(&C,&Count)==Rc95LdrInvalidParameter);
    Rc95LdrWimUnmount(&C);
    {
        uint8_t Image[512];
        size_t Size=MakeBootCatalogue(Image,2);
        CHECK(Rc95LdrWimOpenMemory(&C,Image,Size,512,512,&A,&H)==Rc95LdrSuccess);
        CHECK(Rc95LdrWimFindBootImage(&C,&Count)==Rc95LdrSuccess && Count==1);
        CHECK(Rc95LdrWimFindImageByName(&C,"RC95-OS",&Count)==Rc95LdrSuccess && Count==0);
        Rc95LdrWimUnmount(&C);
        Size=MakeBootCatalogue(Image,0);
        CHECK(Rc95LdrWimOpenMemory(&C,Image,Size,512,512,&A,&H)==Rc95LdrSuccess);
        CHECK(Rc95LdrWimFindBootImage(&C,&Count)==Rc95LdrSuccess && Count==0);
        Rc95LdrWimUnmount(&C);
        Size=MakeBootCatalogue(Image,3);
        CHECK(Rc95LdrWimOpenMemory(&C,Image,Size,512,512,&A,&H)==Rc95LdrCorruptData);
        CHECK(C.Reader==NULL);
        Rc95LdrWimUnmount(&C);
    }
    puts("RC95LDR WIM provider catalogue and negative-path tests passed");
    return 0;
}
