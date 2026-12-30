/*
 * PROJECT:     RC95-OS
 * PURPOSE:     Internal redirector FCB layout accessors
 * LICENSE:     GPL-2.0-or-later
 */

#pragma once

/* RDBSS-owned storage, not part of the published mini-redirector ABI. */
typedef struct _RC95_NONPAGED_FCB_ALLOCATION
{
    NON_PAGED_FCB Public;
#if (_WIN32_WINNT >= 0x0600)
    PVOID volatile LazyWriteThread;
#endif
} RC95_NONPAGED_FCB_ALLOCATION, *PRC95_NONPAGED_FCB_ALLOCATION;

/* Vista exposes these fields directly instead of through Specific.Fcb. */
#if (_WIN32_WINNT >= 0x0600)
#define RC95_FCB_LAZY_WRITER(pFcb) \
    (&((PRC95_NONPAGED_FCB_ALLOCATION)(pFcb)->NonPaged)->LazyWriteThread)
#define RC95_FCB_FILE_LOCK(pFcb) (&(pFcb)->FileLock)
#define RC95_FCB_LOWIO(pFcb)     (&(pFcb)->LowIoPerFcbInfo)
#else
#define RC95_FCB_LAZY_WRITER(pFcb) (&(pFcb)->Specific.Fcb.LazyWriteThread)
#define RC95_FCB_FILE_LOCK(pFcb) (&(pFcb)->Specific.Fcb.FileLock)
#define RC95_FCB_LOWIO(pFcb)     (&(pFcb)->Specific.Fcb.LowIoPerFcbInfo)
#endif
