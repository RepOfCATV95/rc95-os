#!/usr/bin/env python3
# PROJECT:    RC95-OS Kernel tests
# LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:    Exercise CC purge range and SE SQOS capture policy on the host.
# COPYRIGHT:  Copyright 1997-2028 Republic of CATV 95 <catv95republic@proton.me>
import os
from pathlib import Path
import subprocess
import tempfile

root = Path(__file__).resolve().parents[3]
cc = (root / "ntoskrnl/cc/fs.c").read_text()
range_code = cc[cc.index("static BOOLEAN\nCcpGetPurgeRange("):cc.index("/*\n * @unimplemented\n */\nBOOLEAN\nNTAPI\nCcPurgeCacheSection")]
se = (root / "ntoskrnl/se/sqos.c").read_text()
capture = se[se.index("NTSTATUS\nNTAPI\nSepCaptureSecurityQualityOfService("):
             se.index("/**\n * @brief\n * Releases", se.index("NTSTATUS\nNTAPI\nSepCaptureSecurityQualityOfService("))]
fixture = r'''
#include <assert.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
typedef int BOOLEAN,*PBOOLEAN,POOL_TYPE,KPROCESSOR_MODE;
typedef int32_t NTSTATUS;
typedef int64_t LONGLONG;
typedef uint32_t ULONG;
typedef struct { LONGLONG QuadPart; } LARGE_INTEGER,*PLARGE_INTEGER;
typedef enum { SecurityAnonymous, SecurityIdentification, SecurityImpersonation, SecurityDelegation } SECURITY_IMPERSONATION_LEVEL;
typedef struct { ULONG Length; SECURITY_IMPERSONATION_LEVEL ImpersonationLevel; unsigned char ContextTrackingMode, EffectiveOnly; } SECURITY_QUALITY_OF_SERVICE,*PSECURITY_QUALITY_OF_SERVICE;
typedef struct { ULONG Length; void *SecurityQualityOfService; } OBJECT_ATTRIBUTES,*POBJECT_ATTRIBUTES;
#define _In_opt_
#define _In_
#define _Out_
#define NTAPI
#define TRUE 1
#define FALSE 0
#define KernelMode 0
#define UserMode 1
#define SECURITY_STATIC_TRACKING 0
#define SECURITY_DYNAMIC_TRACKING 1
#define STATUS_SUCCESS 0
#define STATUS_INVALID_PARAMETER (-1)
#define STATUS_INSUFFICIENT_RESOURCES (-2)
#define NT_SUCCESS(s) ((s)>=0)
#define MAXLONGLONG INT64_MAX
#define PAGED_CODE()
#define ASSERT assert
#define TAG_QOS 0
#define _SEH2_TRY if(1)
#define _SEH2_EXCEPT(x) else
#define _SEH2_GetExceptionCode() (-3)
#define _SEH2_END
static int probe_count, fail_alloc;
static OBJECT_ATTRIBUTES *change_attributes;
static SECURITY_QUALITY_OF_SERVICE *replacement;
static void ProbeForRead(void *address, size_t bytes, size_t alignment)
{
    (void)address;(void)bytes;(void)alignment;
    if (++probe_count==2 && change_attributes)
        change_attributes->SecurityQualityOfService=replacement;
}
#define RtlCopyMemory(a,b,c) memcpy(a,b,c)
static void *ExAllocatePoolWithTag(int pool,size_t n,int tag)
{(void)pool;(void)tag;return fail_alloc?NULL:malloc(n);}
'''
tests = r'''
int main(void)
{
    LARGE_INTEGER offset={0};
    LONGLONG start,end;
    assert(CcpGetPurgeRange(NULL,0,&start,&end)&&start==0&&end==INT64_MAX);
    assert(CcpGetPurgeRange(&offset,262144,&start,&end)&&start==0&&end==262144);
    offset.QuadPart=INT64_MAX-10;
    assert(CcpGetPurgeRange(&offset,10,&start,&end)&&end==INT64_MAX);
    assert(!CcpGetPurgeRange(&offset,11,&start,&end));
    offset.QuadPart=-1;assert(!CcpGetPurgeRange(&offset,0,&start,&end));

    SECURITY_QUALITY_OF_SERVICE qos={sizeof(qos),SecurityImpersonation,0,1};
    SECURITY_QUALITY_OF_SERVICE bad={0,SecurityDelegation,1,0};
    OBJECT_ATTRIBUTES attrs={sizeof(attrs),&qos};
    PSECURITY_QUALITY_OF_SERVICE captured=(void*)1;
    BOOLEAN present=TRUE;
    assert(SepCaptureSecurityQualityOfService(NULL,UserMode,0,TRUE,&captured,&present)==STATUS_SUCCESS&&!captured&&!present);
    change_attributes=&attrs;replacement=&bad;probe_count=0;
    assert(SepCaptureSecurityQualityOfService(&attrs,UserMode,0,TRUE,&captured,&present)==STATUS_SUCCESS);
    assert(present&&captured!=&qos&&captured->ImpersonationLevel==SecurityImpersonation);
    free(captured);change_attributes=NULL;
    assert(SepCaptureSecurityQualityOfService(&attrs,UserMode,0,TRUE,&captured,&present)==STATUS_INVALID_PARAMETER&&!captured&&!present);
    attrs.SecurityQualityOfService=&qos;qos.ImpersonationLevel=(SECURITY_IMPERSONATION_LEVEL)99;
    assert(SepCaptureSecurityQualityOfService(&attrs,KernelMode,0,TRUE,&captured,&present)==STATUS_INVALID_PARAMETER&&!captured&&!present);
    qos.ImpersonationLevel=SecurityIdentification; fail_alloc=1;
    assert(SepCaptureSecurityQualityOfService(&attrs,UserMode,0,TRUE,&captured,&present)==STATUS_INSUFFICIENT_RESOURCES&&!captured&&!present);
    assert(SepCaptureSecurityQualityOfService(&attrs,KernelMode,0,FALSE,&captured,&present)==STATUS_SUCCESS&&present&&captured==&qos);
    puts("CC and SE: range overflow, exact endpoints, SQOS pointer replacement, invalid levels and allocation failures passed.");
}
'''
with tempfile.TemporaryDirectory() as directory:
    src = Path(directory) / "test.c"
    exe = Path(directory) / "test"
    src.write_text(fixture + range_code + capture + tests)
    subprocess.run([os.environ.get("CC", "cc"), "-std=c99", "-Wall", "-Wextra", "-Werror",
                    str(src), "-o", str(exe)], check=True)
    subprocess.run([str(exe)], check=True)
