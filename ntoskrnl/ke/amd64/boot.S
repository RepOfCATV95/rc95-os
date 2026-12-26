/*
 * PROJECT:     ReactOS Kernel
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Boot stack switching for x64
 * COPYRIGHT:   Copyright 2010 Timo Kreuzer <timo.kreuzer@reactos.org>
 */

/* INCLUDES ******************************************************************/

#include <asm.inc>
#include <ksamd64.inc>

EXTERN KiSystemStartupBootStack:PROC

/* GLOBALS *******************************************************************/


/* FUNCTIONS *****************************************************************/

.code64

/**
 * VOID
 * KiSwitchToBootStack(
 *     IN ULONG_PTR InitialStack<rcx>)
 */
PUBLIC KiSwitchToBootStack
.PROC KiSwitchToBootStack

    /* Setup the new stack */
    mov ax, HEX(18)
    mov ss, ax
    mov rsp, rcx
    // Note: 8 bytes extra to compensate for the missing return address on
    // the stack. On function entry the stack is unaligned by 8!!
    sub rsp, HEX(308) // FIXME
    .ENDPROLOG

    jmp KiSystemStartupBootStack

.ENDP

/* The C bootstrap has installed its resident GDT and initialized the TSS.
 * Reload CS explicitly: LGDT does not update cached segment descriptors.
 * REX.W + RETF consumes the two 64-bit stack entries on both assemblers. */
PUBLIC KiRc95LoadBootSegments
KiRc95LoadBootSegments:
    push KGDT64_R0_CODE
#ifdef _USE_ML
    lea rax, [KiRc95BootSegmentsReady]
#else
    lea rax, [rip + KiRc95BootSegmentsReady]
#endif
    push rax
#ifdef _USE_ML
    DB 48h, 0CBh
#else
    .byte 0x48, 0xcb
#endif
KiRc95BootSegmentsReady:
    mov ax, KGDT64_R0_DATA
    mov ss, ax
    mov ds, ax
    mov es, ax
    mov ax, KGDT64_SYS_TSS
    ltr ax
    ret

END


