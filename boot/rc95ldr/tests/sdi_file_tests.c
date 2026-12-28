/*
 * PROJECT:    RC95-OS loader tests
 * LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:    Parses a generated boot.sdi with the production parser
 * COPYRIGHT:  Copyright 1997-2028 Republic of CATV 95 <catv95republic@proton.me>
 */

/* Parses a boot.sdi produced by tools/mksdi.py with the production parser. */
#include "rc95ldr_ramdisk_wim.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define CHECK(x) do{if(!(x)){fprintf(stderr,"sdi file test failed at %d: %s\n",__LINE__,#x);return 1;}}while(0)
int main(int argc,char **argv)
{
    FILE *F;long L;uint8_t *B;RC95LDR_SDI_IMAGE_INFO I;RC95LDR_RAMDISK Rd;RC95LDR_RAMDISK_OPTIONS O;
    if(argc!=2){fprintf(stderr,"usage: %s boot.sdi\n",argv[0]);return 2;}
    F=fopen(argv[1],"rb");CHECK(F);fseek(F,0,SEEK_END);L=ftell(F);fseek(F,0,SEEK_SET);
    B=(uint8_t*)malloc((size_t)L);CHECK(B&&fread(B,1,(size_t)L,F)==(size_t)L);fclose(F);
    CHECK(Rc95LdrSdiHasSignature(B,(size_t)L));
    CHECK(Rc95LdrSdiParse(B,(size_t)L,0,&I)==Rc95LdrSuccess);
    CHECK(I.RamdiskKind==Rc95LdrSdiRamdiskPartition&&I.SectionCount==1&&I.RamdiskOffset==4096);
    CHECK(I.RamdiskSize==(uint64_t)L-4096u);
    /* Reject truncated payloads and never expose partial parsed metadata. */
    {
        size_t N,J;
        const uint8_t *Bytes=(const uint8_t*)&I;
        for(N=0;N<4096u;++N){
            memset(&I,0xa5,sizeof(I));
            CHECK(Rc95LdrSdiParse(B,N,0,&I)!=Rc95LdrSuccess);
            for(J=0;J<sizeof(I);++J)CHECK(Bytes[J]==0);
        }
        memset(&I,0xa5,sizeof(I));
        CHECK(Rc95LdrSdiParse(B,(size_t)L-1u,0,&I)!=Rc95LdrSuccess);
        for(J=0;J<sizeof(I);++J)CHECK(Bytes[J]==0);
        CHECK(Rc95LdrSdiParse(B,(size_t)L,0,&I)==Rc95LdrSuccess);
    }
    memset(&O,0,sizeof(O));O.Writable=1;
    CHECK(Rc95LdrRamDiskOpen(B,(size_t)L,&O,&Rd)==Rc95LdrSuccess);
    CHECK(Rd.Kind==Rc95LdrRamDiskSdi&&Rd.Device.BlockCount==I.RamdiskSize/512u);
    Rc95LdrRamDiskClose(&Rd);free(B);puts("sdi file tests passed");return 0;
}
