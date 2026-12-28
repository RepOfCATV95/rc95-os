/*
 * PROJECT:    RC95-OS Kernel
 * LICENSE:    GPL - See COPYING in the top level directory
 * PURPOSE:    AMD64 EFI runtime floating-point state helpers
 * COPYRIGHT:  Copyright 1997-2028 Republic of CATV 95 <catv95republic@proton.me>
 */

#include <asm.inc>

.code64

/* Microsoft x64 ABI. These leaf functions use only volatile registers.
 * The caller checks the CPU capabilities and provides an aligned buffer.
 * Explicit instruction bytes keep older assemblers independent of XSAVE
 * mnemonic support (the REX.W prefix is required for the 64-bit format). */

PUBLIC ExpEfiReadXcr0
ExpEfiReadXcr0:
    xor ecx, ecx
    .byte HEX(0F), HEX(01), HEX(D0) /* xgetbv */
    shl rdx, 32
    or rax, rdx
    ret

PUBLIC ExpEfiXSave
ExpEfiXSave:
    mov eax, edx
    shr rdx, 32
    .byte HEX(48), HEX(0F), HEX(AE), HEX(21) /* xsave64 [rcx] */
    ret

PUBLIC ExpEfiXRstor
ExpEfiXRstor:
    mov eax, edx
    shr rdx, 32
    .byte HEX(48), HEX(0F), HEX(AE), HEX(29) /* xrstor64 [rcx] */
    ret

PUBLIC ExpEfiFxSave
ExpEfiFxSave:
    .byte HEX(48), HEX(0F), HEX(AE), HEX(01) /* fxsave64 [rcx] */
    ret

PUBLIC ExpEfiFxRstor
ExpEfiFxRstor:
    .byte HEX(48), HEX(0F), HEX(AE), HEX(09) /* fxrstor64 [rcx] */
    ret

#ifdef __ELF__
.section .note.GNU-stack,"",@progbits
#endif

END
