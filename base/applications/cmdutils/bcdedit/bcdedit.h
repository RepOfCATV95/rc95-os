/*
 * PROJECT:     Republic of CATV 95 Boot Configuration Data Editor
 * LICENSE:     GPL-3.0-or-later
 * FILE:        base/applications/cmdutils/bcdedit/bcdedit.h
 * PURPOSE:     Inspect and validate live and offline BCD registry-hive stores.
 * COPYRIGHT:   Copyright 1997-2028 Republic of CATV 95 <catv95republic@proton.me>
 */

#pragma once

#include "rc95bcd.h"
#include "rc95bcdwalk.h"

#define BCD_MAX_STORE_SIZE (64u * 1024u * 1024u)

#define BCD_NK_COMP_NAME 0x0020u

typedef struct _ALL_OBJECTS_CONTEXT
{
    const RC95BCD_HIVE *Hive;
    BOOL Success;
} ALL_OBJECTS_CONTEXT;

VOID
Usage(VOID);

BOOL
ReadStore(PCWSTR Path, BYTE **Image, SIZE_T *ImageSize);

BOOL
GuidToText(const RC95BCD_GUID *Guid, WCHAR Text[39]);

BOOL
NormalizeObjectName(PCWSTR Input, char Output[39]);

VOID
PrintElementValue(uint32_t Id, const RC95BCD_VALUE *Value);

RC95LDR_STATUS
PrintElement(uint32_t Id, const RC95BCD_VALUE *Value, void *Context);

BOOL
EnumerateObject(const RC95BCD_HIVE *Hive,
                const char *ObjectName,
                PCWSTR DisplayName);

RC95LDR_STATUS
EnumerateObjectKey(const RC95BCD_KEY_INFO *Key, void *Opaque);

BOOL
EnumerateAllObjects(const RC95BCD_HIVE *Hive);

BOOL
ValidateWindowsBoot(const RC95BCD_HIVE *Hive);
