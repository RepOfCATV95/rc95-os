/*
 * PROJECT:    RC95-OS shared loader ABI
 * LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:    Identify a native RC95 kernel's boot compatibility contract
 * COPYRIGHT:  Copyright 1997-2028 Republic of CATV 95 <catv95republic@proton.me>
 */
#ifndef _REACTOS_RC95LDR_BOOTCONTRACT_H_
#define _REACTOS_RC95LDR_BOOTCONTRACT_H_

#include <stdint.h>

/* An RC95-private PE data export, not a Windows loader structure.
 * This pointer-free record has identical 32-bit and 64-bit layouts. */
#define RC95LDR_KERNEL_CONTRACT_EXPORT "Rc95LdrKernelBootContract"
#define RC95LDR_HAL_CONTRACT_EXPORT "Rc95LdrHalBootContract"
#define RC95LDR_HAL_CONTRACT_SIGNATURE 0x48353952u /* R95H */
#define RC95LDR_KERNEL_CONTRACT_SIGNATURE 0x42353952u /* R95B */
#define RC95LDR_KERNEL_CONTRACT_VERSION 3u
#define RC95LDR_KERNEL_CONTRACT_SIZE 32u

#define RC95LDR_KERNEL_MACHINE_I386  0x014cu
#define RC95LDR_KERNEL_MACHINE_AMD64 0x8664u
#define RC95LDR_KERNEL_PAGING_I386    1u
#define RC95LDR_KERNEL_PAGING_PAE     2u
#define RC95LDR_KERNEL_PAGING_AMD64   3u

/* Version 3 distinguishes the product compatibility target from the actual
 * private kernel layout. Windows 7 compatibility builds on switch-vista
 * retain the Vista SP2 ABI; all other supported targets require equality.
 * This is an explicit allowlist, not acceptance of arbitrary ABI mismatches. */
#define RC95LDR_KERNEL_ABI_FOR_PRODUCT(Product) \
    ((Product) == 0x06010100u ? 0x06000200u : (Product))

typedef struct _RC95LDR_KERNEL_BOOT_CONTRACT
{
    uint32_t Signature;
    uint32_t Size;
    uint32_t Version;
    uint32_t LoaderBlockVersion;
    uint32_t Machine;
    uint32_t PagingMode;
    uint32_t ProductNtddi;
    uint32_t KernelHeaderNtddi;
} RC95LDR_KERNEL_BOOT_CONTRACT;

#endif
