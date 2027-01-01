/*
 * PROJECT:     RC95-OS Native Development Kit
 * PURPOSE:     Vista ALPC public interface types
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * COPYRIGHT:   Copyright 1997-2029 Republic of CATV 95 <catv95republic@proton.me>
 */

#ifndef _ALPCTYPES_H
#define _ALPCTYPES_H

#include <lpctypes.h>

/* Layouts from the Vista SP2 x86 and x64 public symbols. */
typedef struct _ALPC_PORT_ATTRIBUTES
{
    ULONG Flags;
    SECURITY_QUALITY_OF_SERVICE SecurityQos;
    SIZE_T MaxMessageLength;
    SIZE_T MemoryBandwidth;
    SIZE_T MaxPoolUsage;
    SIZE_T MaxSectionSize;
    SIZE_T MaxViewSize;
    SIZE_T MaxTotalSectionSize;
    ULONG DupObjectTypes;
#ifdef _WIN64
    ULONG Reserved;
#endif
} ALPC_PORT_ATTRIBUTES, *PALPC_PORT_ATTRIBUTES;

typedef struct _ALPC_MESSAGE_ATTRIBUTES
{
    ULONG AllocatedAttributes;
    ULONG ValidAttributes;
} ALPC_MESSAGE_ATTRIBUTES, *PALPC_MESSAGE_ATTRIBUTES;

typedef enum _ALPC_PORT_INFORMATION_CLASS
{
    AlpcBasicInformation = 0,
    AlpcPortInformation,
    AlpcAssociateCompletionPortInformation,
    Rc95AlpcResourceInformation = 0x10000,
    Rc95AlpcQueueInformation = 0x10001,
    Rc95AlpcRequestInformation = 0x10002,
    Rc95AlpcReplyInformation = 0x10003,
    Rc95AlpcSectionInformation = 0x10004,
    Rc95AlpcCompletionInformation = 0x10005
} ALPC_PORT_INFORMATION_CLASS;

typedef struct _ALPC_BASIC_INFORMATION
{
    ULONG Flags;
    ULONG SequenceNo;
    PVOID PortContext;
} ALPC_BASIC_INFORMATION, *PALPC_BASIC_INFORMATION;

/* Native context attribute; pointer-sized fields are opaque to callers.
 * This is the published native ABI, not a kernel object address. */
typedef HANDLE ALPC_HANDLE, *PALPC_HANDLE;

typedef struct _ALPC_CONTEXT_ATTR
{
    PVOID PortContext;
    PVOID MessageContext;
    ULONG Sequence;
    ULONG MessageId;
    ULONG CallbackId;
} ALPC_CONTEXT_ATTR, *PALPC_CONTEXT_ATTR;

typedef enum _ALPC_MESSAGE_INFORMATION_CLASS
{
    AlpcMessageSidInformation = 0,
    AlpcMessageTokenModifiedIdInformation,
    Rc95AlpcMessageStateInformation = 0x10000,
    Rc95AlpcMessageGrantInformation = 0x10001
} ALPC_MESSAGE_INFORMATION_CLASS;

typedef struct _ALPC_PORT_ASSOCIATE_COMPLETION_PORT
{
    PVOID CompletionKey;
    HANDLE CompletionPort;
} ALPC_PORT_ASSOCIATE_COMPLETION_PORT, *PALPC_PORT_ASSOCIATE_COMPLETION_PORT;

#define ALPC_PORFLG_ALLOW_IMPERSONATION 0x00010000
#define ALPC_PORFLG_WAITABLE_PORT       0x00040000

#define ALPC_MESSAGE_CONTEXT_ATTRIBUTE 0x20000000
#define ALPC_CANCELFLG_TRY_CANCEL       0x00000001
#define ALPC_CANCELFLG_FLUSH            0x00010000
#define ALPC_MSGFLG_RELEASE_MESSAGE    0x00010000

/* RC95 extension: submit a datagram/request using a reusable reserved
 * packet. MessageId supplies the reservation token until send stamps it.
 * Not a Windows ALPC flag or an entitlement to bypass queue limits. */
#define RC95_ALPC_MSGFLG_USE_RESERVE 0x08000000
/* RC95 inline transport maximum (including PORT_MESSAGE). */
#define RC95_ALPC_INLINE_LIMIT      0x7FFF

#define ALPC_MSGFLG_REPLY_MESSAGE   0x00000001
#define ALPC_MSGFLG_SYNC_REQUEST    0x00020000
#define ALPC_MSGFLG_WAIT_USER_MODE  0x00100000
#define ALPC_MSGFLG_WAIT_ALERTABLE  0x00200000

#endif
