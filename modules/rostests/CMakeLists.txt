
start_module_group(rostests)

if(NOT MSVC)
    add_link_options("-Wl,-T,${CMAKE_CURRENT_SOURCE_DIR}/test-section.lds")
endif()

add_definitions(-DHAVE_APITEST)

if(MSVC_IDE)
    add_definitions(-DWINETEST_MSVC_IDE_FORMATTING)
endif()

if(CMAKE_C_COMPILER_ID STREQUAL "GNU")
    add_compile_options("-Wno-misleading-indentation") # Cause by todo_wine, etc.
endif()

add_subdirectory(apitests)
#add_subdirectory(dibtests)
add_subdirectory(drivers)
#add_subdirectory(dxtest)
if(MSVC OR NOT ARCH STREQUAL "amd64") # FIXME build is broken with new x64 PSEH
add_subdirectory(kmtests)
endif()
#add_subdirectory(regtests)
add_subdirectory(rosautotest)
add_subdirectory(tests)
add_subdirectory(unittests)
add_subdirectory(win32)
add_subdirectory(winetestlib)
add_subdirectory(winetests)


## Extra files needed for the various tests can be added into the "testdata" subdirectory.
set(_testdata_root "${CMAKE_CURRENT_SOURCE_DIR}/testdata")
if(IS_DIRECTORY "${_testdata_root}")
    file(GLOB_RECURSE TESTDATA_FILES LIST_DIRECTORIES FALSE
        RELATIVE "${_testdata_root}" "${_testdata_root}/*")
    foreach(item IN LISTS TESTDATA_FILES)
        get_filename_component(_testdata_dir "${item}" DIRECTORY)
        if(_testdata_dir)
            # Preserve nested fixtures instead of flattening them into testdata.
            # In particular, old/ReadMe.txt and old/test.* must not collide
            # with README.txt and the current font fixtures. The nested
            # directory has no legacy cabinet ID, so register it in both WIMs.
            add_rostests_file(FILE "${_testdata_root}/${item}"
                SUBDIR "testdata/${_testdata_dir}" NO_CAB)
        else()
            add_rostests_file(FILE "${_testdata_root}/${item}" SUBDIR testdata)
        endif()
    endforeach()
endif()

end_module_group()
