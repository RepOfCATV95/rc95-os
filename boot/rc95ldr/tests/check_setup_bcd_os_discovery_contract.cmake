# Guard Setup's native BCD-to-installation discovery bridge.
# These are source contracts; runtime disk fixtures and live GPT volume
# association remain separate qualification work.
if(NOT DEFINED SOURCE_ROOT OR NOT IS_DIRECTORY "${SOURCE_ROOT}")
    message(FATAL_ERROR "SOURCE_ROOT must name the repository root")
endif()

set(_source "${SOURCE_ROOT}/base/setup/lib/utils/osdetect.c")
if(NOT EXISTS "${_source}")
    message(FATAL_ERROR "Setup OS discovery source is missing: ${_source}")
endif()
file(READ "${_source}" _contents)

foreach(_needle IN ITEMS
        "#include \"rc95bcddevice.h\""
        "if (Type == BootMgr)"
        "EnumerateBcdInstallation(Data, BootEntry)"
        "BCD_NTOS_OPTIONS_SIGNATURE"
        "Rc95BcdDecodePartitionDevice"
        "DeviceElement.DeviceType = Rc95LdrReadU32(Options->OsDevice)"
        "DeviceElement.AdditionalOptions != 0"
        "IsSafeBcdSystemRoot(Options->SystemRoot)"
        "Device.Encoding == Rc95BcdPartitionMbr"
        "Device.Encoding == Rc95BcdPartitionGpt"
        "FindBcdGptPartition(Data->PartList, &Device.Identity)"
        "Disk->DiskStyle != PARTITION_STYLE_GPT"
        "!Disk->GptDiskIdValid"
        "Identity->GptDiskGuid"
        "Part->GptPartitionId"
        "Identity->GptUniqueGuid"
        "if (Match != NULL)"
        "return (Match && Match->Volume) ? Match : NULL"
        "Identity->MbrDiskSignature"
        "Identity->MbrPartitionOffsetBytes"
        "Disk->LayoutBuffer->Signature"
        "Part->StartSector.QuadPart * Disk->BytesPerSector"
        "Options->SystemRoot"
        "NtOsInstall->Volume = PartEntry->Volume"
        "SystemRootArcPath && *SystemRootArcPath")
    string(FIND "${_contents}" "${_needle}" _found)
    if(_found EQUAL -1)
        message(FATAL_ERROR "Native BCD OS discovery is missing: ${_needle}")
    endif()
endforeach()

message(STATUS "Setup native BCD OS-discovery source contract: complete")

set(_partlist_h "${SOURCE_ROOT}/base/setup/lib/utils/partlist.h")
set(_partlist_c "${SOURCE_ROOT}/base/setup/lib/utils/partlist.c")
foreach(_file IN ITEMS "${_partlist_h}" "${_partlist_c}")
    if(NOT EXISTS "${_file}")
        message(FATAL_ERROR "Setup partition inventory source is missing: ${_file}")
    endif()
endforeach()
file(READ "${_partlist_h}" _partlist_header)
file(READ "${_partlist_c}" _partlist_source)

foreach(_needle IN ITEMS
        "PDRIVE_LAYOUT_INFORMATION_EX LayoutBufferEx"
        "GUID GptDiskId"
        "BOOLEAN GptDiskIdValid"
        "GUID GptPartitionType"
        "GUID GptPartitionId"
        "BOOLEAN IsGptPartition"
        "LIST_ENTRY GptPartListHead")
    string(FIND "${_partlist_header}" "${_needle}" _found)
    if(_found EQUAL -1)
        message(FATAL_ERROR "Disk entries do not retain extended layouts: ${_needle}")
    endif()
endforeach()

foreach(_needle IN ITEMS
        "IOCTL_DISK_GET_DRIVE_LAYOUT_EX"
        "DiskEntry->LayoutBufferEx"
        "DiskEntry->LayoutBufferEx->PartitionStyle != PARTITION_STYLE_GPT"
        "DiskEntry->LayoutBufferEx->PartitionCount"
        "DiskEntry->LayoutBufferEx->Gpt.DiskId"
        "RtlCompareMemory(&DiskEntry->GptDiskId"
        "&GptZeroGuid"
        "DiskEntry->GptDiskIdValid"
        "AddGptPartitionsToDisk(DiskEntry)"
        "PartitionInfo->Gpt.PartitionType"
        "PartitionInfo->Gpt.PartitionId"
        "PartEntry->GptPartitionType"
        "PartEntry->GptPartitionId"
        "OtherInfo->PartitionNumber == PartitionInfo->PartitionNumber"
        "InsertTailList(&DiskEntry->GptPartListHead"
        "RtlFreeHeap(ProcessHeap, 0, DiskEntry->LayoutBufferEx)"
        "if (DiskEntry->LayoutBuffer &&"
        "PartEntry->IsGptPartition"
        "DiskEntry->DiskStyle == PARTITION_STYLE_GPT"
        "return STATUS_NOT_SUPPORTED"
        "DiskEntry->DiskStyle != PARTITION_STYLE_MBR"
        "return ERROR_WARN_PARTITION"
        "PartEntry->IsGptPartition"
        "!PartEntry->DiskEntry->LayoutBuffer"
        "DiskEntry->GptPartListHead")
    string(FIND "${_partlist_source}" "${_needle}" _found)
    if(_found EQUAL -1)
        message(FATAL_ERROR "GPT extended-layout retention is incomplete: ${_needle}")
    endif()
endforeach()

foreach(_needle IN ITEMS
        "GptSystemPartitionGuid"
        "GptBasicDataPartitionGuid"
        "GptRecoveryPartitionGuid"
        "AssociateGptPartitionVolume(DiskEntry, PartEntry)"
        "InitVolumeDeviceName(Volume, NULL)"
        "RtlEqualUnicodeString(&VolumeName, &ExistingName, TRUE)"
        "PartEntry->Volume = Volume"
        "MountVolume(&Volume->Info, PARTITION_ENTRY_UNUSED)"
        "Assign drive letters to mountable GPT partitions")
    string(FIND "${_partlist_source}" "${_needle}" _found)
    if(_found EQUAL -1)
        message(FATAL_ERROR "GPT partition volume association is incomplete: ${_needle}")
    endif()
endforeach()

message(STATUS "Setup GPT read-only inventory, volume association, and MBR mutation guards source contract: complete")
