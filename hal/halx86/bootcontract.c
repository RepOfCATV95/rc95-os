/*
 * PROJECT:    RC95-OS HAL
 * LICENSE:    GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:    Export the native RC95 HAL boot compatibility contract
 * COPYRIGHT:  Copyright 1997-2028 Republic of CATV 95 <catv95republic@proton.me>
 */
#include <hal.h>
#include <reactos/rc95ldr/bootcontract.h>
#include <reactos/rc95ldr/loaderblock.h>

C_ASSERT(sizeof(RC95LDR_KERNEL_BOOT_CONTRACT) == RC95LDR_KERNEL_CONTRACT_SIZE);
C_ASSERT(NTDDI_VERSION == RC95_KERNEL_ABI_NTDDI);
const RC95LDR_KERNEL_BOOT_CONTRACT Rc95LdrHalBootContract =
{
    RC95LDR_HAL_CONTRACT_SIGNATURE,
    RC95LDR_KERNEL_CONTRACT_SIZE,
    RC95LDR_KERNEL_CONTRACT_VERSION,
    RC95LDR_RC95_LOADER_BLOCK_VERSION,
#ifdef _M_IX86
    RC95LDR_KERNEL_MACHINE_I386,
#ifdef _X86PAE_
    RC95LDR_KERNEL_PAGING_PAE,
#else
    RC95LDR_KERNEL_PAGING_I386,
#endif
#else
    RC95LDR_KERNEL_MACHINE_AMD64,
    RC95LDR_KERNEL_PAGING_AMD64,
#endif
    REACTOS_TARGET_NTDDI,
    NTDDI_VERSION
};
