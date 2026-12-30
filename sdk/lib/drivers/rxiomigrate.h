/*
 * PROJECT:    RC95-OS RDBSS
 * LICENSE:    GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:    Internal version-specific low-I/O, connection and dispatch call adapters
 * COPYRIGHT:  Copyright 1997-2028 Republic of CATV 95 <catv95republic@proton.me>
 */

#pragma once

/* Keep the public WDK signatures version-specific without casting callbacks. */
#if (_WIN32_WINNT >= 0x0600)
#define Rc95InitializeLowIo(Context, Operation, LowIo) \
    RxInitializeLowIoContext((Context), (Operation), (LowIo))
#define Rc95LockUserBuffer(Context, Irp, Operation, Length) \
    RxLockUserBuffer((Context), (Irp), (Operation), (Length))
#define Rc95MapSystemBuffer(Context, Irp) \
    RxMapSystemBuffer((Context), (Irp))
#define Rc95PopulateFsctl(Context, Irp) \
    RxLowIoPopulateFsctlInfo((Context), (Irp))
#define Rc95SubmitLowIo(Context, Irp, Fcb, Completion) \
    RxLowIoSubmit((Context), (Irp), (Fcb), (Completion))
#define Rc95LowIoLockShell(Context, Irp, Fcb) \
    RxLowIoLockControlShell((Context), (Irp), (Fcb))
#define Rc95PostOverflowRead(Context, Fcb) \
    RxPostStackOverflowRead((Context), (Fcb))
#define Rc95CloseAssociatedSrvOpen(Context, Fobx) \
    RxCloseAssociatedSrvOpen((Context), (Fobx))
#define Rc95CancelBlockingOperation(Context, Irp) \
    RxCancelBlockingOperation((Context), (Irp))
#define Rc95SynchronizeWithScavenger(Context, Fcb) \
    RxSynchronizeWithScavenger((Context), (Fcb))
#define Rc95CallDispatch(Routine, Context, Irp) \
    (Routine)((Context), (Irp))
#define Rc95ConstructSrvCall(Context, Irp, SrvCall, Lock) \
    RxConstructSrvCall((Context), (Irp), (SrvCall), (Lock))
#define Rc95ConstructVirtualNetRoot(Context, Irp, Name, Type, Tree, Root, Lock, Id) \
    RxConstructVirtualNetRoot((Context), (Irp), (Name), (Type), (Tree), (Root), (Lock), (Id))
#define Rc95FindOrConstructVirtualNetRoot(Context, Irp, Name, Type, Remaining) \
    RxFindOrConstructVirtualNetRoot((Context), (Irp), (Name), (Type), (Remaining))
#define Rc95FindOrCreateConnections(Context, Irp, Name, Type, Tree, Local, Path, Lock, Id) \
    RxFindOrCreateConnections((Context), (Irp), (Name), (Type), (Tree), (Local), (Path), (Lock), (Id))
#define Rc95CreateNetFcb(Context, Irp, Root, Name) \
    RxCreateNetFcb((Context), (Irp), (Root), (Name))
#define Rc95FinalizeSrvCall(SrvCall, Recursive, Force) \
    RxFinalizeSrvCall((SrvCall), (Force))
#else
#define Rc95InitializeLowIo(Context, Operation, LowIo) \
    RxInitializeLowIoContext((LowIo), (Operation))
#define Rc95LockUserBuffer(Context, Irp, Operation, Length) \
    RxLockUserBuffer((Context), (Operation), (Length))
#define Rc95MapSystemBuffer(Context, Irp) \
    RxMapSystemBuffer((Context))
#define Rc95PopulateFsctl(Context, Irp) \
    RxLowIoPopulateFsctlInfo((Context))
#define Rc95SubmitLowIo(Context, Irp, Fcb, Completion) \
    RxLowIoSubmit((Context), (Completion))
#define Rc95LowIoLockShell(Context, Irp, Fcb) \
    RxLowIoLockControlShell((Context))
#define Rc95PostOverflowRead(Context, Fcb) \
    RxPostStackOverflowRead((Context))
#define Rc95CloseAssociatedSrvOpen(Context, Fobx) \
    RxCloseAssociatedSrvOpen((Fobx), (Context))
#define Rc95CancelBlockingOperation(Context, Irp) \
    RxCancelBlockingOperation((Context))
#define Rc95SynchronizeWithScavenger(Context, Fcb) \
    RxSynchronizeWithScavenger((Context))
#define Rc95CallDispatch(Routine, Context, Irp) \
    (Routine)((Context))
#define Rc95ConstructSrvCall(Context, Irp, SrvCall, Lock) \
    RxConstructSrvCall((Context), (SrvCall), (Lock))
#define Rc95ConstructVirtualNetRoot(Context, Irp, Name, Type, Tree, Root, Lock, Id) \
    RxConstructVirtualNetRoot((Context), (Name), (Type), (Root), (Lock), (Id))
#define Rc95FindOrConstructVirtualNetRoot(Context, Irp, Name, Type, Remaining) \
    RxFindOrConstructVirtualNetRoot((Context), (Name), (Type), (Remaining))
#define Rc95FindOrCreateConnections(Context, Irp, Name, Type, Tree, Local, Path, Lock, Id) \
    RxFindOrCreateConnections((Context), (Name), (Type), (Local), (Path), (Lock), (Id))
#define Rc95CreateNetFcb(Context, Irp, Root, Name) \
    RxCreateNetFcb((Context), (Root), (Name))
#define Rc95FinalizeSrvCall(SrvCall, Recursive, Force) \
    RxFinalizeSrvCall((SrvCall), (Recursive), (Force))
#endif
