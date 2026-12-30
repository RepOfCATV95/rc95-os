/*
 * PROJECT:    RC95-OS Kernel
 * LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:    Kernel-only console route transaction entry points
 * COPYRIGHT:  Copyright 1997-2028 The Republic of CATV 95 <catv95republic@proton.me>
 */
#pragma once
#include <reactos/session/consoleroute.h>

/* Only trusted kernel device owners call these. Complete(FALSE) is valid
 * only after the old physical device route has been restored. */
NTKERNELAPI NTSTATUS NTAPI Rc95ConsoleBegin(ULONG Source, ULONG Target, PULONG Cookie);
NTKERNELAPI NTSTATUS NTAPI Rc95ConsoleComplete(ULONG Cookie, BOOLEAN Commit);
NTKERNELAPI VOID NTAPI Rc95ConsoleRevoke(ULONG SessionId);

/* Session registration is tied to Winlogon's process lifetime. */
NTKERNELAPI NTSTATUS NTAPI Rc95ConsoleRegisterSession(ULONG SessionId);
NTKERNELAPI VOID NTAPI Rc95ConsoleUnregisterSession(ULONG SessionId);

/* Install only a permanent session-local device coordinator. It must keep
 * its callback code and per-session contexts alive while requests drain.
 * No current global Win32k instance is eligible to register this backend. */
typedef struct _RC95_CONSOLE_DEVICE_BACKEND
{
    ULONG Size;
    NTSTATUS (NTAPI *PrepareTarget)(ULONG SessionId);
    NTSTATUS (NTAPI *QuiesceSource)(ULONG SessionId);
    NTSTATUS (NTAPI *ActivateTarget)(ULONG SessionId);
    NTSTATUS (NTAPI *DiscardTarget)(ULONG SessionId);
    NTSTATUS (NTAPI *RestoreSource)(ULONG SessionId);
    NTSTATUS (NTAPI *FindLogonSession)(ULONG Source, PULONG Target);
} RC95_CONSOLE_DEVICE_BACKEND;
NTKERNELAPI NTSTATUS NTAPI Rc95ConsoleInstallDeviceBackend(const RC95_CONSOLE_DEVICE_BACKEND *Backend);

/* Session-local endpoint protocol. The endpoint must submit synchronous
 * work to its own GUI/device worker, not use the requesting thread's
 * Win32 THREADINFO. Prepare is non-owning; Quiesce drains all input/I/O;
 * Activate shows the secure desktop before returning success. */
typedef enum _RC95_CONSOLE_DEVICE_OPERATION
{
    Rc95DevicePrepare,
    Rc95DeviceQuiesce,
    Rc95DeviceActivate,
    Rc95DeviceDiscard,
    Rc95DeviceRestore
} RC95_CONSOLE_DEVICE_OPERATION;

typedef NTSTATUS (NTAPI *PRC95_CONSOLE_DEVICE_DISPATCH)(
    RC95_CONSOLE_DEVICE_OPERATION Operation);

#define RC95_CONSOLE_ENDPOINT_CHOOSER 1u

NTKERNELAPI NTSTATUS NTAPI Rc95ConsoleRegisterDeviceEndpoint(
    ULONG SessionId,
    ULONG Flags,
    PRC95_CONSOLE_DEVICE_DISPATCH Dispatch);

/* Register an immutable service table and its callouts together. Secondary
 * sessions are eligible only after the executable image loader publishes
 * their private Win32k identity. This is an RC95-internal kernel interface. */
NTKERNELAPI NTSTATUS NTAPI Rc95Win32kRegisterDispatch(
    PULONG_PTR Base, ULONG Limit, PUCHAR Number,
    const WIN32_CALLOUTS_FPNS *Callouts);

/* Bind a freshly created desktop or window station before publishing it.
 * The binding protects against session ID reuse while the object survives. */
NTKERNELAPI NTSTATUS NTAPI Rc95Win32kBindObject(PVOID Object);
NTKERNELAPI BOOLEAN NTAPI Rc95Win32kIsPrivateImage(PVOID Address);
