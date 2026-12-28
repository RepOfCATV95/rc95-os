#include "../fs/include/rc95ldr_wimboot.h"
#include <stdio.h>
#include <string.h>

#define CHECK(x) do { if(!(x)){fprintf(stderr,"WIMBoot test failed at %d: %s\n",__LINE__,#x);return 1;} } while(0)

static void P16(uint8_t *P,uint16_t V){P[0]=(uint8_t)V;P[1]=(uint8_t)(V>>8);}
static void P32(uint8_t *P,uint32_t V){P16(P,(uint16_t)V);P16(P+2,(uint16_t)(V>>16));}
static void P64(uint8_t *P,uint64_t V){P32(P,(uint32_t)V);P32(P+4,(uint32_t)(V>>32));}

/* Builds the 52-byte $REPARSE_POINT value of a version-1 WIM pointer file. */
static void Build(uint8_t *B)
{
    unsigned I;
    memset(B,0,52);
    P32(B,RC95LDR_WOF_REPARSE_TAG);P16(B+4,44);
    P32(B+8,1);P32(B+12,RC95LDR_WOF_PROVIDER_WIM);
    P32(B+16,1);P32(B+20,0);P64(B+24,0x0102030405060708ull);
    for(I=0;I<20;I++)B[32+I]=(uint8_t)(0x10u+I);
}

int main(void)
{
    uint8_t B[64];
    RC95LDR_WIMBOOT_POINTER P;
    memset(&P,0xcc,sizeof(P));

    Build(B);
    CHECK(Rc95LdrWimbootParseReparse(B,52,&P)==Rc95LdrSuccess);
    CHECK(P.DataSourceId==0x0102030405060708ull);
    CHECK(P.Hash[0]==0x10&&P.Hash[19]==0x23);

    /* Argument checks and short buffers. */
    CHECK(Rc95LdrWimbootParseReparse(NULL,52,&P)==Rc95LdrInvalidParameter);
    CHECK(Rc95LdrWimbootParseReparse(B,52,NULL)==Rc95LdrInvalidParameter);
    CHECK(Rc95LdrWimbootParseReparse(B,3,&P)==Rc95LdrCorruptData);
    CHECK(Rc95LdrWimbootParseReparse(B,7,&P)==Rc95LdrCorruptData);
    CHECK(Rc95LdrWimbootParseReparse(B,51,&P)==Rc95LdrCorruptData);
    CHECK(Rc95LdrWimbootParseReparse(B,53,&P)==Rc95LdrCorruptData);

    {
        size_t n;
        for(n=0;n<52u;++n){
            Build(B);
            CHECK(Rc95LdrWimbootParseReparse(B,n,&P)!=Rc95LdrSuccess);
        }
    }

    /* Other reparse tags are ordinary files to the caller. */
    Build(B);P32(B,0xa000000cu);
    CHECK(Rc95LdrWimbootParseReparse(B,52,&P)==Rc95LdrNotFound);
    Build(B);P32(B,0x80000008u); /* legacy IO_REPARSE_TAG_WIM is not handled */
    CHECK(Rc95LdrWimbootParseReparse(B,52,&P)==Rc95LdrNotFound);

    /* Declared data length must match the attribute exactly. */
    Build(B);P16(B+4,43);
    CHECK(Rc95LdrWimbootParseReparse(B,52,&P)==Rc95LdrCorruptData);
    Build(B);P16(B+4,4);
    CHECK(Rc95LdrWimbootParseReparse(B,12,&P)==Rc95LdrCorruptData);

    /* Compact OS (WOF file provider) and unknown versions are unsupported. */
    Build(B);P32(B+12,RC95LDR_WOF_PROVIDER_FILE);
    CHECK(Rc95LdrWimbootParseReparse(B,52,&P)==Rc95LdrUnsupported);
    Build(B);P32(B+12,99);
    CHECK(Rc95LdrWimbootParseReparse(B,52,&P)==Rc95LdrUnsupported);
    Build(B);P32(B+8,2);
    CHECK(Rc95LdrWimbootParseReparse(B,52,&P)==Rc95LdrUnsupported);
    Build(B);P32(B+16,2);
    CHECK(Rc95LdrWimbootParseReparse(B,52,&P)==Rc95LdrUnsupported);
    Build(B);P32(B+20,1);
    CHECK(Rc95LdrWimbootParseReparse(B,52,&P)==Rc95LdrUnsupported);

    /* WIM provider with a truncated external-info block is corrupt. */
    Build(B);P16(B+4,20);
    CHECK(Rc95LdrWimbootParseReparse(B,28,&P)==Rc95LdrCorruptData);

    /* Failed parses leave a cleared output. */
    Build(B);P32(B,0xa000000cu);memset(&P,0xcc,sizeof(P));
    CHECK(Rc95LdrWimbootParseReparse(B,52,&P)==Rc95LdrNotFound);
    CHECK(P.DataSourceId==0&&P.Hash[0]==0);

    puts("RC95LDR WIMBoot reparse-parser tests passed");
    return 0;
}
