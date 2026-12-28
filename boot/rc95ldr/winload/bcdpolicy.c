/*
 * PROJECT:    RC95-OS loader
 * LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:    BCD boot candidate admission and selection
 * COPYRIGHT:  Copyright 1997-2028 Republic of CATV 95 <catv95republic@proton.me>
 */

#include "rc95ldrpolicy.h"
#include "rc95ldrwinload.h"
#include "rc95ldrkernelswitches.h"
#include "rc95bcdwalk.h"
#include <stddef.h>
#include <string.h>

static RC95LDR_STATUS
Rc95LdrValidateCandidatePaths(const RC95LDR_BCD_BOOT_CANDIDATE *Candidate)
{
    if (Candidate->ElementCount > RC95LDR_MAX_BCD_ELEMENTS ||
        Candidate->SystemRootCharacters == 0 ||
        Candidate->SystemRootCharacters >= RC95LDR_MAX_SYSTEM_ROOT_CHARS ||
        Candidate->SystemRootUtf16 == NULL ||
        Candidate->SystemRootUtf16[0] != '\\' ||
        Candidate->SystemRootUtf16[Candidate->SystemRootCharacters] != 0 ||
        Candidate->LoaderPathCharacters == 0 ||
        Candidate->LoaderPathCharacters >= RC95LDR_MAX_SYSTEM_ROOT_CHARS ||
        Candidate->LoaderPathUtf16 == NULL ||
        Candidate->LoaderPathUtf16[0] != '\\' ||
        Candidate->LoaderPathUtf16[Candidate->LoaderPathCharacters] != 0 ||
        Candidate->BootOptionsCharacters >= RC95LDR_MAX_BCD_STRING_CHARS ||
        Candidate->BootOptionsStorage[Candidate->BootOptionsCharacters] != 0)
        return Rc95LdrCorruptData;

    /* The selected BCD object is the sole source of all loader policy data.
       Copy options into the resolved installation so no later caller needs
       to consult a different/default candidate or retain the hive image. */
    {
        uint32_t OptionIndex;
        for (OptionIndex = 0;
             OptionIndex < Candidate->BootOptionsCharacters;
             ++OptionIndex)
        {
            if (Candidate->BootOptionsStorage[OptionIndex] == 0)
                return Rc95LdrCorruptData;
        }
    }

    return Rc95LdrSuccess;
}

static RC95LDR_STATUS
Rc95LdrCopyCandidatePolicy(const RC95LDR_BCD_BOOT_CANDIDATE *Candidate,
                          RC95LDR_WINDOWS_INSTALLATION *Result)
{
    RC95LDR_STATUS Status;
    Result->BootEntryId = Candidate->ObjectId;
    Result->LoaderPathCharacters = Candidate->LoaderPathCharacters;
    memcpy(Result->LoaderPathUtf16, Candidate->LoaderPathUtf16,
        Candidate->LoaderPathCharacters * sizeof(uint16_t));
    Result->LoaderPathUtf16[Candidate->LoaderPathCharacters] = 0;
    Result->SystemRootCharacters = Candidate->SystemRootCharacters;
    memcpy(Result->SystemRootUtf16, Candidate->SystemRootUtf16,
        Candidate->SystemRootCharacters * sizeof(uint16_t));
    Result->SystemRootUtf16[Candidate->SystemRootCharacters] = 0;
    Result->BootOptionsCharacters = Candidate->BootOptionsCharacters;
    memcpy(Result->BootOptionsUtf16, Candidate->BootOptionsStorage,
        (Candidate->BootOptionsCharacters + 1u) * sizeof(uint16_t));
    Result->GraphicsModeDisabled = Candidate->GraphicsModeDisabled;
    Result->SosBoot = Candidate->SosBoot;
    /* Typed elements of this exact object become kernel switches; a
       malformed mapped element makes the candidate unusable (fail closed). */
    Status = Rc95LdrMapBcdKernelSwitches(Candidate->Elements,
        Candidate->ElementCount, Result->KernelSwitches,
        sizeof(Result->KernelSwitches));
    if (Status != Rc95LdrSuccess) return Status;
    return Rc95LdrSuccess;
}

/* Check RAMDISK admission without creating a mounted-Windows installation.
 * The backing partition stores the archive, not the virtual system root. */
static RC95LDR_STATUS
Rc95LdrResolveRamdiskCandidate(
    const RC95LDR_PARTITION_INFO *Partitions,
    size_t PartitionCount,
    const RC95LDR_BCD_BOOT_CANDIDATE *Candidate,
    RC95BCD_RAMDISK_DEVICE *OsTarget, RC95BCD_RAMDISK_DEVICE *BootTarget,
    size_t *OsPartitionIndex, size_t *BootPartitionIndex)
{
    RC95BCD_RAMDISK_DEVICE Os, Boot;
    RC95BCD_PARTITION_DEVICE BootPartition;
    size_t BootIndex, OsIndex;
    RC95LDR_STATUS Status;
    char Switches[RC95LDR_MAX_KERNEL_SWITCH_CHARS];

    if (!Candidate->DeviceElement || !Candidate->OsDeviceElement ||
        !Candidate->IsWindowsLoader || !Candidate->IsEnabled)
        return Rc95LdrNotFound;
    if (Candidate->GraphicsModeDisabled > 1u || Candidate->SosBoot > 1u)
        return Rc95LdrCorruptData;
    if (Candidate->OsDeviceElement->DeviceType != RC95BCD_DEVICE_TYPE_RAMDISK)
        return Rc95LdrUnsupported;

    Status = Rc95BcdDecodeRamdiskDevice(Candidate->OsDeviceElement, &Os);
    if (Status != Rc95LdrSuccess) return Status;
    Status = Rc95LdrResolvePartition(Partitions, PartitionCount,
        &Os.BackingPartition.Identity, Rc95LdrFsUnknown, &OsIndex);
    if (Status != Rc95LdrSuccess) return Status;
    if (Partitions[OsIndex].FileSystem != Rc95LdrFsFat32 &&
        Partitions[OsIndex].FileSystem != Rc95LdrFsNtfs)
        return Rc95LdrUnsupported;

    if (Candidate->DeviceElement->DeviceType == RC95BCD_DEVICE_TYPE_RAMDISK)
    {
        Status = Rc95BcdDecodeRamdiskDevice(Candidate->DeviceElement, &Boot);
        if (Status != Rc95LdrSuccess) return Status;
        Status = Rc95LdrResolvePartition(Partitions, PartitionCount,
            &Boot.BackingPartition.Identity, Rc95LdrFsUnknown, &BootIndex);
        if (Status != Rc95LdrSuccess) return Status;
        /* A single native WIM target cannot satisfy conflicting descriptors.
         * Compare exact decoded paths and options (no case-folding guesses). */
        if (BootIndex != OsIndex ||
            memcmp(&Boot.OptionsObject, &Os.OptionsObject, sizeof(Os.OptionsObject)) != 0 ||
            Boot.WimPathCharacters != Os.WimPathCharacters ||
            memcmp(Boot.WimPath, Os.WimPath,
                   (Os.WimPathCharacters + 1u) * sizeof(uint16_t)) != 0)
            return Rc95LdrUnsupported;
    }
    else
    {
        Status = Rc95BcdDecodePartitionDevice(Candidate->DeviceElement, &BootPartition);
        if (Status != Rc95LdrSuccess) return Status;
        Status = Rc95LdrResolvePartition(Partitions, PartitionCount,
            &BootPartition.Identity, Rc95LdrFsUnknown, &BootIndex);
        if (Status != Rc95LdrSuccess) return Status;
    }

    Status = Rc95LdrValidateCandidatePaths(Candidate);
    if (Status != Rc95LdrSuccess) return Status;
    Status = Rc95LdrMapBcdKernelSwitches(Candidate->Elements,
        Candidate->ElementCount, Switches, sizeof(Switches));
    if (Status != Rc95LdrSuccess) return Status;

    *OsTarget = Os;
    *OsPartitionIndex = OsIndex;
    *BootPartitionIndex = BootIndex;
    if (Candidate->DeviceElement->DeviceType == RC95BCD_DEVICE_TYPE_RAMDISK)
        *BootTarget = Boot;
    else
        memset(BootTarget, 0, sizeof(*BootTarget));
    return Rc95LdrSuccess;
}

static RC95LDR_STATUS
Rc95LdrRetainRamdiskCandidate(const RC95LDR_PARTITION_INFO *Partitions,
    size_t PartitionCount, RC95LDR_BCD_BOOT_CANDIDATE *Candidate)
{
    size_t OsIndex, BootIndex;
    RC95LDR_STATUS Status = Rc95LdrResolveRamdiskCandidate(Partitions,
        PartitionCount, Candidate, &Candidate->RamdiskOsDevice,
        &Candidate->RamdiskDevice, &OsIndex, &BootIndex);
    if (Status == Rc95LdrSuccess) {
        Candidate->HasRamdiskOsDevice = 1u;
        Candidate->HasRamdiskDevice =
            Candidate->DeviceElement->DeviceType == RC95BCD_DEVICE_TYPE_RAMDISK;
    }
    return Status;
}

static RC95LDR_STATUS
Rc95LdrResolveCandidate(
    const RC95LDR_PARTITION_INFO *Partitions,
    size_t PartitionCount,
    const RC95LDR_BCD_BOOT_CANDIDATE *Candidate,
    RC95LDR_WINDOWS_INSTALLATION *Result)
{
    RC95BCD_PARTITION_DEVICE BootDevice, OsDevice;
    size_t BootIndex, OsIndex;
    RC95LDR_STATUS Status;

    if (!Candidate->DeviceElement || !Candidate->OsDeviceElement ||
        !Candidate->IsWindowsLoader || !Candidate->IsEnabled)
        return Rc95LdrNotFound;
    if (Candidate->GraphicsModeDisabled > 1u || Candidate->SosBoot > 1u)
        return Rc95LdrCorruptData;

    /* Do not expose a RAMDISK backing partition as an installed OS. */
    if (Candidate->DeviceElement->DeviceType == RC95BCD_DEVICE_TYPE_RAMDISK ||
        Candidate->OsDeviceElement->DeviceType == RC95BCD_DEVICE_TYPE_RAMDISK)
        return Rc95LdrUnsupported;
    Status = Rc95BcdDecodePartitionDevice(Candidate->DeviceElement, &BootDevice);
    if (Status != Rc95LdrSuccess) return Status;
    Status = Rc95BcdDecodePartitionDevice(Candidate->OsDeviceElement, &OsDevice);
    if (Status != Rc95LdrSuccess) return Status;

    /* BCD device identifies the loader/boot-files volume and can legitimately
     * be the ESP; only osdevice is required to be the Windows NTFS volume. */
    Status = Rc95LdrResolvePartition(Partitions, PartitionCount,
        &BootDevice.Identity, Rc95LdrFsUnknown, &BootIndex);
    if (Status != Rc95LdrSuccess) return Status;
    Status = Rc95LdrResolvePartition(Partitions, PartitionCount,
        &OsDevice.Identity, Rc95LdrFsUnknown, &OsIndex);
    if (Status != Rc95LdrSuccess) return Status;
    /* Preserve a Btrfs osdevice as an explicit candidate. UEFI binds the
       native read-only VENEER provider; firmware paths without that provider
       must stop with Unsupported rather than substitute another partition. */
    if (Partitions[OsIndex].FileSystem != Rc95LdrFsNtfs &&
        Partitions[OsIndex].FileSystem != Rc95LdrFsBtrfs)
        return Rc95LdrUnsupported;

    Status = Rc95LdrValidateCandidatePaths(Candidate);
    if (Status != Rc95LdrSuccess) return Status;

    memset(Result, 0, sizeof(*Result));
    Result->PartitionIndex = BootIndex;
    Result->OsPartitionIndex = OsIndex;
    Result->BootPartition = Partitions[BootIndex];
    Result->OsPartition = Partitions[OsIndex];
    return Rc95LdrCopyCandidatePolicy(Candidate, Result);
}


RC95LDR_STATUS
Rc95LdrResolveWindowsBootCandidate(
    const RC95LDR_PARTITION_INFO *Partitions,
    size_t PartitionCount,
    const RC95LDR_BCD_BOOT_CANDIDATE *Candidate,
    RC95LDR_WINDOWS_INSTALLATION *Installation)
{
    if ((!Partitions && PartitionCount) || !Candidate || !Installation)
        return Rc95LdrInvalidParameter;
    memset(Installation, 0, sizeof(*Installation));
    return Rc95LdrResolveCandidate(Partitions, PartitionCount,
                                   Candidate, Installation);
}


/* Convert a bounded, rooted UTF-16 path without changing its identity.
 * The providers take an ASCII path relative to their mounted volume. */
RC95LDR_STATUS
Rc95LdrBcdFilePath(const uint16_t *Path, uint32_t Characters,
                  char *Output, size_t Capacity)
{
    uint32_t Index, Component = 1u;
    if (!Output || !Capacity || !Path)
        return Rc95LdrInvalidParameter;
    Output[0] = 0;
    if (Characters < 2u || Characters >= RC95BCD_RAMDISK_MAX_PATH_CHARS ||
        Path[0] != '\\' || Path[Characters] != 0)
        return Rc95LdrCorruptData;
    if (Capacity < Characters)
        return Rc95LdrBufferTooSmall;
    for (Index = 1u; Index < Characters; ++Index) {
        uint16_t Ch = Path[Index];
        if (Ch > 0x7fu) return Rc95LdrUnsupported;
        if (Ch < 0x20u || Ch == '/' || Ch == ':' || Ch == '*' || Ch == '?' ||
            Ch == '"' || Ch == '<' || Ch == '>' || Ch == '|')
            return Rc95LdrCorruptData;
        if (Ch == '\\') {
            if (Index == Component || Path[Index-1u] == '.' || Path[Index-1u] == ' ')
                return Rc95LdrCorruptData;
            Component = Index + 1u;
        }
    }
    if (Characters == Component || Path[Characters-1u] == '.' ||
        Path[Characters-1u] == ' ')
        return Rc95LdrCorruptData;
    for (Index = 1u; Index < Characters; ++Index)
        Output[Index-1u] = (char)Path[Index];
    Output[Characters-1u] = 0;
    return Rc95LdrSuccess;
}

static void
Rc95LdrFormatGuid(const RC95BCD_GUID *Guid, char Text[39])
{
    static const char Hex[] = "0123456789abcdef";
    uint8_t Bytes[16];
    unsigned Index, Pos = 0;
    Bytes[0]=(uint8_t)(Guid->Data1>>24); Bytes[1]=(uint8_t)(Guid->Data1>>16);
    Bytes[2]=(uint8_t)(Guid->Data1>>8); Bytes[3]=(uint8_t)Guid->Data1;
    Bytes[4]=(uint8_t)(Guid->Data2>>8); Bytes[5]=(uint8_t)Guid->Data2;
    Bytes[6]=(uint8_t)(Guid->Data3>>8); Bytes[7]=(uint8_t)Guid->Data3;
    memcpy(Bytes+8, Guid->Data4, 8);
    Text[Pos++]='{';
    for (Index=0; Index<16u; ++Index) {
        if (Index==4u || Index==6u || Index==8u || Index==10u) Text[Pos++]='-';
        Text[Pos++]=Hex[Bytes[Index]>>4]; Text[Pos++]=Hex[Bytes[Index]&15u];
    }
    Text[Pos++]='}'; Text[Pos]=0;
}

#define RC95BCD_RAMDISK_SDI_DEVICE 0x31000003u
#define RC95BCD_RAMDISK_SDI_PATH   0x32000004u

RC95LDR_STATUS
Rc95LdrResolveBcdBootTarget(const RC95BCD_HIVE *Hive,
    const RC95LDR_PARTITION_INFO *Partitions, size_t PartitionCount,
    const RC95LDR_BCD_BOOT_CANDIDATE *Candidate,
    RC95LDR_WINDOWS_INSTALLATION *Installation)
{
    RC95BCD_RAMDISK_DEVICE Os, Boot;
    RC95BCD_PARTITION_DEVICE Sdi;
    RC95BCD_VALUE Value;
    RC95BCD_ELEMENT_VIEW View;
    char Path[RC95BCD_RAMDISK_MAX_PATH_CHARS], Guid[39];
    uint16_t SdiPath[RC95BCD_RAMDISK_MAX_PATH_CHARS];
    size_t OsIndex, BootIndex, SdiIndex;
    uint32_t Cell, Index, SdiChars;
    RC95LDR_STATUS Status;

    if ((!Partitions && PartitionCount) || !Candidate || !Installation)
        return Rc95LdrInvalidParameter;
    memset(Installation, 0, sizeof(*Installation));
    if (!Candidate->OsDeviceElement ||
        Candidate->OsDeviceElement->DeviceType != RC95BCD_DEVICE_TYPE_RAMDISK)
        return Rc95LdrResolveCandidate(Partitions, PartitionCount, Candidate, Installation);
    if (!Hive) return Rc95LdrInvalidParameter;

    Status = Rc95LdrResolveRamdiskCandidate(Partitions, PartitionCount,
        Candidate, &Os, &Boot, &OsIndex, &BootIndex);
    if (Status != Rc95LdrSuccess) return Status;
    Status = Rc95LdrBcdFilePath(Os.WimPath, Os.WimPathCharacters, Path, sizeof(Path));
    if (Status != Rc95LdrSuccess) return Status;

    /* The GUID is taken only from the typed descriptor, never from loadoptions
       or another loader object; SDI may reside on a third physical volume. */
    Rc95LdrFormatGuid(&Os.OptionsObject, Guid);
    Status = Rc95BcdFindObject(Hive, Guid, &Cell);
    if (Status != Rc95LdrSuccess) return Status;
    Status = Rc95BcdFindElement(Hive, Cell, RC95BCD_RAMDISK_SDI_DEVICE, &Value);
    if (Status != Rc95LdrSuccess) return Status;
    if (Value.Type != 3u) return Rc95LdrCorruptData;
    Status = Rc95BcdDecodeElement(RC95BCD_RAMDISK_SDI_DEVICE, &Value, &View);
    if (Status != Rc95LdrSuccess) return Status;
    if (View.AdditionalOptions) return Rc95LdrUnsupported;
    Status = Rc95BcdDecodePartitionDevice(&View, &Sdi);
    if (Status != Rc95LdrSuccess) return Status;
    Status = Rc95LdrResolvePartition(Partitions, PartitionCount,
        &Sdi.Identity, Rc95LdrFsUnknown, &SdiIndex);
    if (Status != Rc95LdrSuccess) return Status;
    if (Partitions[SdiIndex].FileSystem != Rc95LdrFsFat32 &&
        Partitions[SdiIndex].FileSystem != Rc95LdrFsNtfs)
        return Rc95LdrUnsupported;

    Status = Rc95BcdFindElement(Hive, Cell, RC95BCD_RAMDISK_SDI_PATH, &Value);
    if (Status != Rc95LdrSuccess) return Status;
    if (Value.Type != 3u) return Rc95LdrCorruptData;
    Status = Rc95BcdDecodeElement(RC95BCD_RAMDISK_SDI_PATH, &Value, &View);
    if (Status != Rc95LdrSuccess) return Status;
    SdiChars = View.StringCharacters;
    if (View.Kind != Rc95BcdElementString || SdiChars >= RC95BCD_RAMDISK_MAX_PATH_CHARS ||
        Value.Length != (SdiChars+1u)*2u)
        return Rc95LdrCorruptData;
    for (Index=0; Index<=SdiChars; ++Index)
        SdiPath[Index] = Rc95LdrReadU16(View.StringData + Index*2u);
    Status = Rc95LdrBcdFilePath(SdiPath, SdiChars, Path, sizeof(Path));
    if (Status != Rc95LdrSuccess) return Status;

    Status = Rc95LdrCopyCandidatePolicy(Candidate, Installation);
    if (Status != Rc95LdrSuccess) {
        memset(Installation, 0, sizeof(*Installation));
        return Status;
    }
    Installation->OsPartitionIndex = (size_t)-1;
    Installation->PartitionIndex = (size_t)-1;
    if (Candidate->DeviceElement->DeviceType == RC95BCD_DEVICE_TYPE_PARTITION) {
        Installation->PartitionIndex = BootIndex;
        Installation->BootPartition = Partitions[BootIndex];
    }
    Installation->WimSourcePartitionIndex = OsIndex;
    Installation->WimSourcePartition = Partitions[OsIndex];
    Installation->WimTarget = Os;
    Installation->RamdiskSdiPartitionIndex = SdiIndex;
    Installation->RamdiskSdiPartition = Partitions[SdiIndex];
    memcpy(Installation->RamdiskSdiPathUtf16, SdiPath, (SdiChars+1u)*sizeof(uint16_t));
    Installation->RamdiskSdiPathCharacters = SdiChars;
    memcpy(Installation->RamdiskOptionsGuid, Guid, sizeof(Guid));
    Installation->RamdiskOptionsObjectCell = Cell;
    Installation->HasRamdiskOptions = Installation->HasRamdiskSdi = 1u;
    Installation->HasWimSource = 1u;
    return Rc95LdrSuccess;
}

/* Candidate compaction must also relocate pointers into the embedded
 * device payload arrays. Borrowed views used by policy-only callers stay
 * borrowed. Compare the original owned payload address before rebasing. */
static void
Rc95LdrRebaseMovedDevice(
    RC95LDR_BCD_BOOT_CANDIDATE *Destination,
    const RC95LDR_BCD_BOOT_CANDIDATE *Source,
    uint32_t ElementId,
    const RC95BCD_ELEMENT_VIEW *OldView,
    const RC95BCD_ELEMENT_VIEW *OldStorage,
    RC95BCD_ELEMENT_VIEW *NewStorage,
    const RC95BCD_ELEMENT_VIEW **NewView)
{
    uint32_t Index;

    if (OldView != OldStorage)
        return;
    *NewView = NewStorage;
    if (Source->ElementCount > RC95LDR_MAX_BCD_ELEMENTS ||
        Source->ElementPayloadBytes > RC95LDR_MAX_BCD_PAYLOAD_BYTES)
        return;
    for (Index = 0; Index < Source->ElementCount; ++Index)
    {
        const RC95LDR_BCD_CANDIDATE_ELEMENT *Element = &Source->Elements[Index];
        if (Element->ElementId == ElementId &&
            Element->PayloadOffset <= Source->ElementPayloadBytes &&
            Element->PayloadLength >= 8u &&
            Element->PayloadLength <= Source->ElementPayloadBytes - Element->PayloadOffset &&
            OldStorage->Data == Source->ElementPayloadStorage + Element->PayloadOffset)
        {
            NewStorage->Data = Destination->ElementPayloadStorage + Element->PayloadOffset;
            NewStorage->DeviceData = NewStorage->Data + 8u;
            return;
        }
    }
}

RC95LDR_STATUS
Rc95LdrFilterWindowsBootCandidates(
    const RC95LDR_PARTITION_INFO *Partitions,
    size_t PartitionCount,
    RC95LDR_BCD_BOOT_CANDIDATE *Candidates,
    size_t *CandidateCount)
{
    size_t ReadIndex, WriteIndex = 0, OriginalCount;
    if ((!Partitions && PartitionCount) || !Candidates || !CandidateCount)
        return Rc95LdrInvalidParameter;
    OriginalCount = *CandidateCount;
    for (ReadIndex = 0; ReadIndex < OriginalCount; ++ReadIndex)
    {
        RC95LDR_WINDOWS_INSTALLATION Trial;
        RC95LDR_BCD_BOOT_CANDIDATE *Source = &Candidates[ReadIndex];
        RC95LDR_STATUS Status;

        if (Source->DeviceElement && Source->OsDeviceElement &&
            (Source->DeviceElement->DeviceType == RC95BCD_DEVICE_TYPE_RAMDISK ||
             Source->OsDeviceElement->DeviceType == RC95BCD_DEVICE_TYPE_RAMDISK))
            Status = Rc95LdrRetainRamdiskCandidate(Partitions, PartitionCount, Source);
        else
            Status = Rc95LdrResolveCandidate(Partitions, PartitionCount, Source, &Trial);
        if (Status == Rc95LdrNotFound || Status == Rc95LdrUnsupported ||
            Status == Rc95LdrCorruptData || Status == Rc95LdrOutOfBounds)
            continue;
        if (Status != Rc95LdrSuccess)
            return Status;
        if (WriteIndex != ReadIndex)
        {
            RC95LDR_BCD_BOOT_CANDIDATE *Destination = &Candidates[WriteIndex];
            *Destination = *Source;
            Rc95LdrRebaseMovedDevice(Destination, Source, RC95BCD_LIBRARY_APPLICATION_DEVICE,
                Source->DeviceElement, &Source->DeviceElementStorage,
                &Destination->DeviceElementStorage, &Destination->DeviceElement);
            Rc95LdrRebaseMovedDevice(Destination, Source, RC95BCD_OSLOADER_OS_DEVICE,
                Source->OsDeviceElement, &Source->OsDeviceElementStorage,
                &Destination->OsDeviceElementStorage, &Destination->OsDeviceElement);
            if (Source->LoaderPathUtf16 == Source->LoaderPathStorage)
                Destination->LoaderPathUtf16 = Destination->LoaderPathStorage;
            if (Source->SystemRootUtf16 == Source->SystemRootStorage)
                Destination->SystemRootUtf16 = Destination->SystemRootStorage;
        }
        ++WriteIndex;
    }
    *CandidateCount = WriteIndex;
    return WriteIndex ? Rc95LdrSuccess : Rc95LdrNotFound;
}

static RC95LDR_STATUS
Rc95LdrSelectBootTargetInternal(const RC95BCD_HIVE *Hive,
    const RC95LDR_PARTITION_INFO *Partitions,
    size_t PartitionCount,
    const RC95LDR_BCD_BOOT_CANDIDATE *Candidates,
    size_t CandidateCount,
    RC95LDR_WINDOWS_INSTALLATION *Installation)
{
    size_t Index, Pass, Best;
    RC95LDR_STATUS Status;

    if ((!Partitions && PartitionCount) || (!Candidates && CandidateCount) ||
        !Installation)
        return Rc95LdrInvalidParameter;
    memset(Installation, 0, sizeof(*Installation));

    /* Pass 0: valid default. Pass 1: lowest display-order enabled Windows
     * entry. Invalid defaults do not prevent trying another valid entry. */
    for (Pass = 0; Pass != 2; ++Pass)
    {
        Best = (size_t)-1;
        for (Index = 0; Index < CandidateCount; ++Index)
        {
            const RC95LDR_BCD_BOOT_CANDIDATE *Candidate = &Candidates[Index];
            RC95LDR_WINDOWS_INSTALLATION Trial;
            if (!Candidate->IsWindowsLoader || !Candidate->IsEnabled ||
                (Pass == 0 && !Candidate->IsDefault) ||
                (Pass == 1 && Candidate->IsDefault))
                continue;
            if (Best != (size_t)-1 &&
                Candidate->DisplayOrder >= Candidates[Best].DisplayOrder)
                continue;
            if (Hive)
                Status = Rc95LdrResolveBcdBootTarget(Hive, Partitions,
                    PartitionCount, Candidate, &Trial);
            else
                Status = Rc95LdrResolveCandidate(Partitions, PartitionCount,
                    Candidate, &Trial);
            if (Status == Rc95LdrSuccess)
            {
                Best = Index;
                *Installation = Trial;
            }
            else if (Status != Rc95LdrNotFound && Status != Rc95LdrUnsupported &&
                     Status != Rc95LdrCorruptData && Status != Rc95LdrOutOfBounds)
                return Status;
        }
        if (Best != (size_t)-1)
            return Rc95LdrSuccess;
    }
    return Rc95LdrNotFound;
}

RC95LDR_STATUS
Rc95LdrSelectWindowsInstallation(const RC95LDR_PARTITION_INFO *Partitions,
    size_t PartitionCount, const RC95LDR_BCD_BOOT_CANDIDATE *Candidates,
    size_t CandidateCount, RC95LDR_WINDOWS_INSTALLATION *Installation)
{
    return Rc95LdrSelectBootTargetInternal(NULL, Partitions, PartitionCount,
        Candidates, CandidateCount, Installation);
}

RC95LDR_STATUS
Rc95LdrSelectBcdBootTarget(const RC95BCD_HIVE *Hive,
    const RC95LDR_PARTITION_INFO *Partitions, size_t PartitionCount,
    const RC95LDR_BCD_BOOT_CANDIDATE *Candidates, size_t CandidateCount,
    RC95LDR_WINDOWS_INSTALLATION *Installation)
{
    if (!Hive) return Rc95LdrInvalidParameter;
    return Rc95LdrSelectBootTargetInternal(Hive, Partitions, PartitionCount,
        Candidates, CandidateCount, Installation);
}

/* Compare complete ASCII option keys, not substrings such as NOSOS. */
static int Rc95LdrPresentationSwitch(const char *Options)
{
    while (*Options) {
        const char *Start;
        size_t Length, Index;
        char Key[10];
        while (*Options == ' ' || *Options == '\t') ++Options;
        if (*Options == '/' || *Options == '-') ++Options;
        Start = Options;
        while (*Options && *Options != ' ' && *Options != '\t') ++Options;
        Length = 0;
        while (Start + Length < Options && Start[Length] != '=' &&
               Start[Length] != ':') ++Length;
        if (Length >= sizeof(Key)) continue;
        for (Index = 0; Index < Length; ++Index) {
            char Ch = Start[Index];
            Key[Index] = Ch >= 'a' && Ch <= 'z' ? (char)(Ch - 'a' + 'A') : Ch;
        }
        Key[Length] = 0;
        if (!strcmp(Key, "NOGUIBOOT") || !strcmp(Key, "SOS")) return 1;
    }
    return 0;
}

RC95LDR_STATUS
Rc95LdrApplyInstallationGraphicsPolicy(
    const RC95LDR_WINDOWS_INSTALLATION *Installation,
    RC95LDR_WINLOAD_REQUEST *Request)
{
    if (!Installation || !Request ||
        Installation->GraphicsModeDisabled > 1u)
        return Rc95LdrInvalidParameter;
    if (Request->StructureSize <
        offsetof(RC95LDR_WINLOAD_REQUEST, GraphicsModePolicyValid) +
        sizeof(Request->GraphicsModePolicyValid))
        return Rc95LdrBufferTooSmall;
    Request->GraphicsModeDisabled = Installation->GraphicsModeDisabled;
    Request->GraphicsModePolicyValid = 1u;
    if (Request->StructureSize >=
        offsetof(RC95LDR_WINLOAD_REQUEST, BootPresentationDisabled) +
        sizeof(Request->BootPresentationDisabled)) {
        char Options[RC95LDR_MAX_BCD_STRING_CHARS + RC95LDR_MAX_KERNEL_SWITCH_CHARS + 2u];
        RC95LDR_STATUS Status = Rc95LdrBuildKernelLoadOptions(Installation,
            Options, sizeof(Options));
        /* Malformed options are diagnosed by native preparation, not here.
         * Fail closed for optional presentation if their policy is unknown. */
        Request->BootPresentationDisabled = Installation->SosBoot != 0 ||
            Status != Rc95LdrSuccess || Rc95LdrPresentationSwitch(Options);
    }
    return Rc95LdrSuccess;
}

/*
 * A resource-only bootres.dll is admitted only for RC95-OS and only when the
 * selected BCD object explicitly supplied an enabled-graphics policy. An
 * absent/invalid policy is fail-closed for optional graphics resources.
 */
int
Rc95LdrShouldLoadBootResource(uint32_t OsFamily,
                              uint32_t GraphicsModePolicyValid,
                              uint32_t GraphicsModeDisabled)
{
    return OsFamily == Rc95LdrOsRc95 &&
           GraphicsModePolicyValid == 1u &&
           GraphicsModeDisabled == 0u;
}
