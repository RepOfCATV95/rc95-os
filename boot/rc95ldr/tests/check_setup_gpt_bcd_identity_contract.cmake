# Source integration guard for Setup's production GPT BCD resolver.
# Behavioral cases are covered by rc95ldr_setup_gpt_bcd_identity_tests.
if(NOT DEFINED SOURCE_ROOT OR NOT IS_DIRECTORY "${SOURCE_ROOT}")
    message(FATAL_ERROR "SOURCE_ROOT must name the repository root")
endif()

set(_source "${SOURCE_ROOT}/base/setup/lib/utils/osdetect.c")
set(_helper "${SOURCE_ROOT}/base/setup/lib/utils/rc95gptbcdidentity.h")
if(NOT EXISTS "${_source}" OR NOT EXISTS "${_helper}")
    message(FATAL_ERROR "Setup GPT BCD resolver source or shared helper is missing")
endif()
file(READ "${_source}" _contents)
file(READ "${_helper}" _helper_contents)

string(FIND "${_contents}" "FindBcdGptPartition(" _start)
if(_start EQUAL -1)
    message(FATAL_ERROR "FindBcdGptPartition resolver is missing")
endif()
string(SUBSTRING "${_contents}" ${_start} -1 _resolver)
string(FIND "${_resolver}" "\nstatic BOOLEAN" _end)
if(_end EQUAL -1)
    message(FATAL_ERROR "Could not isolate FindBcdGptPartition resolver")
endif()
string(SUBSTRING "${_resolver}" 0 ${_end} _resolver)

foreach(_fragment IN ITEMS
        "Rc95GptBcdResolverInitialize("
        "Rc95GptBcdResolverConsider("
        "Rc95GptBcdResolverGetResult("
        "Disk->DiskStyle == PARTITION_STYLE_GPT"
        "Disk->GptDiskIdValid"
        "Part->IsGptPartition"
        "Part->Volume != NULL")
    string(FIND "${_resolver}" "${_fragment}" _found)
    if(_found EQUAL -1)
        message(FATAL_ERROR "Production GPT resolver is missing integration: ${_fragment}")
    endif()
endforeach()

foreach(_fragment IN ITEMS
        "Rc95GptGuidIsZero("
        "Rc95GptGuidEqual("
        "Resolver->Ambiguous"
        "Resolver->MatchHasVolume"
        "Resolver->ValidIdentity")
    string(FIND "${_helper_contents}" "${_fragment}" _found)
    if(_found EQUAL -1)
        message(FATAL_ERROR "Shared resolver helper is missing invariant: ${_fragment}")
    endif()
endforeach()

foreach(_forbidden IN ITEMS
        "PartitionNumber"
        "PartitionOrdinal"
        "StartSector"
        "StartingOffset"
        "SectorCount")
    string(FIND "${_resolver}" "${_forbidden}" _found)
    if(NOT _found EQUAL -1)
        message(FATAL_ERROR "GPT BCD resolver contains forbidden fallback: ${_forbidden}")
    endif()
endforeach()

message(STATUS "Setup GPT BCD resolver integration contract: shared host-tested exact-GUID resolver wired into Setup")
