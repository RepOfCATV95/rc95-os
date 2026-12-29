#!/usr/bin/env python3
# PROJECT:    RC95-OS API tests
# LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:    Source contracts for native x86/x64 boot and trap safety
# COPYRIGHT:  Copyright 1997-2028 RC95-OS contributors

import pathlib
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


if __name__ == "__main__":
    unittest.main()
