/*
 * PROJECT:    RC95-OS BIOS Loader
 * LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:    AMD64 Stage-1 long-mode entry ABI: low-memory paging/GDT layout
 * COPYRIGHT:  Copyright 1997-2028 Republic of CATV 95 <catv95republic@proton.me>
 */

/*
 * The real-mode Stage-1 loader enters an AMD64 payload in IA-32e mode. It
 * builds the first address space and descriptor table itself, in a fixed
 * low-memory area, because no C runtime or allocator exists yet. This header
 * is the single source of truth for that layout; it is included by C, GNU as
 * (.S) and the MASM-preprocessed Stage-1 sources, so it holds preprocessor
 * definitions only. HEX() is supplied by asm.inc for MASM/GAS and falls back
 * to the C spelling below.
 *
 * Execution state handed to the payload (Rc95LdrBiosStage1Main):
 *  - 64-bit mode, CPL 0, CS = SEL_CODE64, DS/ES/SS = SEL_DATA, FS/GS null.
 *  - Interrupts masked (IF=0), DF=0, an empty IDT (limit 0): the payload must
 *    install its own IDT before it unmasks anything. NMI is not masked by
 *    Stage 1 and would triple-fault until an IDT exists.
 *  - CR3 = STAGE1_PML4 (4-level paging, PCID/LA57 clear), CR4 = PAE |
 *    OSFXSR | OSXMMEXCPT, CR0 = PG | WP | NE | MP | PE, EFER = LME | LMA |
 *    NXE. SSE2 is usable. This is exactly the environment the AMD64 BIOS
 *    bridge (amd64bridge.c, transition.S) requires of its caller.
 *  - RCX and RDI = B95H handoff pointer (Windows x64 and System V first
 *    argument), RSP = B95H.ProtectedStackTop aligned for a call with 32 bytes
 *    of shadow space.
 *
 * Address-space policy (identity mapped, physical == virtual):
 *  - [0, 2 MiB) is mapped with 4-KiB PTEs so individual pages can carry
 *    separate permissions. The AMD64 BIOS bridge requires exactly that: its
 *    page-table walker rejects a 2-MiB leaf over its workspace because RT64
 *    and the island need X+RO while the other pages need RW+NX.
 *      pages 0x000..0x007   RW NX   IVT, BDA, low scratch
 *      pages 0x008..0x00F   RO  X   the Stage-1 code window (0x8000..0xFFFF)
 *      pages 0x010..0x0FF   RW NX   paging/GDT area, conventional memory, ROMs
 *      pages 0x100..0x1FF   RW  X   first payload megabyte (flat image)
 *  - [2 MiB, 4 GiB) is mapped with 2-MiB RW X leaves. A flat payload has no
 *    section permissions to honour; the loader installs finer mappings when
 *    it builds the kernel address space.
 *  - Nothing above 4 GiB is mapped; every B95I extent is below 4 GiB.
 *  - EFER.NXE is enabled so the NX bits above are architecturally valid. A
 *    CPU without NX is rejected before the disk is touched, because the BIOS
 *    bridge refuses an address space without NXE anyway.
 */
#ifndef _RC95LDR_BIOS_AMD64_STAGE1_H_
#define _RC95LDR_BIOS_AMD64_STAGE1_H_

#ifndef HEX
#define HEX(x) 0x##x
#endif

/*
 * Fixed low-memory area owned by the Stage-1 address space: eight
 * contiguous pages above the 64-KiB BIOS transfer buffer (0x10000..0x1ffff).
 * The payload must reserve this extent before choosing a bridge workspace,
 * and keep it reserved for as long as CR3 points at it.
 */
#define RC95LDR_BIOS_AMD64_S1_AREA_BASE     HEX(20000)
#define RC95LDR_BIOS_AMD64_S1_AREA_LENGTH   HEX(8000)

/* Native WINLOAD preparation has nested frames larger than 16 KiB. */
#define RC95LDR_BIOS_AMD64_S1_STACK_SIZE    HEX(80000)

#define RC95LDR_BIOS_AMD64_S1_PML4          HEX(20000)
#define RC95LDR_BIOS_AMD64_S1_PDPT          HEX(21000)
/* Four contiguous page directories: 2048 entries, one per 2 MiB of [0,4GiB). */
#define RC95LDR_BIOS_AMD64_S1_PD            HEX(22000)
#define RC95LDR_BIOS_AMD64_S1_PD_COUNT      4
#define RC95LDR_BIOS_AMD64_S1_PT            HEX(26000)
#define RC95LDR_BIOS_AMD64_S1_DESC          HEX(27000)

/* Descriptor page: GDT at +0x000, its 10-byte GDTR image at +0x100, and an
 * all-zero IDTR image at +0x110 (limit 0). The rest of the page stays zero. */
#define RC95LDR_BIOS_AMD64_S1_GDT           HEX(27000)
#define RC95LDR_BIOS_AMD64_S1_GDT_ENTRIES   4
#define RC95LDR_BIOS_AMD64_S1_GDT_LIMIT     31
#define RC95LDR_BIOS_AMD64_S1_GDTR          HEX(27100)
#define RC95LDR_BIOS_AMD64_S1_IDTR          HEX(27110)
#define RC95LDR_BIOS_AMD64_S1_EMERGENCY_IDT HEX(27200)

#define RC95LDR_BIOS_AMD64_S1_SEL_CODE64    HEX(0008)
#define RC95LDR_BIOS_AMD64_S1_SEL_DATA      HEX(0010)
#define RC95LDR_BIOS_AMD64_S1_SEL_CODE32    HEX(0018)

/* Descriptor images as two little-endian dwords (low, high). */
#define RC95LDR_BIOS_AMD64_S1_DESC_LOW      HEX(0000FFFF)
#define RC95LDR_BIOS_AMD64_S1_DESC_CODE64   HEX(00AF9A00) /* G L P DPL0 code */
#define RC95LDR_BIOS_AMD64_S1_DESC_DATA     HEX(00CF9200) /* G D P DPL0 RW   */
#define RC95LDR_BIOS_AMD64_S1_DESC_CODE32   HEX(00CF9A00) /* G D P DPL0 code */

/* Paging-structure entries. NX is bit 63, i.e. bit 31 of the high dword. */
#define RC95LDR_BIOS_AMD64_S1_PTE_P         HEX(00000001)
#define RC95LDR_BIOS_AMD64_S1_PTE_RW        HEX(00000002)
#define RC95LDR_BIOS_AMD64_S1_PTE_PS        HEX(00000080)
#define RC95LDR_BIOS_AMD64_S1_PTE_NX_HIGH   HEX(80000000)
#define RC95LDR_BIOS_AMD64_S1_PTE_TABLE     HEX(00000003) /* P | RW          */
#define RC95LDR_BIOS_AMD64_S1_PTE_LARGE     HEX(00000083) /* P | RW | PS     */
#define RC95LDR_BIOS_AMD64_S1_PT_STAGE1_FIRST_PAGE  8     /* 0x8000          */
#define RC95LDR_BIOS_AMD64_S1_PT_STAGE1_END_PAGE    16    /* 0x10000         */
#define RC95LDR_BIOS_AMD64_S1_PT_PAYLOAD_FIRST_PAGE 256   /* 0x100000        */
#define RC95LDR_BIOS_AMD64_S1_PT_PAGES      512

/* Control-register and MSR bits Stage 1 programs. */
#define RC95LDR_BIOS_AMD64_S1_CR0_KEEP      HEX(9FFFFFF3) /* drops CD NW EM TS */
#define RC95LDR_BIOS_AMD64_S1_CR0_SET       HEX(80010023) /* PG WP NE MP PE  */
#define RC95LDR_BIOS_AMD64_S1_CR4_SET       HEX(00000620) /* PAE OSFXSR OSXMMEXCPT */
#define RC95LDR_BIOS_AMD64_S1_MSR_EFER      HEX(C0000080)
#define RC95LDR_BIOS_AMD64_S1_EFER_SET      HEX(00000900) /* LME | NXE       */

/* CPUID requirements checked in real mode before any disk access. */
#define RC95LDR_BIOS_AMD64_S1_CPUID_EFLAGS_ID   HEX(00200000)
#define RC95LDR_BIOS_AMD64_S1_CPUID_EXT_MAX     HEX(80000001)
#define RC95LDR_BIOS_AMD64_S1_CPUID_EXT_EDX     HEX(20100000) /* LM (29) NX (20) */
#define RC95LDR_BIOS_AMD64_S1_CPUID_STD_EDX     HEX(07000060) /* MSR PAE FXSR SSE SSE2 */

#endif /* _RC95LDR_BIOS_AMD64_STAGE1_H_ */
