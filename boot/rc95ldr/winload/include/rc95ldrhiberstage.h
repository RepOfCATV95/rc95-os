/*
 * PROJECT:    RC95LDR
 * LICENSE:    GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:    Firmware-independent hibernation copy plan interface
 * COPYRIGHT:  Copyright 1997-2029 Republic of CATV 95 <catv95republic@proton.me>
 */
#ifndef RC95LDR_HIBER_STAGE_H
#define RC95LDR_HIBER_STAGE_H

#include <stdint.h>
#include <stddef.h>
#include "rc95ldr.h"

/* The entire physically contiguous arena must be outside the saved RAM
 * image. Its prefix is reserved for the independent code, stack and
 * translation tables. No allocation or firmware call is needed by a
 * consumer of the sealed plan. All addresses in records are physical. */
typedef struct _RC95LDR_HIBER_COPY {
    uint64_t Destination;
    uint64_t Source;
    uint64_t Length;
} RC95LDR_HIBER_COPY;

typedef struct _RC95LDR_HIBER_STAGE {
    void *Mapping;
    uint64_t PhysicalBase;
    size_t Capacity;
    size_t Reserved;
    size_t RecordCapacity;
    size_t Count;
    size_t Used;
    uint32_t Machine, Flags, StateSize, FxOffset;
    uint64_t ResumeFlag;
    uint8_t State[2048];
    int Sealed;
    /* Optional compact relocation mode. The original arena is protected
     * from every destination. The separate firmware-owned data allocation
     * may overlap destinations; the ordered copy plan handles dependencies. */
    void *DataMapping;
    uint64_t DataBase;
    size_t DataCapacity, DataUsed;
    size_t PlanOffset, PlanCount, OwnersOffset, MarksOffset;
    int Relocate;
} RC95LDR_HIBER_STAGE;

/* Required protected arena size, including page-table/code Reserved bytes,
 * page-granular records, worst-case cycle plan and graph scratch. */
RC95LDR_STATUS Rc95LdrHiberRelocationBytes(uint64_t Pages, size_t Reserved,
                                        size_t *Bytes);
RC95LDR_STATUS Rc95LdrHiberStageBegin(RC95LDR_HIBER_STAGE *Stage);
int Rc95LdrHiberStageDisjoint(const RC95LDR_HIBER_STAGE *Stage,
                             uint64_t Base, uint64_t Length);
RC95LDR_STATUS Rc95LdrHiberStageAppend(RC95LDR_HIBER_STAGE *Stage,
    uint64_t Base, const void *Data, size_t Length);
RC95LDR_STATUS Rc95LdrHiberStageSeal(RC95LDR_HIBER_STAGE *Stage,
                                   uint64_t Pages, uint64_t ResumeFlag);
const RC95LDR_HIBER_COPY *Rc95LdrHiberStageRecords(const RC95LDR_HIBER_STAGE *Stage);
/* Ordered physical copy operations; Source==0 denotes zero-fill. */
const RC95LDR_HIBER_COPY *Rc95LdrHiberStagePlan(const RC95LDR_HIBER_STAGE *Stage,
                                              size_t *Count);

/* The isolated copy tail consumes this fixed-width record from the arena
 * after firmware shutdown. The architecture-specific continuation must be
 * in the reserved prefix and mapped by the eventual saved-CR3 bridge. */
typedef struct _RC95LDR_HIBER_COPY_ENV {
    uint64_t Root, Records, Count, Continuation, State, Flags, Stack;
} RC95LDR_HIBER_COPY_ENV;

#define RC95LDR_HIBER_COPY_AMD64_4 4u
#define RC95LDR_HIBER_COPY_AMD64_5 5u
#define RC95LDR_HIBER_COPY_I386 2u

/* Build private, 4K identity mappings only for the arena and destinations.
 * Table storage is a page-aligned subrange of the reserved prefix. */
RC95LDR_STATUS Rc95LdrHiberBuildCopyRoot(const RC95LDR_HIBER_STAGE *,
    unsigned Mode, size_t TableOffset, size_t TableBytes, uint64_t *Root);


/* Clone the saved root, retaining the kernel mappings, and add private
 * identity mappings only for the reserved arena prefix. The bridge can
 * be entered after copying saved RAM; kernel control-state restoration
 * later switches to the original saved CR3. Existing mappings that would
 * collide with the identity island are rejected. */
RC95LDR_STATUS Rc95LdrHiberBuildResumeBridge(const RC95LDR_HIBER_STAGE *,
    unsigned Mode, size_t TableOffset, size_t TableBytes, uint64_t *Root);

/* Lay out both roots, the copy tail, saved context and resume trampoline
 * within the arena. The caller supplies position-independent native code
 * spans, and must enter Entry with Env in RCX (AMD64) / EAX (i386), from an
 * identity mapping, after firmware shutdown and interrupt isolation. */
RC95LDR_STATUS Rc95LdrHiberPrepareCopyEnvironment(const RC95LDR_HIBER_STAGE *,
    unsigned Mode, const void *CopyCode, size_t CopyBytes,
    const void *ResumeCode, size_t ResumeBytes, uint64_t *Entry, uint64_t *Env);

#endif
