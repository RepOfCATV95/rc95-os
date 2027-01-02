#!/usr/bin/env python3
# PROJECT:    RC95-OS CRT and PSEH tests
# LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:    Exercise heap arithmetic and PSEH frame transfer on a host.
# COPYRIGHT:  Copyright 1997-2029 Republic of CATV 95 <catv95republic@proton.me>
from pathlib import Path
import errno
import os
import subprocess
import tempfile

root = Path(__file__).resolve().parents[4]
cc = os.environ.get("CC", "gcc")
cxx = os.environ.get("CXX", "g++")


def read(path):
    return (root / path).read_text()


def run(*args):
    subprocess.run(args, check=True)


with tempfile.TemporaryDirectory() as tmp:
    tmp = Path(tmp)
    # Compile the actual legacy functions with a deterministic mock heap.
    legacy = read("sdk/lib/crt/recalloc.c")
    legacy = legacy[legacy.index("void* __cdecl recalloc("):legacy.index("#ifdef _WIN64")]
    msvcrt = read("dll/win32/msvcrt/heap.c")
    msvcrt = msvcrt[msvcrt.index("void* CDECL _recalloc("):]
    msvcrt = msvcrt[:msvcrt.index("#endif")]
    c = r'''
#include <assert.h>
#include <errno.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#define __cdecl
#define CDECL
#define BYTE unsigned char
#define _HEAP_MAXREQ (SIZE_MAX - 31)
static unsigned calls, releases;
static size_t old_size;
static int fail_size, fail_resize;
static unsigned char storage[64];
static int *_errno(void) { return &errno; }
static size_t _msize(void *p) {assert(p==storage);return fail_size?SIZE_MAX:old_size;}
static void *mock_calloc(size_t n,size_t size) {++calls;assert(n*size<=sizeof(storage));memset(storage,0,n*size);return storage;}
static void *mock_realloc(void *p,size_t size) {++calls;assert(p==storage&&size<=sizeof(storage));return fail_resize?NULL:storage;}
static void mock_free(void *p) {assert(p==storage);++releases;}
#define calloc mock_calloc
#define realloc mock_realloc
#define free mock_free
''' + legacy + msvcrt + r'''
static void exercise(void *(*fn)(void*,size_t,size_t)) {
    unsigned prev=calls, freed=releases;
    errno=0;assert(!fn(storage,SIZE_MAX/2+1,2)&&errno==ENOMEM&&calls==prev&&releases==freed);
    errno=0;assert(!fn(NULL,SIZE_MAX/2+1,2)&&errno==ENOMEM&&calls==prev);
    old_size=8;memset(storage,0x5a,sizeof(storage));
    assert(fn(storage,4,4)==storage && ++prev==calls);
    for(unsigned i=0;i<8;++i)assert(storage[i]==0x5a);
    for(unsigned i=8;i<16;++i)assert(storage[i]==0);
    errno=EDOM;assert(!fn(storage,0,8)&&errno==EDOM&&calls==prev&&releases==freed+1);
    fail_size=1;assert(!fn(storage,2,4)&&calls==prev);fail_size=0;
    fail_resize=1;errno=0;assert(!fn(storage,2,4)&&errno==ENOMEM&&++prev==calls);fail_resize=0;
    assert(fn(NULL,4,4)==storage&&calls==prev+1);
}
int main(void){exercise(recalloc);exercise(_recalloc);puts("CRT/MSVCRT recalloc passed");}
'''
    (tmp / "heap.c").write_text(c)
    run(cc, "-std=c11", "-Wall", "-Wextra", "-Werror", str(tmp / "heap.c"), "-o", str(tmp / "heap"))
    run(str(tmp / "heap"))

    # UCRT C++ heap helpers are standalone here; mock the backing allocator
    # but use real memory for aligned headers, data movement, and zero fill.
    align = read("sdk/lib/ucrt/heap/align.cpp")
    align = align[align.index("#define IS_2_POW_N"):align.index("// These functions are patchable")]
    legacy_align = read("dll/win32/msvcrt/heap.c")
    legacy_align = legacy_align[legacy_align.index("void * CDECL _aligned_offset_malloc("):
                                legacy_align.index(" *\t\tmemmove_s", legacy_align.index("void * CDECL _aligned_realloc("))]
    legacy_align = legacy_align[:legacy_align.rindex("/*")]
    rec = read("sdk/lib/ucrt/heap/recalloc.cpp")
    rec = rec[rec.index('extern "C" __declspec(noinline) void*'):rec.index("// Reallocates a block")]
    cpp = r'''
#include <cassert>
#include <cerrno>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <cstdio>
#include <unordered_map>
#define __cdecl
#define __forceinline inline
#define __declspec(x)
#define _Check_return_
#define _Ret_maybenull_
#define _Post_writable_byte_size_(x)
#define _In_
#define _Pre_notnull_
#define _Pre_maybenull_
#define _Post_invalid_
#define _Success_(x)
#define _HEAP_MAXREQ (SIZE_MAX - 31)
#define _VALIDATE_RETURN(c,e,r) do {if(!(c)){errno=(e);return (r);}}while(0)
#define _VALIDATE_RETURN_NOEXC _VALIDATE_RETURN
typedef int errno_t;
static std::unordered_map<void*,size_t> blocks;
static unsigned calls;
static void *mock_malloc(size_t n) {
    ++calls;
    if(n>4096){errno=ENOMEM;return nullptr;}
    void *p=std::malloc(n?n:1);assert(p);blocks[p]=n;memset(p,0xa5,n);return p;
}
static void mock_free(void *p){if(p){assert(blocks.erase(p)==1);std::free(p);}}
static size_t _msize_base(void *p){auto it=blocks.find(p);if(it==blocks.end()){errno=EINVAL;return SIZE_MAX;}return it->second;}
static void *_expand(void *,size_t){errno=ENOMEM;return nullptr;}
static void *_realloc_base(void *p,size_t n){
    if(p&&!n){mock_free(p);return nullptr;}
    void *q=mock_malloc(n);if(q&&p){size_t old=_msize_base(p);memcpy(q,p,old<n?old:n);mock_free(p);}return q;
}
#define malloc mock_malloc
#define free mock_free
''' + align + rec + r'''
#define CDECL
#define TRACE(...) ((void)0)
#define DWORD_PTR uintptr_t
#define SAVED_PTR(x) ((void **)((uintptr_t)((char *)x - sizeof(void *)) & ~(sizeof(void *) - 1)))
#define ALIGN_PTR(ptr, alignment, offset) ((void *)((((uintptr_t)((char *)ptr + alignment + sizeof(void *) + offset)) & ~(alignment - 1)) - offset))
#define _msize _msize_base
#define realloc _realloc_base
static int *_errno(){return &errno;}
static void _aligned_free(void *p){if(p)mock_free(*SAVED_PTR(p));}
''' + legacy_align + r'''
int main(){
    unsigned prev=calls;
    errno=0;assert(!_aligned_malloc_base(SIZE_MAX,64)&&errno==ENOMEM&&calls==prev);
    unsigned char *p=(unsigned char*)_aligned_offset_malloc_base(23,64,3);
    assert(p&&((uintptr_t)p+3)%64==0);
    assert(_aligned_msize_base(p,64,3)==23);
    memset(p,0x5a,23);prev=calls;
    assert(!_aligned_offset_recalloc_base(p,SIZE_MAX/2+1,2,64,3)&&errno==ENOMEM&&calls==prev);
    assert(!_aligned_offset_recalloc_base(p,1,32,0,0)&&errno==EINVAL&&calls==prev);
    assert(!_aligned_offset_realloc_base(p,SIZE_MAX,64,3)&&errno==ENOMEM&&calls==prev);
    assert(_aligned_msize_base(p,1024,3)==SIZE_MAX&&errno==EINVAL);
    p=(unsigned char*)_aligned_offset_recalloc_base(p,1,60,64,3);
    assert(p&&((uintptr_t)p+3)%64==0);
    for(int i=0;i<23;++i)assert(p[i]==0x5a);
    for(int i=23;i<60;++i)assert(!p[i]);
    assert(!_aligned_offset_recalloc_base(p,0,8,64,3)&&blocks.empty());
    p=(unsigned char*)_aligned_recalloc_base(nullptr,1,8,32);
    assert(p && reinterpret_cast<uintptr_t>(p)%32==0);
    p=(unsigned char*)_aligned_realloc_base(p,16,32);
    assert(p && reinterpret_cast<uintptr_t>(p)%32==0);
    _aligned_free_base(p);
    p=(unsigned char*)_recalloc_base(nullptr,1,8);
    assert(p);for(int i=0;i<8;++i)assert(!p[i]);
    memset(p,0x5a,8);prev=calls;
    assert(!_recalloc_base(p,SIZE_MAX,2)&&errno==ENOMEM&&calls==prev);
    p=(unsigned char*)_recalloc_base(p,1,16);
    for(int i=0;i<8;++i)assert(p[i]==0x5a);
    for(int i=8;i<16;++i)assert(!p[i]);
    assert(!_recalloc_base(p,0,1)&&blocks.empty());
    prev=calls;
    assert(!_aligned_malloc(SIZE_MAX,32)&&errno==ENOMEM&&calls==prev);
    assert(!_aligned_malloc(8,0)&&errno==EINVAL&&calls==prev);
    p=(unsigned char*)_aligned_malloc(8,32);
    assert(p && reinterpret_cast<uintptr_t>(p)%32==0);
    memset(p,0x5a,8);prev=calls;
    assert(!_aligned_realloc(p,SIZE_MAX,32)&&errno==ENOMEM&&calls==prev);
    p=(unsigned char*)_aligned_realloc(p,16,32);
    assert(p);for(int i=0;i<8;++i)assert(p[i]==0x5a);
    assert(!_aligned_realloc(p,0,32)&&blocks.empty());
    puts("UCRT and MSVCRT aligned allocation / recalloc passed");
}
'''
    (tmp / "ucrt.cpp").write_text(cpp)
    run(cxx, "-std=c++17", "-Wall", "-Wextra", "-Werror", str(tmp / "ucrt.cpp"), "-o", str(tmp / "ucrt"))
    run(str(tmp / "ucrt"))

    # Model FS:0 using a pointer and run the actual idempotent unlink helper.
    pseh = read("sdk/lib/pseh/i386/pseh3.c")
    unregister = pseh[pseh.index("void\n__attribute__((regparm(1)))\n_SEH3$_Unregister("):
                      pseh.index("static inline\nLONG\n_SEH3$_InvokeNestedFunctionFilter(")]
    code = r'''
#include <assert.h>
#include <stdint.h>
#include <stddef.h>
#include <stdio.h>
typedef uintptr_t ULONG, ULONG_PTR;
typedef struct frame {
    struct frame *Next;
    void *Handler;
    struct frame *EndOfChain;
    unsigned long TryLevel;
} SEH3$_REGISTRATION_FRAME;
#define ASSERT assert
#define _SEH3$_DETACHED ((unsigned long)-1)
static SEH3$_REGISTRATION_FRAME *head;
static ULONG __readfsdword(unsigned offset){assert(offset==0);return (ULONG)head;}
static void __writefsdword(unsigned offset,ULONG value){assert(offset==0);head=(SEH3$_REGISTRATION_FRAME*)value;}
''' + unregister + r'''
int main(void) {
    SEH3$_REGISTRATION_FRAME end={0}, root={0}, inner={0}, foreign={0};
    root.Next=&end;root.Handler=(void*)1;root.EndOfChain=&inner;root.TryLevel=0;
    inner.Next=&root;inner.TryLevel=1;
    foreign.Next=&root;foreign.Handler=(void*)1;head=&foreign;
    _SEH3$_Unregister(&inner);
    assert(root.EndOfChain==&root&&inner.TryLevel==_SEH3$_DETACHED&&inner.Next==&root);
    _SEH3$_Unregister(&inner);assert(head==&foreign&&root.EndOfChain==&root);
    _SEH3$_Unregister(&root);assert(foreign.Next==&end&&root.TryLevel==_SEH3$_DETACHED);
    _SEH3$_Unregister(&root);assert(head==&foreign&&foreign.Next==&end);
    root.TryLevel=0;head=&root;
    _SEH3$_Unregister(&root);assert(head==&end);
    _SEH3$_Unregister(&root);assert(head==&end);
    puts("PSEH3 nested and repeated frame detachment passed");
}
'''
    (tmp / "detach.c").write_text(code)
    run(cc, "-std=c11", "-Wall", "-Wextra", "-Werror", str(tmp / "detach.c"), "-o", str(tmp / "detach"))
    run(str(tmp / "detach"))

    # Compile the real IA-32 transfer/filter assembly without Windows FS/TEB
    # accesses. ELF's assembler cannot parse the Win32 stdcall @4 suffix, so
    # extract just the transfer functions and test with a synthetic frame.
    asm_path = root / "sdk/lib/pseh/i386"
    asm = read("sdk/lib/pseh/i386/pseh3_i386.S")
    asm = asm[asm.index(".global __SEH3$_JumpToTargetClang"):asm.index("/*\n * void\n * __fastcall")]
    test_asm = r'''
.intel_syntax noprefix
.text
.globl _start
_start:
    mov eax, offset frame
    mov dword ptr [eax + SEH3_REGISTRATION_FRAME_ReturnAddress], offset filter
    mov dword ptr [eax + SEH3_REGISTRATION_FRAME_AllocaFrame], 0x1010
    mov dword ptr [eax + SEH3_REGISTRATION_FRAME_Esp], 0x1000
    mov dword ptr [eax + SEH3_REGISTRATION_FRAME_Ebp], 0x1234
    mov dword ptr [eax + SEH3_REGISTRATION_FRAME_Ebx], 0x2345
    mov dword ptr [eax + SEH3_REGISTRATION_FRAME_Esi], 0x3456
    mov dword ptr [eax + SEH3_REGISTRATION_FRAME_Edi], 0x4567
    mov ebx, 0x55
    mov esi, 0x66
    mov edi, 0x77
    call __SEH3$_InvokeEmbeddedFilterFromRegistration
    cmp eax, 17
    jne fail
    cmp ebx, 0x55
    jne fail
    cmp esi, 0x66
    jne fail
    cmp edi, 0x77
    jne fail
    cmp dword ptr [frame + SEH3_REGISTRATION_FRAME_AllocaFrame], 0x1010
    jne fail
    cmp dword ptr [frame + SEH3_REGISTRATION_FRAME_Ebx], 0x2345
    jne fail
    cmp dword ptr [frame + SEH3_REGISTRATION_FRAME_Esi], 0x3456
    jne fail
    mov eax, offset frame
    call __SEH3$_InvokeEmbeddedFilterFromRegistration
    cmp eax, 17
    jne fail
    cmp dword ptr [frame + SEH3_REGISTRATION_FRAME_AllocaFrame], 0x1010
    jne fail
    mov eax, offset frame
    mov dword ptr [eax + SEH3_REGISTRATION_FRAME_ScopeTable], offset scope
    call __SEH3$_InvokeEmbeddedFilter
    cmp eax, 17
    jne fail
    cmp dword ptr [frame + SEH3_REGISTRATION_FRAME_AllocaFrame], 0x1010
    jne fail
    mov eax, offset frame
    mov dword ptr [eax + SEH3_REGISTRATION_FRAME_ReturnAddress], offset caught
    lea edx, [esp - 4]
    mov dword ptr [eax + SEH3_REGISTRATION_FRAME_Esp], edx
    mov [saved_sp], esp
    jmp __SEH3$_JumpToTargetClang
filter:
    mov ebx, 99
    mov esi, 98
    mov edi, 97
    mov esp, [frame + SEH3_REGISTRATION_FRAME_AllocaFrame]
    mov eax, 17
    ret
caught:
    cmp eax, 2
    jne fail
    cmp ebx, 0x2345
    jne fail
    cmp esi, 0x3456
    jne fail
    cmp edi, 0x4567
    jne fail
    cmp ebp, 0x1234
    jne fail
    cmp esp, [saved_sp]
    jne fail
    xor ebx, ebx
    jmp exit
fail:
    mov ebx, 1
exit:
    mov eax, 1
    int 0x80
.data
.align 4
scope: .long 0, filter, caught
frame: .space 56
saved_sp: .long 0
.section .note.GNU-stack,"",@progbits
'''
    (tmp / "transfer.S").write_text('#include "pseh3_asmdef.h"\n.intel_syntax noprefix\n.text\n' + asm + test_asm)
    run(cc, "-E", "-P", "-x", "assembler-with-cpp", "-I", str(asm_path),
        str(tmp / "transfer.S"), "-o", str(tmp / "transfer.s"))
    run("as", "--32", "-o", str(tmp / "transfer.o"), str(tmp / "transfer.s"))
    run("ld", "-m", "elf_i386", "-o", str(tmp / "transfer"), str(tmp / "transfer.o"))
    try:
        run(str(tmp / "transfer"))
    except OSError as exc:
        if exc.errno != errno.ENOEXEC:
            raise
        print("IA-32 PSEH transfer assembled and linked; execution skipped (host lacks IA-32 support)")
    else:
        print("IA-32 PSEH repeated filter and saved-register transfer passed")

    # GCC's AMD64 header requires a PE assembler and a compiler plugin.
    # Compile to assembly on the host (not link/run) for both SIMD modes.
    if "clang" not in Path(cc).name:
        code = r'''
#define __MINGW_ATTRIB_UNUSED __attribute__((unused))
#include "pseh2_64.h"
extern void raise_it(void);
long probe(void) {
    volatile long result=0;
    _SEH2_TRY {raise_it();} _SEH2_EXCEPT(_SEH2_GetExceptionCode()?1:0) {result=_SEH2_GetExceptionCode();} _SEH2_END;
    _SEH2_TRY {raise_it();} _SEH2_FINALLY {result+=_SEH2_AbnormalTermination();} _SEH2_END;
    return result;
}
'''
        (tmp / "probe.c").write_text(code)
        for flag in ("-msse2", "-mno-sse"):
            out = tmp / (flag + ".s")
            run(cc, "-S", "-O2", "-fno-omit-frame-pointer", "-Wall", "-Wextra", "-Werror",
                "-Wno-unknown-pragmas", "-I", str(root / "sdk/lib/pseh/include/pseh"), flag,
                str(tmp / "probe.c"), "-o", str(out))
            assert (".seh_savexmm" in out.read_text()) == (flag == "-msse2")
        print("AMD64 GCC PSEH SIMD/no-SIMD compile probes passed")
