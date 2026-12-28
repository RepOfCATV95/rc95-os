# Guard the BIOS Setup deployment path that creates an RC95LDR BCD entry.
# This checks source wiring, not a runtime disk/registry transaction.
if(NOT DEFINED SOURCE_ROOT OR NOT IS_DIRECTORY "${SOURCE_ROOT}")
    message(FATAL_ERROR "SOURCE_ROOT must name the repository root")
endif()

set(_bootsup "${SOURCE_ROOT}/base/setup/lib/bootsup.c")
if(NOT EXISTS "${_bootsup}")
    message(FATAL_ERROR "Setup boot support source is missing: ${_bootsup}")
endif()
file(READ "${_bootsup}" _contents)

foreach(_needle IN ITEMS
        "InstallBootloaderFiles(SystemRootPath, SourceRootPath, OsPath)"
        "InstallBcdBootEntry(SystemRootPath, SourceRootPath, *SystemVolumeHandle"
        "InstallBcdTemplate("
        "Boot\\\\BCD"
        "OpenBootStore(&BootStoreHandle, SystemRootPath->Buffer"
        "BootMgr, Efi ? BS_OpenAlwaysEfi : BS_OpenAlways, BS_ReadWriteAccess"
        "EFI\\\\catv95\\\\Boot\\\\BCD"
        "EFI\\\\Microsoft\\\\Boot\\\\BCD"
        "EFI\\\\rc95ldr\\\\rc95ldr.efi"
        "EFI\\\\Boot\\\\bootx64.efi"
        "EFI\\\\Boot\\\\bootia32.efi"
        "IOCTL_DISK_GET_PARTITION_INFO_EX"
        "IOCTL_DISK_GET_DRIVE_LAYOUT_EX"
        "Rc95BcdEncodePartitionDevice"
        "AddBootStoreEntry(BootStoreHandle, BootEntry, 0)"
        "system32" "winload.exe"
        "regular_mbr.bin" "veneer_mbr.bin"
        "fat_mbr.bin" "fat16_mbr.bin"
        "ntfs_mbr.bin" "btrfs_mbr.bin"
        "InstallVeneerImageInMbrGap"
        "InstallRegularMbrBootCode"
        "InstallRc95Fat16BootCode"
        "InstallRc95Fat32BootCode"
        "InstallBtrfsBootCode"
        "InstallNtfsBootCode"
        "GetMediaBootFile(")
    string(FIND "${_contents}" "${_needle}" _found)
    if(_found EQUAL -1)
        message(FATAL_ERROR "BIOS Setup BCD deployment is missing required operation: ${_needle}")
    endif()
endforeach()

if(_contents MATCHES "dosmbr\\.bin")
    message(FATAL_ERROR "Setup still installs the legacy DOS MBR instead of the RC95LDR MBR")
endif()

string(FIND "${_contents}" "InstallBootloaderFiles(SystemRootPath, SourceRootPath, OsPath)" _payload)
string(FIND "${_contents}" "InstallBcdBootEntry(SystemRootPath, SourceRootPath, *SystemVolumeHandle" _bcd)
string(FIND "${_contents}" "InstallVBRToPartition(SystemRootPath" _vbr)
if(_payload LESS 0 OR _bcd LESS 0 OR _vbr LESS 0 OR
   _payload GREATER _bcd OR _bcd GREATER _vbr)
    message(FATAL_ERROR "BIOS Setup must copy RC95LDR/WINLOAD, update BCD, then install the VBR")
endif()

set(_boot_images "${SOURCE_ROOT}/boot/rc95ldr/boot_images.cmake")
file(READ "${_boot_images}" _boot_image_contents)
foreach(_needle IN ITEMS
        "veneer_vnr1.bin" "regular_mbr.bin" "veneer_mbr.bin"
        "fat_mbr.bin" "fat16_mbr.bin" "ntfs_mbr.bin" "btrfs_mbr.bin")
    string(FIND "${_boot_image_contents}" "${_needle}" _found)
    if(_found EQUAL -1)
        message(FATAL_ERROR "Boot CD does not stage required RC95LDR boot image: ${_needle}")
    endif()
endforeach()

message(STATUS "Setup BIOS BCD deployment source contract: complete")
