/*
 * COPYRIGHT:       See COPYING in the top level directory
 * PROJECT:         ReactOS Kernel
 * FILE:            ntoskrnl/rtl/i386/stack.S
 * PURPOSE:         Stack Support for RTL
 * PROGRAMMERS:     Alex Ionescu (alex.ionescu@reactos.org)
 */

/* INCLUDES ******************************************************************/

#include <asm.inc>
#include <ks386.inc>

EXTERN _KePrefetchNTAGranularity:DWORD
EXTERN _KiPrefetchNTAEnabled:DWORD

/* FUNCTIONS *****************************************************************/
.code

PUBLIC @RtlPrefetchMemoryNonTemporal@8
@RtlPrefetchMemoryNonTemporal@8:

    /* Do not modify executable code during boot. The flag is set only
     * after SSE setup on all processors has completed. */
    cmp dword ptr [_KiPrefetchNTAEnabled], 0
    je PrefetchDone
    test edx, edx
    jz PrefetchDone

    /* Get granularity */
    mov eax, [_KePrefetchNTAGranularity]

    /* Prefetch this line */
FetchLine:
    prefetchnta byte ptr [ecx]

    /* Update address and count */
    add ecx, eax
    sub edx, eax

    /* Keep looping for the next line, or return if done */
    ja FetchLine
PrefetchDone:
    ret

END
