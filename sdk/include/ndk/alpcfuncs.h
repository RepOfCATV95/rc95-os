/*
 * PROJECT:     RC95-OS Native Development Kit
 * PURPOSE:     Vista ALPC native calls
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * COPYRIGHT:   Copyright 1997-2029 Republic of CATV 95 <catv95republic@proton.me>
 */

#ifndef _ALPCFUNCS_H
#define _ALPCFUNCS_H

#include <alpctypes.h>

#ifdef __cplusplus
extern "C" {
#endif

/* RC95-private capability operations; not Windows ALPC view/handle attributes. */
NTSYSCALLAPI NTSTATUS NTAPI
NtRc95AlpcOpenPortSection(HANDLE Port, ALPC_HANDLE SectionId, ACCESS_MASK Access, PHANDLE Output);
NTSYSCALLAPI NTSTATUS NTAPI
NtRc95AlpcOfferHandle(HANDLE Port, PALPC_CONTEXT_ATTR Context, HANDLE Handle, ACCESS_MASK Access);
NTSYSCALLAPI NTSTATUS NTAPI
NtRc95AlpcRedeemHandle(HANDLE Port, PPORT_MESSAGE Message, ACCESS_MASK Access, PHANDLE Output);
NTSYSCALLAPI NTSTATUS NTAPI
NtRc95AlpcRevokeHandle(HANDLE Port, PALPC_CONTEXT_ATTR Context);

NTSYSCALLAPI NTSTATUS NTAPI
NtRc95AlpcOfferSection(HANDLE Port, PALPC_CONTEXT_ATTR Context, ALPC_HANDLE SectionId, ACCESS_MASK Access);
NTSYSCALLAPI NTSTATUS NTAPI
NtRc95AlpcRevokeSecurity(HANDLE Port, PALPC_CONTEXT_ATTR Context);
NTSYSCALLAPI NTSTATUS NTAPI
NtRc95AlpcAckCompletion(HANDLE Port, ULONG Sequence);
NTSYSCALLAPI NTSTATUS NTAPI
NtRc95AlpcSendWithGrant(HANDLE Port, ULONG Flags, PPORT_MESSAGE Send,
    PALPC_MESSAGE_ATTRIBUTES SendAttributes, PPORT_MESSAGE Receive, PSIZE_T Length,
    PALPC_MESSAGE_ATTRIBUTES ReceiveAttributes, PLARGE_INTEGER Timeout,
    HANDLE GrantHandle, ACCESS_MASK GrantAccess, ULONG Policy);
NTSYSCALLAPI NTSTATUS NTAPI
NtRc95AlpcQueryCompletions(HANDLE Port, PVOID Records, ULONG Capacity, PULONG Returned);
NTSYSCALLAPI NTSTATUS NTAPI
NtRc95AlpcAckCompletions(HANDLE Port, ULONG FirstSequence, ULONG Count);
NTSYSCALLAPI NTSTATUS NTAPI
NtRc95AlpcCreateCompletionSnapshot(HANDLE Port, PHANDLE Output);
NTSYSCALLAPI NTSTATUS NTAPI
NtRc95AlpcOpenCompletionList(HANDLE Port, PHANDLE Output);

NTSYSCALLAPI NTSTATUS NTAPI
NtRc95AlpcQueryPortSection(HANDLE Port, ALPC_HANDLE SectionId, PVOID Output);
NTSYSCALLAPI NTSTATUS NTAPI
NtRc95AlpcRevokeRequestCapabilities(HANDLE Port, PALPC_CONTEXT_ATTR Context, ULONG Flags);
NTSYSCALLAPI NTSTATUS NTAPI
NtRc95AlpcCloseCompletionList(HANDLE Port);
NTSYSCALLAPI NTSTATUS NTAPI
NtRc95AlpcMapSectionView(HANDLE Port, ALPC_HANDLE SectionId, ULONG Protection, ULONG Size, PVOID Output);
NTSYSCALLAPI NTSTATUS NTAPI
NtRc95AlpcQuerySectionView(HANDLE Port, ULONG Id, PVOID Output);
NTSYSCALLAPI NTSTATUS NTAPI
NtRc95AlpcDeleteSectionView(HANDLE Port, ULONG Id);
NTSYSCALLAPI NTSTATUS NTAPI
NtRc95AlpcCreateSecurityContext(HANDLE Port, PULONG Output);
NTSYSCALLAPI NTSTATUS NTAPI
NtRc95AlpcQuerySecurityContext(HANDLE Port, ULONG Id, PVOID Output);
NTSYSCALLAPI NTSTATUS NTAPI
NtRc95AlpcRevokeSecurityContext(HANDLE Port, ULONG Id);
NTSYSCALLAPI NTSTATUS NTAPI
NtRc95AlpcDeleteSecurityContext(HANDLE Port, ULONG Id);
NTSYSCALLAPI NTSTATUS NTAPI
NtRc95AlpcSendWithSecurity(HANDLE Port, ULONG Flags, PPORT_MESSAGE Send,
    PALPC_MESSAGE_ATTRIBUTES SendAttributes, PPORT_MESSAGE Receive, PSIZE_T Length,
    PALPC_MESSAGE_ATTRIBUTES ReceiveAttributes, PLARGE_INTEGER Timeout, ULONG SecurityId);
NTSYSCALLAPI NTSTATUS NTAPI
NtRc95AlpcAcceptSectionGrant(HANDLE Port, PPORT_MESSAGE Message, ULONG Flags, PVOID Output);


NTSYSCALLAPI NTSTATUS NTAPI
NtAlpcImpersonateClientOfPort(HANDLE PortHandle, PPORT_MESSAGE PortMessage, ULONG Flags);

NTSYSCALLAPI NTSTATUS NTAPI
NtAlpcCancelMessage(HANDLE PortHandle, ULONG Flags,
                     PALPC_CONTEXT_ATTR MessageContext);

NTSYSCALLAPI NTSTATUS NTAPI
NtAlpcSetInformation(HANDLE PortHandle, ALPC_PORT_INFORMATION_CLASS InformationClass,
                       PVOID PortInformation, ULONG Length);

NTSYSCALLAPI NTSTATUS NTAPI
NtAlpcCreatePortSection(HANDLE PortHandle, ULONG Flags, HANDLE SectionHandle,
                         SIZE_T SectionSize, PALPC_HANDLE AlpcSectionHandle,
                         PSIZE_T ActualSectionSize);

NTSYSCALLAPI NTSTATUS NTAPI
NtAlpcDeletePortSection(HANDLE PortHandle, ULONG Flags, ALPC_HANDLE SectionHandle);

NTSYSCALLAPI NTSTATUS NTAPI
NtAlpcCreateResourceReserve(HANDLE PortHandle, ULONG Flags, SIZE_T MessageSize,
                             PALPC_HANDLE ResourceId);

NTSYSCALLAPI NTSTATUS NTAPI
NtAlpcDeleteResourceReserve(HANDLE PortHandle, ULONG Flags, ALPC_HANDLE ResourceId);

NTSYSCALLAPI NTSTATUS NTAPI
NtAlpcOpenSenderProcess(PHANDLE ProcessHandle, HANDLE PortHandle,
                         PPORT_MESSAGE PortMessage, ULONG Flags,
                         ACCESS_MASK DesiredAccess, POBJECT_ATTRIBUTES ObjectAttributes);

NTSYSCALLAPI NTSTATUS NTAPI
NtAlpcOpenSenderThread(PHANDLE ThreadHandle, HANDLE PortHandle,
                        PPORT_MESSAGE PortMessage, ULONG Flags,
                        ACCESS_MASK DesiredAccess, POBJECT_ATTRIBUTES ObjectAttributes);

NTSYSCALLAPI NTSTATUS NTAPI
NtAlpcQueryInformationMessage(HANDLE PortHandle, PPORT_MESSAGE PortMessage,
                              ALPC_MESSAGE_INFORMATION_CLASS InformationClass,
                              PVOID MessageInformation, ULONG Length, PULONG ReturnLength);

NTSYSCALLAPI NTSTATUS NTAPI
NtAlpcCreatePort(PHANDLE PortHandle, POBJECT_ATTRIBUTES ObjectAttributes,
                 PALPC_PORT_ATTRIBUTES PortAttributes);

NTSYSCALLAPI NTSTATUS NTAPI
NtAlpcConnectPort(PHANDLE PortHandle, PUNICODE_STRING PortName,
                  POBJECT_ATTRIBUTES ObjectAttributes,
                  PALPC_PORT_ATTRIBUTES PortAttributes, ULONG Flags,
                  PSID RequiredServerSid, PPORT_MESSAGE ConnectionMessage,
                  PSIZE_T BufferLength, PALPC_MESSAGE_ATTRIBUTES OutMessageAttributes,
                  PALPC_MESSAGE_ATTRIBUTES InMessageAttributes, PLARGE_INTEGER Timeout);

NTSYSCALLAPI NTSTATUS NTAPI
NtAlpcAcceptConnectPort(PHANDLE PortHandle, HANDLE ConnectionPortHandle,
                        ULONG Flags, POBJECT_ATTRIBUTES ObjectAttributes,
                        PALPC_PORT_ATTRIBUTES PortAttributes, PVOID PortContext,
                        PPORT_MESSAGE ConnectionRequest,
                        PALPC_MESSAGE_ATTRIBUTES ConnectionMessageAttributes,
                        BOOLEAN AcceptConnection);

NTSYSCALLAPI NTSTATUS NTAPI
NtAlpcSendWaitReceivePort(HANDLE PortHandle, ULONG Flags, PPORT_MESSAGE SendMessage,
                          PALPC_MESSAGE_ATTRIBUTES SendMessageAttributes,
                          PPORT_MESSAGE ReceiveMessage, PSIZE_T BufferLength,
                          PALPC_MESSAGE_ATTRIBUTES ReceiveMessageAttributes,
                          PLARGE_INTEGER Timeout);

NTSYSCALLAPI NTSTATUS NTAPI
NtAlpcDisconnectPort(HANDLE PortHandle, ULONG Flags);

NTSYSCALLAPI NTSTATUS NTAPI
NtAlpcQueryInformation(HANDLE PortHandle, ALPC_PORT_INFORMATION_CLASS InformationClass,
                       PVOID PortInformation, ULONG Length, PULONG ReturnLength);

/* RC95-private capability operations; not Windows ALPC view/handle attributes. */
NTSYSAPI NTSTATUS NTAPI
ZwRc95AlpcOpenPortSection(HANDLE Port, ALPC_HANDLE SectionId, ACCESS_MASK Access, PHANDLE Output);
NTSYSAPI NTSTATUS NTAPI
ZwRc95AlpcOfferHandle(HANDLE Port, PALPC_CONTEXT_ATTR Context, HANDLE Handle, ACCESS_MASK Access);
NTSYSAPI NTSTATUS NTAPI
ZwRc95AlpcRedeemHandle(HANDLE Port, PPORT_MESSAGE Message, ACCESS_MASK Access, PHANDLE Output);
NTSYSAPI NTSTATUS NTAPI
ZwRc95AlpcRevokeHandle(HANDLE Port, PALPC_CONTEXT_ATTR Context);

NTSYSAPI NTSTATUS NTAPI
ZwRc95AlpcOfferSection(HANDLE Port, PALPC_CONTEXT_ATTR Context, ALPC_HANDLE SectionId, ACCESS_MASK Access);
NTSYSAPI NTSTATUS NTAPI
ZwRc95AlpcRevokeSecurity(HANDLE Port, PALPC_CONTEXT_ATTR Context);
NTSYSAPI NTSTATUS NTAPI
ZwRc95AlpcAckCompletion(HANDLE Port, ULONG Sequence);
NTSYSAPI NTSTATUS NTAPI
ZwRc95AlpcSendWithGrant(HANDLE Port, ULONG Flags, PPORT_MESSAGE Send,
    PALPC_MESSAGE_ATTRIBUTES SendAttributes, PPORT_MESSAGE Receive, PSIZE_T Length,
    PALPC_MESSAGE_ATTRIBUTES ReceiveAttributes, PLARGE_INTEGER Timeout,
    HANDLE GrantHandle, ACCESS_MASK GrantAccess, ULONG Policy);
NTSYSAPI NTSTATUS NTAPI
ZwRc95AlpcQueryCompletions(HANDLE Port, PVOID Records, ULONG Capacity, PULONG Returned);
NTSYSAPI NTSTATUS NTAPI
ZwRc95AlpcAckCompletions(HANDLE Port, ULONG FirstSequence, ULONG Count);
NTSYSAPI NTSTATUS NTAPI
ZwRc95AlpcCreateCompletionSnapshot(HANDLE Port, PHANDLE Output);
NTSYSAPI NTSTATUS NTAPI
ZwRc95AlpcOpenCompletionList(HANDLE Port, PHANDLE Output);

NTSYSAPI NTSTATUS NTAPI
ZwRc95AlpcQueryPortSection(HANDLE Port, ALPC_HANDLE SectionId, PVOID Output);
NTSYSAPI NTSTATUS NTAPI
ZwRc95AlpcRevokeRequestCapabilities(HANDLE Port, PALPC_CONTEXT_ATTR Context, ULONG Flags);
NTSYSAPI NTSTATUS NTAPI
ZwRc95AlpcCloseCompletionList(HANDLE Port);
NTSYSAPI NTSTATUS NTAPI
ZwRc95AlpcMapSectionView(HANDLE Port, ALPC_HANDLE SectionId, ULONG Protection, ULONG Size, PVOID Output);
NTSYSAPI NTSTATUS NTAPI
ZwRc95AlpcQuerySectionView(HANDLE Port, ULONG Id, PVOID Output);
NTSYSAPI NTSTATUS NTAPI
ZwRc95AlpcDeleteSectionView(HANDLE Port, ULONG Id);
NTSYSAPI NTSTATUS NTAPI
ZwRc95AlpcCreateSecurityContext(HANDLE Port, PULONG Output);
NTSYSAPI NTSTATUS NTAPI
ZwRc95AlpcQuerySecurityContext(HANDLE Port, ULONG Id, PVOID Output);
NTSYSAPI NTSTATUS NTAPI
ZwRc95AlpcRevokeSecurityContext(HANDLE Port, ULONG Id);
NTSYSAPI NTSTATUS NTAPI
ZwRc95AlpcDeleteSecurityContext(HANDLE Port, ULONG Id);
NTSYSAPI NTSTATUS NTAPI
ZwRc95AlpcSendWithSecurity(HANDLE Port, ULONG Flags, PPORT_MESSAGE Send,
    PALPC_MESSAGE_ATTRIBUTES SendAttributes, PPORT_MESSAGE Receive, PSIZE_T Length,
    PALPC_MESSAGE_ATTRIBUTES ReceiveAttributes, PLARGE_INTEGER Timeout, ULONG SecurityId);
NTSYSAPI NTSTATUS NTAPI
ZwRc95AlpcAcceptSectionGrant(HANDLE Port, PPORT_MESSAGE Message, ULONG Flags, PVOID Output);


NTSYSAPI NTSTATUS NTAPI
ZwAlpcImpersonateClientOfPort(HANDLE PortHandle, PPORT_MESSAGE PortMessage, ULONG Flags);

NTSYSAPI NTSTATUS NTAPI
ZwAlpcCancelMessage(HANDLE PortHandle, ULONG Flags,
                     PALPC_CONTEXT_ATTR MessageContext);

NTSYSAPI NTSTATUS NTAPI
ZwAlpcSetInformation(HANDLE PortHandle, ALPC_PORT_INFORMATION_CLASS InformationClass,
                       PVOID PortInformation, ULONG Length);

NTSYSAPI NTSTATUS NTAPI
ZwAlpcCreatePortSection(HANDLE PortHandle, ULONG Flags, HANDLE SectionHandle,
                         SIZE_T SectionSize, PALPC_HANDLE AlpcSectionHandle,
                         PSIZE_T ActualSectionSize);

NTSYSAPI NTSTATUS NTAPI
ZwAlpcDeletePortSection(HANDLE PortHandle, ULONG Flags, ALPC_HANDLE SectionHandle);

NTSYSAPI NTSTATUS NTAPI
ZwAlpcCreateResourceReserve(HANDLE PortHandle, ULONG Flags, SIZE_T MessageSize,
                            PALPC_HANDLE ResourceId);

NTSYSAPI NTSTATUS NTAPI
ZwAlpcDeleteResourceReserve(HANDLE PortHandle, ULONG Flags, ALPC_HANDLE ResourceId);

NTSYSAPI NTSTATUS NTAPI
ZwAlpcOpenSenderProcess(PHANDLE ProcessHandle, HANDLE PortHandle,
                         PPORT_MESSAGE PortMessage, ULONG Flags,
                         ACCESS_MASK DesiredAccess, POBJECT_ATTRIBUTES ObjectAttributes);

NTSYSAPI NTSTATUS NTAPI
ZwAlpcOpenSenderThread(PHANDLE ThreadHandle, HANDLE PortHandle,
                        PPORT_MESSAGE PortMessage, ULONG Flags,
                        ACCESS_MASK DesiredAccess, POBJECT_ATTRIBUTES ObjectAttributes);

NTSYSAPI NTSTATUS NTAPI
ZwAlpcQueryInformationMessage(HANDLE PortHandle, PPORT_MESSAGE PortMessage,
                              ALPC_MESSAGE_INFORMATION_CLASS InformationClass,
                              PVOID MessageInformation, ULONG Length, PULONG ReturnLength);

NTSYSAPI NTSTATUS NTAPI
ZwAlpcCreatePort(PHANDLE PortHandle, POBJECT_ATTRIBUTES ObjectAttributes,
                 PALPC_PORT_ATTRIBUTES PortAttributes);

NTSYSAPI NTSTATUS NTAPI
ZwAlpcConnectPort(PHANDLE PortHandle, PUNICODE_STRING PortName,
                  POBJECT_ATTRIBUTES ObjectAttributes,
                  PALPC_PORT_ATTRIBUTES PortAttributes, ULONG Flags,
                  PSID RequiredServerSid, PPORT_MESSAGE ConnectionMessage,
                  PSIZE_T BufferLength, PALPC_MESSAGE_ATTRIBUTES OutMessageAttributes,
                  PALPC_MESSAGE_ATTRIBUTES InMessageAttributes, PLARGE_INTEGER Timeout);

NTSYSAPI NTSTATUS NTAPI
ZwAlpcAcceptConnectPort(PHANDLE PortHandle, HANDLE ConnectionPortHandle,
                        ULONG Flags, POBJECT_ATTRIBUTES ObjectAttributes,
                        PALPC_PORT_ATTRIBUTES PortAttributes, PVOID PortContext,
                        PPORT_MESSAGE ConnectionRequest,
                        PALPC_MESSAGE_ATTRIBUTES ConnectionMessageAttributes,
                        BOOLEAN AcceptConnection);

NTSYSAPI NTSTATUS NTAPI
ZwAlpcSendWaitReceivePort(HANDLE PortHandle, ULONG Flags, PPORT_MESSAGE SendMessage,
                          PALPC_MESSAGE_ATTRIBUTES SendMessageAttributes,
                          PPORT_MESSAGE ReceiveMessage, PSIZE_T BufferLength,
                          PALPC_MESSAGE_ATTRIBUTES ReceiveMessageAttributes,
                          PLARGE_INTEGER Timeout);

NTSYSAPI NTSTATUS NTAPI
ZwAlpcDisconnectPort(HANDLE PortHandle, ULONG Flags);

NTSYSAPI NTSTATUS NTAPI
ZwAlpcQueryInformation(HANDLE PortHandle, ALPC_PORT_INFORMATION_CLASS InformationClass,
                       PVOID PortInformation, ULONG Length, PULONG ReturnLength);

#ifdef NTOS_MODE_USER
NTSYSAPI ULONG NTAPI AlpcMaxAllowedMessageLength(VOID);
NTSYSAPI ULONG NTAPI AlpcGetHeaderSize(ULONG AttributeFlags);
NTSYSAPI NTSTATUS NTAPI
AlpcInitializeMessageAttribute(ULONG AttributeFlags, PALPC_MESSAGE_ATTRIBUTES Buffer,
                               SIZE_T BufferSize, PSIZE_T RequiredBufferSize);
NTSYSAPI PVOID NTAPI
AlpcGetMessageAttribute(PALPC_MESSAGE_ATTRIBUTES Buffer, ULONG AttributeFlag);
#endif

#ifdef __cplusplus
}
#endif

#endif
