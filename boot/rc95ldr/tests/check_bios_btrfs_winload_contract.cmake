# Guard the BIOS Btrfs hard-disk transaction from discovery through WINLOAD.
# This is a source-level integration contract; runtime fixtures and firmware
# qualification remain separate requirements.
if(NOT DEFINED RC95LDR_SOURCE_DIR OR NOT IS_DIRECTORY "${RC95LDR_SOURCE_DIR}")
    message(FATAL_ERROR "RC95LDR_SOURCE_DIR must name the boot/rc95ldr source tree")
endif()

set(_bios_dir "${RC95LDR_SOURCE_DIR}/bios")
set(_startup "${_bios_dir}/startup.c")
set(_transaction "${_bios_dir}/btrfsboot.c")
foreach(_file IN ITEMS "${_startup}" "${_transaction}")
    if(NOT EXISTS "${_file}")
        message(FATAL_ERROR "Required BIOS integration source is missing: ${_file}")
    endif()
endforeach()

file(READ "${_startup}" _startup_text)
file(READ "${_transaction}" _transaction_text)

foreach(_needle IN ITEMS
        "!!Startup->NtfsBoot == !!Startup->BtrfsBoot"
        "Rc95LdrBiosStartWindowsFromBtrfs"
        "Startup->BtrfsBoot->MenuStartup")
    string(FIND "${_startup_text}" "${_needle}" _found)
    if(_found EQUAL -1)
        message(FATAL_ERROR "BIOS startup does not enforce/dispatch the Btrfs transaction: ${_needle}")
    endif()
endforeach()

foreach(_needle IN ITEMS
        "Rc95LdrDiscoverBiosWindows"
        "Config->Installation"
        "&Config->MountedVolume.Provider"
        "Rc95LdrWinloadFsBtrfs"
        "RC95LDR_WINLOAD_FS_CAP_BTRFS_NATIVE"
        "Rc95LdrBiosWinloadEntry"
        "Flow.NativeProvider->Input = Flow.PreviousNativeProviderInput"
        "Rc95LdrBiosEndBtrfsFileProvider"
        "Rc95LdrBiosUnmountBtrfs")
    string(FIND "${_transaction_text}" "${_needle}" _found)
    if(_found EQUAL -1)
        message(FATAL_ERROR "BIOS Btrfs transaction is missing integration step: ${_needle}")
    endif()
endforeach()

string(FIND "${_transaction_text}" "Rc95LdrBiosEndBtrfsFileProvider" _end_scope)
string(FIND "${_transaction_text}" "Rc95LdrBiosUnmountBtrfs" _unmount)
if(_end_scope GREATER _unmount)
    message(FATAL_ERROR "BIOS Btrfs provider scope must end before the volume is unmounted")
endif()

string(FIND "${_transaction_text}" "Rc95LdrBiosWinloadEntry" _winload)
string(FIND "${_transaction_text}" "Cleanup:" _cleanup)
if(_winload GREATER _cleanup)
    message(FATAL_ERROR "BIOS Btrfs cleanup label must follow the WINLOAD transaction")
endif()

message(STATUS "RC95LDR BIOS Btrfs-to-WINLOAD source contract: complete")
