#!/usr/bin/env python3
# PROJECT:    RC95-OS API tests
# LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:    Source contracts for native x86/x64 boot and trap safety
# COPYRIGHT:  Copyright 1997-2028 RC95-OS contributors

import os
import pathlib
import shutil
import subprocess
import tempfile
import re
import unittest

ROOT = pathlib.Path(__file__).resolve().parents[3]


def source(path):
    return (ROOT / path).read_text(encoding="utf-8")


class KernelBootRegressionTests(unittest.TestCase):
    def test_up_and_mp_pcr_access_is_segment_relative(self):
        header = source("sdk/include/ndk/i386/ketypes.h")
        definitions = re.findall(r"^#define KeGetPcr\(\).*", header, re.M)
        self.assertEqual(len(definitions), 1)
        self.assertIn("__readfsdword(FIELD_OFFSET(KPCR, SelfPcr))", definitions[0])
        for path in ("sdk/include/ndk/i386/asm.h",
                     "sdk/include/asm/ks386.template.h"):
            text = source(path)
            self.assertRegex(text, r"#define PCR\s+fs:")
            self.assertNotRegex(text, r"#define PCR[^\n]*FFDFF000")

    def test_i386_guard_pages_are_outside_usable_stacks(self):
        boot = source("ntoskrnl/ke/i386/kiinit.c")
        for stack in ("P0BootStackData", "KiDoubleFaultStackData", "KiNmiStackData"):
            self.assertIn(f"{stack}[PAGE_SIZE + KERNEL_STACK_SIZE]", boot)
            self.assertIn(f"&{stack}[sizeof({stack})]", boot)
            self.assertIn(f"KiMarkPageAsReadOnly({stack});", boot)
        cpu = source("ntoskrnl/ke/i386/cpu.c")
        self.assertIn("Tss->Esp = KiNmiStack;", cpu)
        self.assertIn("Tss->Esp = KiDoubleFaultStack;", cpu)

    def test_prefetch_activation_does_not_write_executable_pages(self):
        boot = source("ntoskrnl/ke/i386/kiinit.c")
        self.assertNotIn("(PCHAR)RtlPrefetchMemoryNonTemporal", boot)
        self.assertLess(boot.index("KeIpiGenericCall(Ki386EnableXMMIExceptions"),
                        boot.index("InterlockedExchange((PLONG)&KiPrefetchNTAEnabled"))
        asm = source("ntoskrnl/rtl/i386/prefetch.S")
        self.assertRegex(asm, r"cmp dword ptr \[_KiPrefetchNTAEnabled\], 0\s+je PrefetchDone")
        self.assertRegex(asm, r"test edx, edx\s+jz PrefetchDone")
        self.assertLess(asm.index("je PrefetchDone"), asm.index("prefetchnta byte ptr"))

    def test_amd64_boot_and_ap_exception_stacks_are_distinct(self):
        boot = source("ntoskrnl/ke/amd64/kiinit.c")
        for index, stack in ((1, "DoubleFaultStack"), (2, "McheckStack"),
                             (3, "NmiStack")):
            self.assertIn(f"Tss->Ist[{index}] = (ULONG64){stack};", boot)
        bsp_call = boot.split("KiInitializeProcessorBootStructures(0,", 1)[1].split(");", 1)[0]
        for name in ("KiP0DpcStackData", "KiP0DoubleFaultStack",
                     "KiP0McheckStackData", "KiP0NmiStackData"):
            self.assertEqual(bsp_call.count(name), 1)
        ap = source("ntoskrnl/ke/amd64/mproc.c")
        self.assertIn("McheckStack = MmCreateKernelStack(FALSE, 0);", ap)
        self.assertIn("MmDeleteKernelStack(McheckStack, FALSE);", ap)
        self.assertEqual(ap.count("McheckStack = NULL;"), 2)
        self.assertRegex(ap, r"DoubleFaultStack,\s+McheckStack,\s+NmiStack\);")

    def test_x86_stack_switch_is_assembly_only(self):
        header = source("ntoskrnl/include/internal/i386/ke.h")
        self.assertIn("KiSwitchToBootStack(IN ULONG_PTR InitialStack);", header)
        self.assertNotIn('"%esp"', header)
        asm = source("ntoskrnl/ke/i386/ctxswitch.S")
        switch = asm.split("_KiSwitchToBootStack@4:", 1)[1].split("/*", 1)[0]
        self.assertRegex(switch, r"mov eax, \[esp \+ 4\]\s+mov esp, eax")
        self.assertIn("NPX_FRAME_LENGTH + KTRAP_FRAME_ALIGN + KTRAP_FRAME_LENGTH", switch)
        self.assertIn("jmp _KiSystemStartupBootStack@0", switch)
        self.assertIn("fxsave [eax]", asm)

    @unittest.skipUnless(os.name == "posix" and shutil.which(os.environ.get("CC", "cc")),
                         "requires a native GCC/Clang-style assembler driver")
    def test_x86_boot_assembly_object(self):
        cc = os.environ.get("CC", "cc")
        if not re.search(r"(x86_64|i[3-6]86)", subprocess.check_output([cc, "-dumpmachine"], text=True)):
            self.skipTest("requires an x86 compiler")
        asm = source("ntoskrnl/ke/i386/ctxswitch.S")
        body = asm[asm.index("PUBLIC _KiSwitchToBootStack@4"):asm.index("/* FIXFIX:", asm.index("PUBLIC _KiSwitchToBootStack@4"))]
        # ELF host assemblers cannot use COFF stdcall decorations; only
        # translate symbol declarations, leaving the instruction body intact.
        body = re.sub(r"@(?:0|4)\b", "", body).replace("PUBLIC ", ".globl ")
        header = source("sdk/include/ndk/i386/asm.h")
        defines = []
        for name in ("NPX_FRAME_LENGTH", "KTRAP_FRAME_ALIGN", "KTRAP_FRAME_LENGTH", "CR0_EM", "CR0_TS", "CR0_MP"):
            value, = re.findall(r"^#define " + name + r"\s+(0x[0-9A-Fa-f]+)", header, re.M)
            defines.append(f".equ {name}, {value}")
        with tempfile.TemporaryDirectory() as tmp:
            path = pathlib.Path(tmp)
            asmfile = path / "boot.s"
            obj = path / "boot.o"
            asmfile.write_text(".intel_syntax noprefix\n.text\n" + "\n".join(defines) + "\n" + body)
            subprocess.run([cc, "-m32", "-c", str(asmfile), "-o", str(obj)], check=True)
            self.assertTrue(obj.stat().st_size)

    def test_x86_pse_never_replaces_boot_page_tables(self):
        boot = source("ntoskrnl/ke/i386/kiinit.c")
        pat = source("ntoskrnl/ke/i386/patpge.c")
        self.assertIn("KeIpiGenericCall(Ki386EnableTargetLargePage, 0)", boot)
        self.assertNotIn("Ki386CreateIdentityMap", boot)
        fn = pat.split("Ki386EnableTargetLargePage(", 1)[1]
        self.assertNotIn("__writecr3", fn)
        self.assertNotIn("__writecr0", fn)
        self.assertIn("__writecr4(Cr4 | CR4_PSE);", fn)
        self.assertIn("KeRestoreInterrupts(Enabled);", fn)

    def test_release_file_context_detach_is_not_an_assertion(self):
        fs = source("ntoskrnl/fsrtl/filtrctx.c")
        fn = fs.split("FsRtlPTeardownPerFileObjectContexts(", 1)[1].split("/* PUBLIC", 1)[0]
        self.assertIn("if (!NT_SUCCESS(IoChangeFileObjectFilterContext", fn)
        self.assertNotIn("ASSERT(IoChangeFileObjectFilterContext", fn)
        self.assertLess(fn.index("IoChangeFileObjectFilterContext"), fn.index("ExFreePoolWithTag"))

    def test_toolchain_build_contracts(self):
        ms = source("sdk/cmake/msvc.cmake")
        self.assertIn("/OPT:NOICF", ms)
        self.assertIn("remove_target_compile_option(${MODULE} /GT)", ms)
        self.assertIn("/TC /EP /P /Fi", ms)
        self.assertIn("VERBATIM", ms)
        gcc = source("sdk/cmake/gcc.cmake")
        self.assertNotIn("-momit-leaf-frame-pointer", gcc)
        self.assertRegex(gcc, r'if\(CMAKE_C_COMPILER_ID STREQUAL "GNU"\)\s+add_compile_options\("\$<\$<COMPILE_LANGUAGE:C,CXX>:-fno-fat-lto-objects>"\)')
        ms_toolchain = source("toolchain-msvc.cmake")
        self.assertIn('if(CMAKE_GENERATOR MATCHES "^Visual Studio" AND NOT DEFINED CMAKE_GENERATOR_PLATFORM)', ms_toolchain)
        clang = source("toolchain-clang.cmake")
        for tool in ("CMAKE_DLLTOOL dlltool", "CMAKE_OBJCOPY objcopy", "CMAKE_STRIP strip", "LD_EXECUTABLE ld"):
            self.assertIn("rc95_require_clang_binutil(" + tool + ")", clang)
        self.assertIn('set(GXX_EXECUTABLE "${RC95_CLANG_GXX}")', gcc)

    @unittest.skipUnless(os.name == "posix" and shutil.which(os.environ.get("CC", "cc")),
                         "requires a native GCC/Clang-style C compiler")
    def test_x86_frequency_and_control_state_debug_and_release(self):
        boot = source("ntoskrnl/ke/i386/kiinit.c")
        mhz = boot[boot.index("static BOOLEAN\nKiComputeSampleMHz"):
                   boot.index("VOID NTAPI Ki386ProbeMxCsrState")]
        mxcsr = boot[boot.index("static ULONG\nKiReadMxCsrMask"):
                     boot.index('CODE_SEG("INIT")\nVOID\nNTAPI\nKiInitMachineDependent')]
        pat = source("ntoskrnl/ke/i386/patpge.c")
        pse = pat[pat.index("ULONG_PTR\nNTAPI\nKi386EnableTargetLargePage"):]
        fixture = r"""
#include <stdint.h>
#include <stdlib.h>
#include <stdio.h>
typedef uint32_t ULONG, *PULONG;
typedef uint64_t ULONGLONG;
typedef int64_t LONGLONG;
typedef uintptr_t ULONG_PTR;
typedef int BOOLEAN;
typedef struct { union { struct { ULONG MXCsrMask; } FxArea; } U; } FX_SAVE_AREA;
#define MAXULONG UINT32_MAX
#define TRUE 1
#define FALSE 0
#define VOID void
#define NTAPI
#define IN
#define DECLSPEC_ALIGN(n) __attribute__((aligned(n)))
#define UNREFERENCED_PARAMETER(n) (void)(n)
#define CR0_MP 2u
#define CR0_EM 4u
#define CR0_TS 8u
#define CR4_PSE 16u
#define CHECK(e) do { if (!(e)) { fprintf(stderr, "check failed at %d\n", __LINE__); abort(); } } while (0)
static ULONG_PTR cr0, cr4;
static unsigned irq, writes, flushes, probes, supplied_mask;
static BOOLEAN KeDisableInterrupts(void) { BOOLEAN old = irq; irq = 0; return old; }
static void KeRestoreInterrupts(BOOLEAN old) { CHECK(!irq); irq=old; }
static ULONG_PTR __readcr0(void) { return cr0; }
static void __writecr0(ULONG_PTR v) { CHECK(!irq); cr0=v; }
static ULONG_PTR __readcr4(void) { return cr4; }
static void __writecr4(ULONG_PTR v) { CHECK(!irq); cr4=v; writes++; }
static void KeFlushCurrentTb(void) { CHECK(!irq); flushes++; }
static void Ki386ProbeMxCsrState(FX_SAVE_AREA *p) {
    CHECK(!irq && !(cr0 & (CR0_MP|CR0_EM|CR0_TS)));
    CHECK(((uintptr_t)p & 15) == 0);
    p->U.FxArea.MXCsrMask = supplied_mask;
    probes++;
}
"""
        main = r"""
int main(void) {
    ULONG mhz = 42;
    CHECK(KiComputeSampleMHz(150000000, 500000, 10000000, &mhz) && mhz == 3000);
    CHECK(KiComputeSampleMHz(149950000, 500000, 10000000, &mhz) && mhz == 2999);
    CHECK(KiComputeSampleMHz(150025000, 500000, 10000000, &mhz) && mhz == 3001);
    CHECK(!KiComputeSampleMHz(1, 0, 1, &mhz) && mhz == 3001);
    CHECK(!KiComputeSampleMHz(1, -1, 1, &mhz));
    CHECK(!KiComputeSampleMHz(-1, 1, 1, &mhz));
    CHECK(!KiComputeSampleMHz(1, 1, 0, &mhz));
    CHECK(!KiComputeSampleMHz(INT64_MAX, 1, INT64_MAX, &mhz));
    CHECK(!KiComputeSampleMHz(1, INT64_MAX, 1, &mhz));
    CHECK(!KiComputeSampleMHz(INT64_MAX, 1, 1, &mhz));
    irq=1; cr4=0x20; cr0=0x8000000e;
    CHECK(Ki386EnableTargetLargePage(0) == 0 && irq && cr4 == 0x30);
    CHECK(writes == 1 && flushes == 1 && cr0 == 0x8000000e);
    irq=0;
    CHECK(Ki386EnableTargetLargePage(0) == 0 && !irq && writes == 1 && flushes == 1);
    irq=1; supplied_mask=0;
    CHECK(KiReadMxCsrMask() == 0xffbf && cr0 == 0x8000000e && irq);
    irq=0; supplied_mask=0xffff;
    CHECK(KiReadMxCsrMask() == 0xffff && cr0 == 0x8000000e && !irq && probes == 2);
    return 0;
}
"""
        cc = os.environ.get("CC", "cc")
        with tempfile.TemporaryDirectory() as tmp:
            path = pathlib.Path(tmp)
            c = path / "test.c"
            exe = path / "test"
            c.write_text(fixture + mhz + mxcsr + pse + main, encoding="utf-8")
            for flags in (["-O0", "-g"], ["-O2", "-DNDEBUG"]):
                subprocess.run([cc, "-std=c99", "-Wall", "-Wextra", "-Werror",
                                "-fsanitize=undefined", *flags, str(c), "-o", str(exe)], check=True)
                subprocess.run([str(exe)], check=True)

    @unittest.skipUnless(os.name == "posix" and shutil.which(os.environ.get("CC", "cc")),
                         "requires a native GCC/Clang-style C compiler")
    def test_x86_compiler_managed_frames(self):
        cc = os.environ.get("CC", "cc")
        if not re.search(r"(x86_64|i[3-6]86)", subprocess.check_output([cc, "-dumpmachine"], text=True)):
            self.skipTest("requires an x86 compiler")
        pseh = source("sdk/lib/pseh/include/pseh/pseh3.h")
        macro, = re.findall(r"^#define _SEH3\$_EnforceFramePointer\(\).*", pseh, re.M)
        self.assertNotIn('"%esp"', macro)
        self.assertIn("__builtin_frame_address(0)", macro)
        crt = source("sdk/lib/crt/startup/crtexe.c")
        self.assertNotIn('"%esp"', crt)
        self.assertIn("__attribute__((force_align_arg_pointer))", crt)
        flags = ["-mstack-alignment=16"] if "clang" in subprocess.check_output([cc, "--version"], text=True) else ["-mpreferred-stack-boundary=4"]
        snippet = macro + r"""
void frame(void) { _SEH3$_EnforceFramePointer(); }
extern void application_main(void);
__attribute__((force_align_arg_pointer,noinline))
void startup(void) { application_main(); }
"""
        with tempfile.TemporaryDirectory() as tmp:
            path = pathlib.Path(tmp)
            c = path / "test.c"
            asm = path / "test.s"
            c.write_text(snippet, encoding="utf-8")
            for opt in ("-O0", "-O2"):
                subprocess.run([cc, "-m32", opt, "-fomit-frame-pointer",
                                "-fno-optimize-sibling-calls", "-Wall", "-Wextra",
                                "-Werror", *flags, "-S", str(c), "-o", str(asm)], check=True)
                emitted = asm.read_text()
                self.assertRegex(emitted, r"movl\s+%esp,\s*%ebp")
                self.assertRegex(emitted, r"andl\s+\$-16,\s*%esp")

    @unittest.skipUnless(os.name == "posix" and shutil.which("cmake"),
                         "requires CMake and POSIX mock tool executables")
    def test_toolchain_selection_with_mock_tools(self):
        with tempfile.TemporaryDirectory() as tmp:
            path = pathlib.Path(tmp)
            script = path / "check.cmake"
            env = os.environ.copy()
            env["PATH"] = str(path) + os.pathsep + env["PATH"]
            for arch, triplet in (("i386", "i686-w64-mingw32"), ("amd64", "x86_64-w64-mingw32")):
                for tool in ("gcc", "g++", "windres", "dlltool", "strip", "objcopy", "ld"):
                    shim = path / (triplet + "-" + tool)
                    shim.write_text('#!/bin/sh\ncase "$1" in\n-dumpmachine) echo "${TEST_MACHINE}";;\n-dumpversion) echo 14.2.0;;\nesac\n')
                    shim.chmod(0o755)
                env["TEST_MACHINE"] = triplet
                for compiler in ("gcc", "clang"):
                    script.write_text(f'include("{ROOT / ("toolchain-" + compiler + ".cmake")}")\n'
                                      f'if(NOT CMAKE_LINKER STREQUAL "{path / (triplet + "-ld")}")\n'
                                      'message(FATAL_ERROR "wrong linker")\nendif()\n')
                    cmd = ["cmake", f"-DARCH={arch}", "-P", str(script)]
                    subprocess.run(cmd, env=env, check=True, capture_output=True, text=True)
                    env["TEST_MACHINE"] = "aarch64-wrong-mingw32"
                    rejected = subprocess.run(cmd, env=env, capture_output=True, text=True)
                    self.assertNotEqual(rejected.returncode, 0)
                    env["TEST_MACHINE"] = triplet
            for generator, expected in (("Ninja", ""), ("Visual Studio 17 2022", "Win32")):
                script.write_text(f'set(CMAKE_GENERATOR "{generator}")\n'
                                  f'include("{ROOT / "toolchain-msvc.cmake"}")\n'
                                  f'if(NOT "${{CMAKE_GENERATOR_PLATFORM}}" STREQUAL "{expected}")\n'
                                  'message(FATAL_ERROR "wrong platform")\nendif()\n')
                subprocess.run(["cmake", "-DARCH=i386", "-P", str(script)], check=True,
                               capture_output=True, text=True)


if __name__ == "__main__":
    unittest.main()
