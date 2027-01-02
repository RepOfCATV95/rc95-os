#!/usr/bin/env python3
# PROJECT:    RC95-OS Setup tests
# LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:    Verify Setup's resource and format buffer fallback on a host.
# COPYRIGHT:  Copyright 1997-2028 Republic of CATV 95 <catv95republic@proton.me>
from pathlib import Path
import os
import re
import subprocess
import tempfile

source = Path(__file__).with_name("rc95sup.c").read_text()
# A partial neutral string-table block masks the translated slots on Windows.
# All languages actually included by the resource script carry recovery IDs.
resource = Path(__file__).with_name("rc95sup.rc").read_text()
assert not re.search(r"LANGUAGE LANG_NEUTRAL, SUBLANG_NEUTRAL\s+STRINGTABLE", resource)
for locale in re.findall(r'#include "(lang/[^"]+\.rc)"', resource):
    translated = (Path(__file__).parent / locale).read_text(encoding="utf-8-sig")
    for ident in ("IDS_CHECK_RECOVERY", "IDS_ERROR_RECOVERY_STARTUP",
                  "IDS_ERROR_RECOVERY_PARTITIONS", "IDS_ERROR_RECOVERY_CLEANUP",
                  "IDS_WARN_IRREVERSIBLE_PARTITIONS", "IDS_ERROR_CLEAN_INSTALL_REQUIRED"):
        assert ident in translated, (locale, ident)
code = source[source.index("static PCWSTR\nSetupFallbackString("):source.index("INT\nDisplayMessageV(")]
fixture = "#include \""+str(Path(__file__).with_name("resource.h").resolve())+"\"\n"+r'''
#include <assert.h>
#include <stdint.h>
#include <stdarg.h>
#include <wchar.h>
#include <string.h>
#include <stdlib.h>
#include <stdio.h>
typedef wchar_t WCHAR,*PWSTR;typedef const WCHAR *PCWSTR;
typedef unsigned UINT;typedef int INT,HRESULT;typedef void *HINSTANCE;
#define _In_opt_
#define _Outptr_
#define _In_
#define ARRAYSIZE(x) (sizeof(x)/sizeof((x)[0]))
#define RtlCopyMemory memcpy
#define SUCCEEDED(x) ((x)>=0)
#define STRSAFE_E_INSUFFICIENT_BUFFER (-1)
static unsigned live;
static WCHAR message[550];
static void *GetProcessHeap(void) {return NULL;}
static void *HeapAlloc(void *h,int flags,size_t n) {(void)h;(void)flags;void *p=malloc(n);if(p)++live;return p;}
static void HeapFree(void *h,int flags,void *p) {(void)h;(void)flags;assert(live);--live;free(p);}
static INT LoadStringW(HINSTANCE h,UINT id,PWSTR b,INT cap) {
    (void)h;assert(cap>0);
    if(id==0 || id==IDS_ERROR_BOOTLDR_FAILED || id==IDS_INSTALL_BOOTLOADER)return 0;
    size_t n=wcslen(message);if(n>=(size_t)cap)n=cap-1;
    wmemcpy(b,message,n);b[n]=0;return (INT)n;
}
static HRESULT StringCchVPrintfW(PWSTR b,size_t cap,PCWSTR fmt,va_list ap) {
    int n=vswprintf(b,cap,fmt,ap);
    return n<0 || (size_t)n>=cap ? STRSAFE_E_INSUFFICIENT_BUFFER : 0;
}
'''
test = r'''
static size_t fmt(PWSTR *p,size_t cap,PCWSTR f,...) {
    va_list ap;va_start(ap,f);size_t n=FormatAllocStringWV(p,cap,f,ap);va_end(ap);return n;
}
int main(void) {
    WCHAR stack[16]; PWSTR p=stack;
    assert(!LoadAllocStringW(NULL,0,&p,16) && p==stack && stack[0]==0);
    wcscpy(message,L"Setup error");assert(LoadAllocStringW(NULL,1,&p,16)==11 && p==stack);
    for(int i=0;i<549;i++)message[i]=L'x';
    message[549]=0;
    assert(LoadAllocStringW(NULL,2,&p,16)==549 && p!=stack && live==1);
    HeapFree(NULL,0,p);
    p=NULL;assert(LoadAllocStringW(NULL,2,&p,0)==549 && live==1);HeapFree(NULL,0,p);
    p=stack;assert(fmt(&p,16,L"%ls %u",L"Error",22u)==8 && p==stack);
    p=stack;assert(fmt(&p,16,L"%ls %u",message,123u)==553 && p!=stack && live==1);
    assert(wcscmp(p+549,L" 123")==0);HeapFree(NULL,0,p);
    p=stack;assert(LoadAllocStringW(NULL,IDS_ERROR_BOOTLDR_FAILED,&p,16)>16 && p!=stack);
    WCHAR diagnostic[128]; PWSTR d=diagnostic;
    assert(fmt(&d,128,p,0xc0000022ul) && wcsstr(d,L"0xc0000022"));
    HeapFree(NULL,0,p);
    p=stack;assert(LoadAllocStringW(NULL,IDS_INSTALL_BOOTLOADER,&p,16)>16 && p!=stack);
    assert(wcscmp(p,L"Installing the bootloader...")==0);HeapFree(NULL,0,p);
    assert(!live);
    puts("Setup UI: missing resources, bounded string expansion and reusable varargs passed.");
}
'''
with tempfile.TemporaryDirectory() as tmp:
    src = Path(tmp) / "test.c"
    out = Path(tmp) / "test"
    src.write_text(fixture + code + test)
    subprocess.run([os.environ.get("CC", "cc"), "-std=c99", "-Wall", "-Wextra", "-Werror",
                    str(src), "-o", str(out)], check=True)
    subprocess.run([str(out)], check=True)
