/*
 * PROJECT:     CATV 95 Setup Library
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     WIM-extracting Mechanism for CATV 95 Setup
 * COPYRIGHT:   Copyright 1997-2028 Republic of CATV 95 <catv95republic@proton.me>
 */

#include <precomp.h>
#include "wimoperator.h"

#define NDEBUG
#include <debug.h>

NTSTATUS
ExtractWimInstallIntoDir(
    _In_ PCWSTR TargetPartition,
    _In_ PCWSTR CompressionType)
{
    return STATUS_NOT_IMPLEMENTED;
}

NTSTATUS
QueryWimInstallFromSources(
    _In_ PCWSTR CompressionType)
{
	return STATUS_NOT_IMPLEMENTED;
}
