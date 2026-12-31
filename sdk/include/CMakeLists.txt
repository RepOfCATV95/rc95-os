
add_subdirectory(asm)
add_subdirectory(dxsdk)
add_subdirectory(ndk/tests)
add_subdirectory(psdk)
add_subdirectory(reactos)
add_subdirectory(wine)
add_subdirectory(xdk)

# Compile only: exercise both header include orders and both language
# frontends without executing SIMD on machines that lack SSE2.
if(ARCH MATCHES "^(i386|amd64)$" AND ENABLE_ROSTESTS)
    add_library(rc95_intrinsics_compile_test OBJECT
        vcruntime/tests/intrinsics.c
        vcruntime/tests/intrinsics_cpp.cpp)
endif()
