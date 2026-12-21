/*
 * PROJECT:    RC95-OS loader
 * LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:    BCD boot candidate walker contract
 * COPYRIGHT:  Copyright 1997-2028 Republic of CATV 95 <catv95republic@proton.me>
 */

#ifndef _RC95BCD_WALK_H_
#define _RC95BCD_WALK_H_
#include "rc95ldrpolicy.h"
#ifdef __cplusplus
extern "C" {
#endif

#define RC95BCD_BOOTMGR_GUID "{9dea862c-5cdd-4e70-acc1-f32b344d4795}"
#define RC95BCD_BOOTMGR_DEFAULT_ELEMENT 0x23000003u
#define RC95BCD_BOOTMGR_DISPLAY_ORDER_ELEMENT 0x24000001u
#define RC95BCD_LIBRARY_APPLICATION_DEVICE 0x11000001u
#define RC95BCD_LIBRARY_APPLICATION_PATH 0x12000002u
/* BcdLibraryString_LoadOptionsString (the BCD load-options string). */
#define RC95BCD_LIBRARY_LOAD_OPTIONS_STRING 0x12000030u
#define RC95BCD_OSLOADER_OS_DEVICE 0x21000001u
#define RC95BCD_OSLOADER_SYSTEM_ROOT 0x22000002u
/* BcdOSLoaderBoolean_WinPEMode (winpe): maps to the NT MININT option. */
#define RC95BCD_OSLOADER_WINPE_MODE 0x26000022u
#define RC95BCD_OSLOADER_GRAPHICS_MODE_DISABLED 0x26000046u
/* BcdOSLoaderBoolean_VerboseObjectLoadMode: the element bcdedit exposes as
 * "sos". Selects verbose (SOS) boot output; absent defaults to disabled. */
#define RC95BCD_OSLOADER_SOS_BOOT 0x26000091u

/* Walks Boot Manager Default/DisplayOrder and projects Windows-loader objects
 * into bounded policy candidates. Device payloads, decoded RAMDISK targets
 * and loader paths are owned by each candidate (not by the input hive). */
RC95LDR_STATUS Rc95BcdCollectWindowsBootCandidates(
    const RC95BCD_HIVE *Hive,
    RC95LDR_BCD_BOOT_CANDIDATE *Candidates,
    size_t CandidateCapacity,
    size_t *CandidateCount);

#ifdef __cplusplus
}
#endif
#endif
