
#pragma once

#if defined(_MSC_VER)
#define RC95_NTAPI __stdcall
#elif defined(__i386__)
#define RC95_NTAPI __attribute__((stdcall))
#else
#define RC95_NTAPI
#endif

typedef int32_t  RC95_NTSTATUS;
typedef uint32_t RC95_ULONG;
typedef uint16_t RC95_WCHAR;

#define RC95_STATUS_SUCCESS           ((RC95_NTSTATUS)0x00000000L)
#define RC95_STATUS_INVALID_PARAMETER ((RC95_NTSTATUS)0xC000000DL)

RC95_NTSTATUS
RC95_NTAPI
RtlUnicodeToMultiByteSize(
    RC95_ULONG *BytesInMultiByteString,
    const RC95_WCHAR *UnicodeString,
    RC95_ULONG BytesInUnicodeString);

RC95_NTSTATUS
RC95_NTAPI
RtlUnicodeToMultiByteN(
    char *MultiByteString,
    RC95_ULONG MaxBytesInMultiByteString,
    RC95_ULONG *BytesInMultiByteString,
    const RC95_WCHAR *UnicodeString,
    RC95_ULONG BytesInUnicodeString);
