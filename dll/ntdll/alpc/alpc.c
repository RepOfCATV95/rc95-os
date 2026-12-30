/*
 * PROJECT:     RC95-OS Native Runtime
 * PURPOSE:     Inline ALPC message attribute helpers
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * COPYRIGHT:   Copyright 1997-2028 Republic of CATV 95 <catv95republic@proton.me>
 */

#include <ntdll.h>
#include <ndk/alpcfuncs.h>

/* Keep the attribute layout and mask in agreement with the kernel. */
ULONG NTAPI
AlpcMaxAllowedMessageLength(VOID)
{
    return RC95_ALPC_INLINE_LIMIT;
}

ULONG NTAPI
AlpcGetHeaderSize(ULONG AttributeFlags)
{
    if (AttributeFlags & ~ALPC_MESSAGE_CONTEXT_ATTRIBUTE) return 0;
    return sizeof(ALPC_MESSAGE_ATTRIBUTES) +
           ((AttributeFlags & ALPC_MESSAGE_CONTEXT_ATTRIBUTE) ? sizeof(ALPC_CONTEXT_ATTR) : 0);
}

NTSTATUS NTAPI
AlpcInitializeMessageAttribute(ULONG AttributeFlags, PALPC_MESSAGE_ATTRIBUTES Buffer,
                               SIZE_T BufferSize, PSIZE_T RequiredBufferSize)
{
    ULONG Required = AlpcGetHeaderSize(AttributeFlags);
    if (!RequiredBufferSize) return STATUS_INVALID_PARAMETER;
    *RequiredBufferSize = Required;
    if (!Required) return STATUS_NOT_SUPPORTED;
    if (!Buffer || BufferSize < Required)
        return STATUS_BUFFER_TOO_SMALL;
    RtlZeroMemory(Buffer, Required);
    Buffer->AllocatedAttributes = AttributeFlags;
    return STATUS_SUCCESS;
}

PVOID NTAPI
AlpcGetMessageAttribute(PALPC_MESSAGE_ATTRIBUTES Buffer, ULONG AttributeFlag)
{
    if (!Buffer || AttributeFlag != ALPC_MESSAGE_CONTEXT_ATTRIBUTE ||
        (Buffer->AllocatedAttributes & ~ALPC_MESSAGE_CONTEXT_ATTRIBUTE) ||
        !(Buffer->AllocatedAttributes & AttributeFlag))
        return NULL;
    return Buffer + 1;
}
