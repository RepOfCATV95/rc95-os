# RC95 WOW64 — syscall veneers, namespace policy and controlled startup, phase 31

This is an original RC95 implementation of the i386-on-AMD64
compatibility-layer boundary. It does **not** implement Microsoft's private
WOW64 syscall ABI, reproduce Microsoft binaries, or use leaked source.
The private operation numbers and guest structures are defined by RC95 in
`sdk/include/reactos/rc95wow64.h`. The existing RC95 native
`PORT_MESSAGE`, ALPC port/message attributes and native function declarations
are the integration contract, with native layout assertions on AMD64.
The pre-existing ALPC documentation records the public-symbol provenance of
those native structures. No new Windows-private ABI declaration is introduced
here; matching Windows guest layouts and semantics must still be independently
verified using the official SDK/WDK, public symbols and Windows test runs.

## Host/guest contract

The AMD64 NT6+ NTDLL exports the private entry
`Rc95Wow64Dispatch(Operation, Arguments, ArgumentCount)`. Its CPU provider
supplies an already-captured array of 32-bit guest argument slots in native
memory. Each operation has an exact slot count; unknown operations fail closed.
ABI version 16 adds explicit ALPC security registrations, direct section-grant acceptance, timing and nonalertable signal-and-wait services. ABI version 15 adds managed ALPC pagefile views and callback-free native mutex/timer marshalling. ABI version 14 adds restricted ALPC registration/revocation/mirror lifecycle, VM and context services, scalar process/thread settings and additional Win32 imports. ABI version 13 adds live ALPC completion mirrors, process/thread queries and handle opens, asynchronous directory queries and additional Win32 veneers. ABI version 12 adds atomic ALPC request grants, batch completion snapshots/acknowledgements and pointer-free file and registry metadata operations. ABI version 11 adds cross-thread cancellation for tracked I/O, direct controls, private ALPC notifications and security/section operations, and handle duplication/Win32 veneers. Version 10 appends buffered control I/O, issuing-thread cancellation and RC95-private ALPC capabilities. Version 9 appends file completion association, guest native APC queue/test operations and ALPC reply/state policy. Version 8 appends native synchronization and I/O completion operations plus the fixed-width ALPC request policy. Version 7 appends the guest FLS operations and fixed-width ALPC queue policy query/set. Version 6 adds the fixed-width ALPC resource accounting query. Version 5 appends selected Win32, APC, SEH, cancellation and ALPC resource reserve operations without renumbering earlier slots.
The bridge itself executes in normal user mode and invokes RC95's native NT
services with the caller's own access checks, not privileged Zw calls.

Every guest memory range is confined to RC95's current 0x7ffeffff inclusive
non-large-address-aware ceiling. Addresses are zero-extended; handles are
sign-extended separately so NT pseudohandles work. Outputs are narrowed only
after a representability check. No raw native pointer or native-sized length is
written into a 32-bit output slot. Guest captures/publications are guarded by
SEH; kernel calls operate on a native snapshot or on bounded guest memory.

| Private operation | Argument slots, in order |
| --- | --- |
| QueryAbi | version output |
| Close | handle |
| QueryProcess | process handle, guest PEB output |
| ReadMemory / WriteMemory | process handle, target address, guest buffer, byte count, bytes-transferred output (optional) |
| AllocateMemory | process handle, in/out base slot, zero bits, in/out region size slot, allocation type, protection |
| FreeMemory | process handle, in/out base slot, in/out size slot, free type |
| ProtectMemory | process handle, in/out base slot, in/out size slot, new protection, old protection output |
| QueryMemory | process handle, address, basic information output, guest capacity, returned length (optional) |
| Wait | handle, alertable boolean, optional 64-bit timeout |
| CreateSection | handle output, desired access, object attributes, optional 64-bit maximum size, protection, allocation attributes, file handle |
| OpenSection | handle output, desired access, object attributes |
| MapSection | section handle, process handle, in/out base slot, zero bits, commit size, optional in/out 64-bit section offset, in/out view size slot, inherit disposition, allocation type, protection |
| UnmapSection | process handle, view base |
| AlpcCreate | handle output, object attributes, port attributes |
| AlpcConnect | handle output, counted port name, object attributes, port attributes, flags, required server SID, in/out message, in/out 32-bit length, out attributes, in attributes, timeout |
| AlpcAccept | handle output, listener handle, flags, object attributes, port attributes, port context, connection request, message attributes, accept boolean |
| AlpcSendReceive | port handle, flags, send message, send attributes, receive message, in/out 32-bit receive capacity, receive attributes, timeout |
| AlpcCancel | port handle, flags, context attribute |
| AlpcDisconnect | port handle, flags |
| AlpcQueryPort | port handle, information class, output, guest capacity, optional return length |
| AlpcSetPort | port handle, information class, input, guest length |
| AlpcCreateSection | port handle, flags, section handle, size, resource ID output, actual size output |
| AlpcDeleteSection | port handle, flags, unsigned resource ID |
| AlpcImpersonate | port handle, message header, flags |
| AlpcOpenSenderProcess / AlpcOpenSenderThread | handle output, port handle, message header, flags, desired access, object attributes |
| AlpcQueryMessage | port handle, message header, information class, output, capacity, optional return length |

VM reservation and view mapping request a native ZeroBits ceiling, then
independently verify the returned base and size before guest publication.
New reservations/views are released/unmapped on failed publication. The
ordinary commit-only, protection and free calls retain native NT mutation
semantics (a later guest copy fault does not undo a completed change).
Basic memory queries clip native ranges at the guest ceiling, and reject
aliased length/data outputs. This service bridge is not an isolation boundary:
native NT process-handle access checks govern remote process operations.
Large pages, physical mappings and other special allocation types are not
supported through the guest VM allocation/mapping subset.

ALPC port configuration queries return the effective normalized native
limits and QoS using RC95's existing port information class, converted to
guest units. Completion keys and ALPC section resource IDs zero-extend;
object handles sign-extend. Section registrations are not mapped views.
Sender lookup, impersonation and message token queries capture only the
message header; native ALPC still verifies the actual delivered request.

Only inline ALPC payloads are handled. The guest header is 24 bytes, the
native transport header is 40 bytes; the payload is copied without
interpreting application-specific structures. The native transport's 0x7fff
byte limit includes its header, so the largest supported guest message is
0x7fef bytes including its header. Short queued receives translate the required
size back to guest units without consuming the packet. A short synchronous reply is queued for a normal receive retry when inbound queue quota permits. If quota is exhausted the native send/receive reports that failure instead of pretending the reply was retained.

The bridge accepts the context-only message attributes supported by the
native transport, validates the mask and narrows opaque contexts without
truncation. The transport is asked for internal context tokens even when the
guest does not request them, allowing best-effort cancellation after a failed
guest output copy. An already-consumed message or an operation completed by
the peer cannot be rolled back. New handles are closed if guest publication
fails. A required server SID is captured into a bounded native buffer.
Self-relative security descriptors are captured in a bounded 4 KiB native buffer, with SID/ACL, offset, alignment and overlap validation. Absolute descriptors, out-of-line payloads, transferred handles and mapped views fail closed. Header-only ALPC release validates a delivered message ID and client ID before declining the request. Object-attribute QoS is now captured into native storage after validating its explicit 12-byte guest record, impersonation level, tracking mode and effective-only flag. Port QoS receives the same range checks.

## Process preparation

The opt-in experimental kernel path prepares PEB32/TEB32 space only for
i386 images on an AMD64 host. Allocation and quota accounting are owned by
process creation rather than by ProcessWow64Information queries; the VAD
charge includes the full paired structure. The kernel records metadata once
and distinguishes reserved guest space from an initialized and active guest.
The I/O compatibility predicate and query path do not mark a guest active.
The controlled provider below deliberately does not activate that process-wide metadata.
Enable the experimental kernel path using `-DRC95_WOW64_PREPARE_PROCESS=ON`
on AMD64; the default is OFF until general guest process startup is ready.
For that path, PEB32 is initialized after the native PEB, NLS is mapped under
the guest ceiling, and TEB32 is initialized using the paired PEB and only
representable stack addresses. Initialization failures do not publish a
successful TEB; paired VAD cleanup includes the guest allocation.

## Controlled compatibility execution

AMD64 NT6+ NTDLL additionally exports:

- `Rc95Wow64RunGuest(Entry, Parameter, Result)`: runs a trusted low-address
  x86 function with the private cdecl entry convention
  `uint32_t entry(uint32_t parameter, uint32_t service_gate, uint32_t teb32)`.
- `Rc95Wow64RunPe32(File, Parameter, Result)`: creates a native SEC_IMAGE
  section from an open file, verifies the PE32/i386 image and executable entry,
  runs the same private entry convention, and unmaps the section afterward.
  It supports import-free or explicitly supported NTDLL/Win32-importing, single-image PE32 executables, including bounded HIGHLOW
  base relocations (ABSOLUTE padding is accepted). It retries a high
  fallback mapping with a low reservation hint and restores page protection
  after each relocation. Other relocation types, page-crossing DWORDs,
  malformed blocks, unsupported imports, delay imports, CLR, load configuration, shared
  sections and writable executable sections fail closed.

The CPU provider uses architectural far transitions between the existing
RC95 GDT user selectors 0x23 (compatibility code) and 0x33 (native code).
A low-address RX gate, separate RW context and protected 128 KiB guest stack
preserve the native stack, nonvolatile registers, x87/SSE state, and restore
native execution on a near guest return. The guest may invoke the supplied
cdecl service gate (operation, 32-bit slot address, slot count); it performs
a native Windows-x64 calling-convention round trip into the existing WOW64
service dispatcher, including ALPC, and then resumes x86 code. The gate uses
architectural instruction encodings only; it does not reproduce Microsoft's
WOW64 switch routines. Thread-local execution is tracked in a locked registry;
nested invocation is rejected, and later entries can reap abandoned arenas
whose thread objects have terminated.

The AMD64 user exception dispatcher checks guest CS before native unwind.
It supports bounded first-chance x86 registration-chain SEH dispatch on a
separate guest exception stack. Unhandled/nested faults fall back to a
fixed-width RC95 result and return gate. The private result structure is
defined in rc95wow64.h; parameters retain the low bits of native values.

This remains a controlled trusted-code facility, **not a sandbox**. Guests
must preserve the segment-register contract, use a valid stack, return or
call the documented gate, and must not unmap or tamper with the runtime.
Each controlled process initializes a shared low-address PEB32 and per-thread TEB32
using the existing RC95 NDK declarations. TEB32 contains self, client IDs,
guest stack bounds, an empty exception chain, the PEB32 pointer, static
Unicode storage and empty TLS links. PEB32 contains version/subsystem
information, image base, an empty guest heap array, and only representable
NLS table pointers; native pointer-bearing structures are never copied.
The private current-thread-only `RC95_WOW64_THREAD_TEB32_CLASS` kernel request
binds the guest FS selector (0x53), with checked user addresses, and the
AMD64 scheduler restores or clears the compatibility descriptor on a
thread switch. The provider clears the binding before releasing the arena.
The third cdecl argument also carries TEB32 explicitly. Previously compiled
two-argument controlled guests can ignore the additional argument.

The controlled PEB now contains a normalized, independently allocated RC95
32-bit parameter block and a functional 1 MiB process heap. The parameter
packer snapshots native counted strings, current directory/drive entries,
representable handles, scalar startup settings, and a bounded double-NUL
environment block under the PEB lock. It accepts normalized or RC95
denormalized source strings, never aliases host pointers, preserves binary
RuntimeData and zero-pads strings. A PE32 image receives its file object's
NT path as the default image path and command line (empty if name lookup
fails); raw guest execution inherits the host parameters. Unrepresentable
handles are zero, and oversized/invalid data fails entry. No command-line
parsing or Win32 path conversion is implied.

The backed guest heap supports aligned allocation, zero initialization,
free with coalescing, size queries and reallocations (including in-place-only
and zeroing growth). PEB32.ProcessHeap and its process heap array identify
this RC95-private heap; it is not a Windows Rtl heap structure and is not
interchangeable with the native AMD64 heap or ordinary i386 NTDLL heap
functions. Allocations and parameters live until the controlled run ends.
The service gate captures the slots before dispatch and checks the active
thread and exact heap handle. Heap output slots must be outside the heap;
a user mapping changed concurrently after preflight can still cause a
publication fault. No automatic growth or concurrent heap ownership is
advertised.

| Controlled-run operation | Slots |
| --- | --- |
| QueryEnvironment | output RC95_WOW64_ENV32 |
| HeapAllocate | heap, flags, size, output pointer |
| HeapFree | heap, pointer |
| HeapReallocate | heap, pointer, flags, new size, output pointer |
| HeapSize | heap, pointer, output byte count |

QueryProcess with current-process pseudohandle returns this run's guest PEB.
Other process handles use the ordinary query path. Heap and environment
operations require the active guest gateway, not a direct native thunk call.
The opt-in kernel paired process-preparation path still needs a real guest
startup loader to initialize its own process parameters and heap.

There is no general guest DLL loader list or arbitrary Win32 DLL startup.
The primary and dependent guest workers share the PEB32, parameters, heap
and TLS allocation bitmap. Native ProcessWow64Information reports the
controlled PEB while any registered guest thread is active. Native ABI
selection remains unchanged: the AMD64 host still issues native calls.
Native dynamic-code policy and compatibility selectors are prerequisites.

## ABI v5 file, registry, process and import thunks

The import resolver accepts whitelisted name imports from ntdll.dll,
kernel32.dll, user32.dll and gdi32.dll in the PE32 image. A bounded import walk validates each descriptor, thunk and name and
patches the IAT using temporary non-executable writable protection, then
restores it. Generated x86 stdcall veneers capture the original argument
slots and invoke the native cdecl gate. They are emitted in the RX gate arena; FS-relative calls select the current
thread's gateway, including workers sharing the primary IAT. RC95's own
x86 syscall table also supports selected direct instruction interception;
arbitrary Windows service numbers are not assumed. Ordinals, bound imports,
other DLLs and unknown names fail closed. See imports.h.

| New operation | Slots |
| --- | --- |
| OpenFile / CreateFile | Standard x86 NtOpenFile (6) / NtCreateFile (11) slots |
| ReadFile / WriteFile | Standard x86 NtReadFile / NtWriteFile (9) slots |
| OpenKey / CreateKey | Standard x86 NtOpenKey (3) / NtCreateKey (7) slots |
| QueryValueKey / SetValueKey | Standard x86 NtQueryValueKey / NtSetValueKey (6) slots |
| DeleteValueKey / DeleteKey | Standard x86 (2 / 1) slots |
| FsRedirection | disable (0/1), prior disable state output |
| DelayExecution | alertable flag, pointer to 64-bit interval |
| QueryVirtualMemory | standard 6 slots, basic information only |
| QueryInformationProcess | standard 5 slots, current-process basic/WOW64 information only |

File I/O supports synchronous nonalertable transfers and scoped event-based
asynchronous reads/writes through the guest gate; native direct dispatch is
still synchronous. Transfer buffers are bounded to 1 MiB and native IOSBs
are converted to two 32-bit words. Guest EAs remain unsupported; see phases 18–20 for scoped I/O APC support; the scoped completion-port
association path is described in phase 14. Value queries support Basic/Full/Partial information with
bounded native staging and guest length conversion. Registry create/open
preserve native access checks. No rollback of completed file/registry
mutation is implied if publishing its output later fails.

The file namespace policy redirects canonical absolute NT paths under
SystemRoot/System32 (including the actual DOS-device boot system root) to
SysWOW64, supports a Sysnative alias, and preserves selected shared
subdirectories, including DriverStore. The per-thread disable state is restored by passing
the old value to FsRedirection (also exposed through the imported
RtlWow64EnableFsRedirectionEx veneer). Kernel- or object-manager-created
aliases, reparse points, relative handles and arbitrary Win32 calls are
not intercepted. Registry policy maps absolute HKLM Software paths to
Wow6432Node, except shared Classes and explicitly named Wow6432Node paths.
RC95 redirects Classes\CLSID, Interface and TypeLib to Classes\Wow6432Node;
the corresponding roots are initialized in hivewow64.inf.
KEY_WOW64_64KEY bypasses that policy; KEY_WOW64_32KEY selects it; both
together are rejected. Relative handles retain their physical view;
HKCU and other hives are unmodified. This is not the complete NT version
specific Windows registry reflection/redirection table or a security boundary.

The PEB32 has independently backed TLS/FLS bitmap descriptors and reserved
bits. Dynamic TLS allocation uses 63 inline slots and 1024 expansion slots
(slot 0 is reserved by RC95); free clears the corresponding slot across live workers.
The controlled runtime also implements thread-backed FLS (see phase 9).
The guest TEB tracks native last status and separate Win32 last error.

## Cross-build application startup and installer fallback

RC95_WOW64_APPLICATION_STARTUP is generated by CMake: AMD64 NT6+ with a
validated independently-built i386 guest NTDLL and a genuine cross compiler
(x86-hosted AMD64 MSVC or non-Windows-hosted GCC/Clang Windows compiler).
Native x64-hosted AMD64 Windows builds keep it OFF. The x64_x86 stage
produces the PE32 artifact, not the kernel. The Linux GCC and Clang AMD64
CI stages also build matching i386 guest NTDLLs in separate build directories.

With startup enabled, Kernel32 routes i386 PE executable creation, after
the original policy/architecture/subsystem checks, through the native
System32/wow64host.exe. It creates the host suspended, duplicates the
already-open image handle into the child without introducing broad handle
inheritance, verifies and patches the fixed-width handle field in the
child's native process parameters, then resumes unless CREATE_SUSPENDED
was requested. The original guest command line is preserved in the guest
parameter block. Unsupported guest DLL imports or malformed images fail with
the loader's status as the child exit code. Debug creation, token/job
substitution and extended startup attributes fail explicitly. The child is
a native host executing the RC95 private entry ABI, not a full Windows
WOW64 process; native process enumeration still sees the host executable.
Native WOW64 queries report identity only while the controlled environment
is registered, not during suspended native-host bootstrap.
The host also supports explicit execution via wow64host.exe --file <path>.

When an original NE Windows bootstrap named setup.exe/install.exe is
identified by a bounded resident/nonresident NE name record as InstallShield
with product version >= 5 or ACME Setup with version >= 2, Kernel32 selects
a sibling setup32.exe or acmsetup.exe respectively. The replacement must be
a PE32/PE32+ image and undergoes ordinary process creation checks, with the
original arguments carried over. This is a conservative media-supplied
replacement policy, not a shipped installer engine or arbitrary 16-bit
emulator. Unknown installers, absent replacements and unsupported PE32
dependencies are not silently emulated.

## Guest context API corrections

The RTL context helpers test the complete group mask, request CS to verify
that the target is actually in compatibility mode, preserve the unrequested
register groups, and no longer overwrite native-only registers with zeroes
on a partial set. Control, integer, unchanged selectors and debug-register
groups are supported for suspended guest targets. Arbitrary selector
changes and x87/extended/XSTATE requests fail explicitly until their
kernel-side marshaling exists. The current fixed-size native CONTEXT must
not be used to request variable-length XSTATE.

## Toolchain selection

The automatically computed CMake BOOL `RC95_WOW64_GUEST_BUILD` is ON for
an x64-hosted i386 target, OFF for native AMD64 and other combinations. For
MSVC/clang-cl, the Visual Studio toolset host architecture or
`VSCMD_ARG_HOST_ARCH` takes precedence over machine architecture; for
GCC/Clang the CMake host processor and target ARCH determine it. It is
recomputed every configuration so stale cache values cannot enable it in
an AMD64 build. NT6+ x86 guest builds stage separate ntdll.dll, kernel32.dll,
user32.dll and gdi32.dll under wow64-guest through the rc95_wow64_guest
build target, without replacing system32. The AMD64 native provider builds independently of this
guest-artifact flag. To package the separately produced i386 NTDLL on AMD64 NT6+, configure
`-DRC95_WOW64_GUEST_NTDLL=<path-to-wow64-guest/ntdll.dll>`. CMake checks
MZ, PE, i386 machine, PE32 optional header and DLL characteristics before
registering `reactos/syswow64/ntdll.dll` in both WIM manifests. The native
System32 NTDLL is unaffected. Optionally pass
`-DRC95_WOW64_GUEST_WIN32_DIR=<directory>` to validate and package all three
Win32 DLLs. These are cross-built artifacts, not DLLs initialized by the
controlled PE32 loader. Actual import execution uses the native veneers.

The MSVC AMD64 CI builds the matching guest in an independent x64_x86
(`amd64_x86`) job, uploads the artifact, and compiles the AMD64 OS with
the x86_amd64 cross compiler in a separate job. An x64_x86 compiler emits
i386 code, so it cannot compile an AMD64 kernel. Separate jobs avoid
mixing Visual Studio compiler environments. The CMake guest-build variable
is asserted ON in the guest job and OFF in the AMD64 job.

## Validation

The host tests compile the production thunk against a small mock native-call
interface and exercise its real conversion and dispatch paths. The mock does
not emulate SEH faults or test kernel transport scheduling.

    gcc -std=c11 -Wall -Wextra -Werror -O2 -fsanitize=undefined -I sdk/include dll/ntdll/wow64/tests/layout.c -o /tmp/wow64-layout
    /tmp/wow64-layout
    gcc -std=c11 -Wall -Wextra -Werror -O2 -fsanitize=undefined -I dll/ntdll/wow64/tests/host -I sdk/include dll/ntdll/wow64/thunk.c dll/ntdll/wow64/tests/bridge.c -o /tmp/wow64-bridge
    /tmp/wow64-bridge

The host gate test executes the actual generated gate on x86-64 Linux
using the same user CS selectors, verifies a native callback using the
Windows x64 calling convention, and routes an illegal-instruction signal
back to the native return gate. This does not emulate RC95's kernel exception
dispatcher or actual image loader.

    gcc -std=c11 -Wall -Wextra -Werror -O2 -I sdk/include dll/ntdll/wow64/tests/gate.c -o /tmp/wow64-gate
    /tmp/wow64-gate
    gcc -std=c11 -Wall -Wextra -Werror -O2 -fsanitize=undefined -I sdk/include dll/ntdll/wow64/tests/reloc.c -o /tmp/wow64-reloc
    /tmp/wow64-reloc
    gcc -std=c11 -Wall -Wextra -Werror -O2 -fsanitize=undefined -I sdk/include dll/ntdll/wow64/tests/environment.c -o /tmp/wow64-environment
    /tmp/wow64-environment
    gcc -std=c11 -Wall -Wextra -Werror -O2 -fsanitize=undefined -I sdk/include dll/ntdll/wow64/tests/policy.c -o /tmp/wow64-policy
    /tmp/wow64-policy
    cmake -P sdk/cmake/tests/wow64-toolchain.cmake
    python3 sdk/cmake/tests/wow64-image.py

The GitHub host workflow repeats all host tests with GCC and Clang. The actual
NT runtime integration tests are `ntdll_apitest Rc95Wow64` (AMD64 guest bridge)
and `ntdll_apitest NtAlpc` (both native architectures). The native WOW64 test
also checks FS-based TEB/PEB access, malformed binding requests, context flag
rejection and a PE32 image forced away from its preferred base. The Linux
gate test does not execute RC95's selector 0x53 or kernel scheduler path.

## Controlled runtime phase 7

- The root owns the executable image, process heap, parameters and PEB. Up to
  32 default-stack, immediate-start guest workers have private TEBs, stacks,
  gates and FS-redirection state. Their thread handles can be waited/closed.
  Primary return joins workers before releasing shared memory. Forced native
  termination can leave arenas pinned until process rundown; no general
  guest ExitProcess/TerminateThread teardown is promised.
- Kernel32 name veneers provide last error, identity, heap, TLS, thread,
  wait, sleep, standard handles, event-overlapped I/O and redirection APIs.
  User32/GDI32 veneers call a bounded subset of the native subsystem already
  loaded by wow64host from System32 (metrics, DCs, stock objects, pixels,
  device capabilities and captured MessageBoxW text). Arbitrary window
  procedures, messages, direct win32k syscalls and CSR startup are unsupported.
- The compatibility exception path recognizes INT 2E and faulting SYSENTER
  with RC95's generated x86 syscall ordinals and argument conventions; it
  resumes the guest with a marshalled result or INVALID_SYSTEM_SERVICE.
  AMD64 disables inherited firmware SYSENTER targets. AMD CSTAR SYSCALL
  fails closed without entering the debugger or native service table.
- Bounded first-chance SEH walks increasing registration addresses on the
  guest stack, dispatches cdecl handlers on a separate guest stack, and
  supports ContinueSearch/ContinueExecution with a narrowed CONTEXT and
  noncontinuable check. Nested/collided unwind, debugger interaction and full floating-point context editing remain unsupported.
- QueueUserAPC, SleepEx and WaitForSingleObjectEx use per-guest-thread
  bounded queues and native wake events. An x86 helper invokes callbacks
  in guest mode at alertable wait completion; it never submits an x86
  callback pointer to the native kernel. Only active same-root threads
  can receive these cooperative APCs. See phase 15 for the native-shaped guest APC services. Startup and arbitrary host-to-guest APC injection remain unsupported; phases 18–20 add cooperative I/O callbacks.
- Asynchronous file transfers stage native IOSBs, bounce buffers, file
  references and separate native/guest events. The completion worker
  copies output and signals the guest event only after publication.
  At most 16 requests of up to 1 MiB are outstanding per guest thread.
  Callers must retain distinct guest buffers, IOSBs and events until
  completion; cancellation and normal thread exit drain retained I/O.
  Phase 14 adds the file-backed IOCP path and event low-bit packet
  suppression. See phase 20 for cooperative I/O callbacks.
- Native ALPC reserve create/delete and guest marshalling use an opaque
  per-port resource token, bounded preallocated reusable packet storage
  and in-flight references. RC95_ALPC_MSGFLG_USE_RESERVE is an explicitly
  private RC95 flag; ordinary queue limits still apply.

## Runtime phase 8

The controlled PE32 loader accepts the public PE static TLS directory after
HIGHLOW relocation. It validates the address ranges, writable index and
executable callback locations, snapshots a template of at most 64 KiB, and
initializes a separate zero-filled TLS block and vector for each guest
thread. The executable uses static index zero; dynamic TLS slots remain
independent. Up to 32 TLS callbacks run through the RX compatibility gate,
with process attach/detach on the initial thread and thread attach/detach
on workers. Worker creation during initial process attachment is rejected;
guest faults terminate callback processing. This is a single-executable
implementation, not a general DLL loader or Windows loader-lock contract.

The private ALPC resource information class (0x10000) returns the same
fixed-width structure to native and guest callers, including live and
retired reservation counts, native capacity charges and section totals.

## Runtime phase 9

Guest KERNEL32 name veneers expose FlsAlloc, FlsGetValue, FlsSetValue and
FlsFree. Each controlled guest thread owns one private FLS value array;
the root shares its 127 allocatable indices, bitmap and callback table.
FlsFree atomically captures and clears the index across all live guest
threads and invokes captured non-null callbacks on the freeing guest
thread. The private gate helper has a bounded stack-local callback frame
so recursive frees do not overwrite a shared pending callback list.
Normal thread exit captures and clears each remaining value before
calling the corresponding x86 stdcall callback outside the shared lock.
Callbacks are suppressed after a guest fault, force-terminated threads
cannot execute exit callbacks, and setting values during exit cleanup is
rejected. Fibers and their switching semantics, arbitrary Windows FLS
internals and per-fiber loader integration remain unimplemented.

## Runtime phase 10

The bridge queries and sets the private fixed-width ALPC receive-queue
policy (0x10001). Native queue counts, byte charges and policy limits
are identical in native and guest requests: do not convert them to
guest-header units. The existing ALPC message-size marshalling remains
unchanged. See the kernel ALPC documentation for listener-wide limits.

## Runtime phase 11

The guest syscall table and restricted NTDLL imports now route NtCreateEvent,
NtOpenEvent, NtSetEvent, NtResetEvent, NtClearEvent, NtQueryEvent,
NtCreateSemaphore, NtOpenSemaphore, NtReleaseSemaphore, NtQuerySemaphore
and NtWaitForMultipleObjects through native object-manager and dispatcher
calls. Capture object attributes using the existing 32-bit capture path;
signed semaphore counts, event type and Boolean arguments are validated,
and handle publication rolls back on failure. Basic event/semaphore query
layouts contain only 32-bit fields. Wait captures up to 64 guest handle
slots and an optional signed 64-bit timeout before conversion. Wait status
indices and alert results are returned unchanged. The RC95 x86
WaitForMultipleObjects32 ordinal uses the same capture path.
Ordinary import stubs are compacted and APC-capable veneers
retain the larger slots; at phase 11 all fit on the original RX gate page (expanded to two pages in phase 45). The
appended native operations bypass the existing Win32-only dispatch range.

## Runtime phase 12

NtCreateIoCompletion, NtOpenIoCompletion, NtQueryIoCompletion,
NtSetIoCompletion and NtRemoveIoCompletion are exposed through the same
guest call paths. Manual completion packets and ALPC completion
notifications are supported. Keys and contexts are opaque unsigned 32-bit
values, never sign-extended handles. The completion IOSB is narrowed only
after checking size and both opaque fields; timeout/APC status does not
publish outputs. Independent output slots must not alias and are
preflighted before dequeue. A mixed native packet with unrepresentable
values is consumed by the native remove syscall but fails guest publication
with STATUS_INTEGER_OVERFLOW (it is not truncated or reordered by requeue).
ALPC notification byte counts remain native sizes. Phase 14 extends this
with file association and an explicit guest-format kernel completion path;
no native bounce-buffer or request pointer is returned to x86.

## Runtime phase 13

The bridge queries and sets the RC95-private outstanding ALPC request
policy (0x10002). Unlike queued-message accounting, these charges remain
while a delivered request retains sender resources. Endpoints are charged
for their submitted requests and the listener is charged for requests in
both directions on all its channels. The fixed-width query/set layout
needs no pointer or byte-size conversion.

## Runtime phase 14: file-backed completion ports

The NtSetInformationFile veneer accepts only FileCompletionInformation
(public two-pointer layout, 8 bytes for PE32); handle widening, unsigned
key conversion, IOSB narrowing and preflight are performed before native
association. The normal I/O manager validates the file object, rejects
synchronous files and repeat associations, and references the IOCP object
with its usual modify-access check. The association follows the file object,
not a user-mode handle-index table.

For asynchronous NtReadFile/NtWriteFile (including event-only requests since phase 25),
the provider passes the validated guest buffer and a private tagged guest
IOSB address. The AMD64 WOW64-enabled kernel checks user mode, active guest
process, exact tag, 4-byte alignment and a full 8-byte guest range, rejects
synchronous objects and I/O callbacks, strips the tag and sets a private
per-IRP layout flag. The completion routine publishes information then
status before event signaling or queuing a real kernel IOCP packet.
The old heuristic treating the initial contents of a native IOSB as a
guest pointer is removed. Native untagged IOSBs remain native, including
those used by a guest runtime's own native services.

The gate retains the issuing file and a private native completion event
until native completion. The worker never rereads the guest IOSB or buffer
after IOCP consumption; they may already be reused. Optional guest events
are signaled by the worker and can lag the IOCP packet. The previous event-only bounce path is retained for synchronous nonalertable
file objects; asynchronous files now use the tagged guest IOSB. Win32 overlapped read/write uses OVERLAPPED as the unsigned
completion context and masks the event low bit (set bit suppresses the
packet). No-event GetOverlappedResult waits remain unsupported. Phases 18–20 extend control I/O, cancellation and cooperative callbacks as described below. A caller
must retain its direct buffers/IOSB until the native I/O is completed.
Cancellation still follows the issuing thread/file-object semantics of
NtCancelIoFile; the cancellation result is preflighted before issuing it.
The private IOSB tag is RC95-specific, not a Windows system-call ABI.

## Runtime phase 15: native-shaped guest APCs

NtQueueApcThread queues three unsigned guest arguments to an active
same-root guest thread after checking THREAD_SET_CONTEXT and native thread
identity using a stable duplicated handle. The same bounded FIFO holds
one-argument Win32 APCs. The x86 dispatcher captures a stack-local
five-word frame and calls the proper stdcall arity, preserving the wait
result and stack. Native-shaped alertable NtWaitForSingleObject,
NtWaitForMultipleObjects (WaitAny up to 63 handles), NtDelayExecution and
NtTestAlert check the cooperative event, preserve object/abandoned wait
indices and dispatch via import veneers or the x86 raw-syscall continuation.
NtTestAlert returns success after draining guest callbacks. Multi-object
alertable WaitAll and 64-object alertable WaitAny fail closed; nonalertable
waits retain their previous 64-handle support. This is cooperative
same-process guest APC delivery, not arbitrary native-to-guest APC injection,
early/startup APCs or full Windows alert semantics.

## Runtime phases 16–17: ALPC reply state

The bridge queries/sets RC95-private reply accounting (port class 0x10003)
and queries retained request state (message class 0x10000). The payloads are
fixed-width; bytes describe native inline packets without PE32 header
conversion. The reply byte limit is distinct from both queued-message
limits and outstanding-request counts. The request state snapshots only
live channel waiters whose message and client IDs match, not historical
message records; see the kernel transport documentation.

## Runtime phases 18–20: control I/O, cancellation and callbacks (historical baseline)

ABI 10 appends NtDeviceIoControlFile/NtFsControlFile (10 slots), scoped
NtCancelIoFileEx (3 slots), and four private ALPC capability operations.
Earlier private operation IDs and NT service numbers are unchanged. Only
METHOD_BUFFERED control codes with input/output lengths up to 1 MiB are
forwarded. The synchronous nonalertable path snapshots input and stages
output, checks the result length, and publishes the two-word guest IOSB.
The async provider uses the existing per-IRP guest layout and retained
file/event lifetime, including optional IOCP context. The generic bridge
does not translate pointers or architecture-specific fields inside opaque
control buffers; callers must use compatible payload layouts. Direct and
neither methods are intentionally unsupported.

The native cancellation subset initiates cancellation on the issuing native
thread and matching file object; an optional IOSB selects an exact IRP,
rather than cancelling unrelated requests. The provider resolves a guest
IOSB to the retained native shadow or stripped guest address, and refuses
specific cancellation when no record is retained. A null selector cancels
matching requests on the issuing thread. No process-wide or cross-thread
CancelIoFileEx semantics, and no guarantee that cancellation wins a race
with normal completion. The result is not a completion barrier.

For asynchronous files, a nonzero guest APC routine reserves a FIFO slot
before submission. The kernel rejects the APC-tagged IOSB on a synchronous
file or a file already associated with a completion port. The private
worker waits for native completion and enqueues the three guest arguments
(APC context, guest IOSB, zero reserved); it never calls i386 code directly
or reads completed guest storage. Callbacks run cooperatively at the
supported guest alertable wait/test-alert boundaries, not as arbitrary
native APCs. Guest buffers and IOSB must remain valid through delivery.
Duplicate in-flight IOSB identities on one issuing run are rejected;
records remain retained until the completion worker is reaped. Forced
termination, cross-thread cancellation and comprehensive I/O APC ordering
still need native target validation.

## Runtime phases 21–24: ALPC registered sections and one-shot grants

The following **RC95-private** syscalls are available via the native-shaped
guest veneers and raw syscall mapping:

| Operation | Guest slots |
| --- | --- |
| NtRc95AlpcOpenPortSection | port, unsigned section ID, access, handle output |
| NtRc95AlpcOfferHandle | port, context attribute, object handle, access |
| NtRc95AlpcRedeemHandle | port, delivered message header, access, handle output |
| NtRc95AlpcRevokeHandle | port, context attribute |

The section capability creates an ordinary access-checked section handle
for the process that registered it; existing native section mapping
operations can then map below the guest address ceiling. Registration
deletion is independent of opened handles or memory-manager views.
Port information class 0x10004 returns/sets a fixed 16-byte section
accounting policy. Message information class 0x10001 returns a fixed
12-byte grant snapshot. The explicit grants are opt-in on all three ports,
limited to one object per retained request, and one-shot; the kernel
checks sender handle rights and recipient access, with rollback of a
handle whose guest publication fails. No Windows ALPC handle-attribute
layout or automatic cross-process mapped-view mechanism is implied.
See the ALPC kernel README for quota and grant details.

## Runtime phases 25–27: cross-thread cancellation, direct controls and rundown

The native NtCancelIoFileEx service now indexes user read/write/device-
control/filesystem-control IRPs by referenced request process, file object
and IOSB address. Entries are inserted before dispatch, retired when
IoCompleteRequest begins, and covered by the cancel spin lock: cancellation
claims the driver's cancel routine under that lock and follows the normal
driver ownership protocol. It never traverses a foreign thread IRP list.
An all-request cancel is bounded to the sequence existing when the call
starts. Allocation failure and services not using this registry retain
the issuing-thread fallback; an IRP whose completion is intercepted and
reissued by a driver is not automatically re-registered. Cancellation
remains an initiation, not a completion barrier.

All true asynchronous guest file requests use the actual guest IOSB
identity, even event-only I/O. Thus cancellation on another guest thread
can use the stripped guest address without sharing native shadow pointers.
Synchronous bounce buffers still have issuing-run shadow identities and
do not provide general cross-thread guest cancellation. Concurrent reuse
of the same guest IOSB is unsupported.

METHOD_IN_DIRECT and METHOD_OUT_DIRECT join METHOD_BUFFERED in the generic
control subset (1 MiB per buffer); METHOD_NEITHER remains unsupported.
The kernel locks direct pages using the existing native MDL path. For
synchronous controls the staging buffer preserves the direct buffer's
initial contents; the read-only IN_DIRECT buffer is not copied back and
OUT_DIRECT publishes the reported bytes. This is for architecture-neutral
payloads only: pointer-bearing driver data, direct-buffer side effects
outside the reported length and protocol-specific layouts are not generally
marshalled.

The provider verifies the private completion event independently of the
completion worker's thread state, including after a worker is killed.
Abandoned guest IRP cleanup signals the native private event only after
buffer/MDL teardown and does not write guest memory from the wrong
process. APC publication avoids waiting indefinitely on an abandoned
per-run queue lock after the guest thread exits. Root memory is retained
while a descendant or unresolved request still owns it; outstanding
image-backed buffers retain the PE32 mapping until process exit rather
than risking address reuse. Unresolved submissions can therefore retain
memory conservatively, and the global user-mode membership/shared locks
are not robust against arbitrary thread termination. Normal teardown
still waits for completion and releases mappings.

## Runtime phases 28–31: ALPC capabilities and Win32 veneers

ABI 11 appends the private ALPC operations below, plus NtDuplicateObject
and controlled kernel32 CancelIoEx, DeviceIoControl and DuplicateHandle.

| Operation | Guest slots |
| --- | --- |
| NtRc95AlpcOfferSection | port, context, unsigned section ID, access |
| NtRc95AlpcRevokeSecurity | port, context |
| NtRc95AlpcAckCompletion | port, journal head sequence |
| NtDuplicateObject | source process, source handle, current-process pseudo handle, output, access, attributes, options |

Registered sections can be granted directly to an opted-in peer and
redeemed through the phase-23 grant mechanism as ordinary section handles.
Deletion of the registration no longer strands listener quota after
endpoint disconnect; independent granted handles or views have normal
object/memory-manager lifetime. The sender can retire the request's
impersonation snapshot before the receiver takes a reference.
Port information class 0x10005 snapshots a 32-byte private completion
notification journal. Acknowledge-by-sequence removes a hint only, never
an ALPC message, and overflow does not prevent actual queue delivery.

Current-process duplicate publication is preflighted and rolls back the
new handle on copy/narrowing failure; source close (if requested) remains
a native side effect. Arbitrary remote destination processes and
same-attributes duplication are not accepted. The new Win32 veneers
marshal OVERLAPPED control I/O, cancellation and handle duplication;
they do not load arbitrary guest DLLs or implement Win32k/CSR/RPC
protocols. Operation IDs beyond 127 use a full 32-bit PUSH immediate,
with bounded per-veneer sizes. Old operation IDs and service slots remain
unchanged.

## Runtime phases 32–37: atomic requests, completion snapshots and metadata

ABI 12 appends operation IDs (no previous ID or native service ordinal is
renumbered). The new native services are exposed by both the restricted
PE32 import veneers and the RC95 x86 syscall-instruction dispatcher.

| Phase | Operations |
| --- | --- |
| 32 | NtRc95AlpcSendWithGrant (eight send/receive slots, grant handle, access, policy) |
| 33 | NtRc95AlpcQueryCompletions (port, records, capacity, count output), NtRc95AlpcAckCompletions (port, head sequence, count) |
| 34 | NtRc95AlpcCreateCompletionSnapshot (port, section handle output) |
| 35 | NtQueryInformationFile, NtQueryVolumeInformationFile, NtQueryDirectoryFile |
| 36 | NtEnumerateKey, NtEnumerateValueKey, NtQueryKey |
| 37 | NtFlushBuffersFile and additional NtSetInformationFile classes |

Atomic grants apply only to requests (asynchronous LPC_REQUEST or
synchronous request); the grant is attached before the receiver can
dequeue the message. Grant handle and access must both be present or
absent. RC95_ALPC_SEND_NO_IMPERSONATION omits the static client
impersonation context from the outset without suppressing independent
sender identity. The ordinary send service is unchanged. Completion
batches contain at most 32 fixed-width 16-byte records; querying never
acknowledges. A snapshot section contains a 528-byte versioned,
point-in-time structure and zero padding, mapped by the ordinary
section API with read access only. The handle is independent of the port
lifetime; failed guest handle publication closes it. It is not a live
Windows ALPC completion list.

File information permits architecture-neutral Basic, Standard,
Internal, EA, Access, Name, Position, Mode, Alignment, AlternateName
and NetworkOpen records. Volume information allows Volume, Size, Device,
Attribute and FullSize. Directory enumeration supports only
FileNamesInformation on a nonalertable synchronous file handle, with no
event or APC; search patterns are captured as counted names, not paths.
SetInformationFile additionally accepts Basic, Position, Allocation,
EndOfFile and Disposition, using fixed-size native staging; completion
association retains its explicit 32-to-64-bit conversion. Flush uses a
native IOSB. A stable duplicate pins the file for each staged call,
the IOSB is preflighted, lengths and output overlaps are checked, and
native byte counts are bounded before guest publication. State changes
or directory cursor movement cannot be rolled back if the caller
concurrently unmaps its output.

Registry calls operate on the already-selected key view. EnumerateKey
allows Basic/Node/Full; QueryKey also allows Name and Cached;
EnumerateValueKey allows Basic/Full/Partial. QueryValueKey uses the same
bounded output and count policy; query, set and delete value names are
snapshotted without path redirection. Pointer-bearing and unverified
layouts, Align64 classes, and arbitrary directory information classes
are rejected. Metadata staging is bounded to 1 MiB.

The host layout and mock-service regressions exercise all new slot
counts, import capacity, wrapping/stale completion acknowledgement,
grant forwarding, handle rollback, invalid overlap, overreported
lengths and unsupported I/O modes. The native NtAlpc test additionally
checks immediate grant visibility, suppression of impersonation,
read-only snapshot mapping and immutable snapshot contents after
acknowledgement. Native VM/target compiler testing remains necessary.

## Runtime phases 38–45: live notifications and process/thread integration

ABI 13 appends ten guest operation IDs and one RC95-private native syscall.
Existing guest IDs, native service ordinals and earlier structure layouts
are unchanged.

| Phase | Implementation |
| --- | --- |
| 38 | NtRc95AlpcOpenCompletionList: opt-in read-only live completion journal |
| 39 | RC95_ALPC_SEND_SECTION_GRANT: atomic registered-section request grants |
| 40 | NtQueryInformationProcess and NtQueryInformationThread: bounded fixed-width queries |
| 41 | NtOpenProcess and NtOpenThread: captured OBJECT_ATTRIBUTES32 and CLIENT_ID32 |
| 42 | NtQueryDirectoryFile: tagged asynchronous FileNamesInformation, event/APC/IOCP and cancellation routing |
| 43 | Filesystem GLOBAL?? and per-user COM registry view selection |
| 44 | Kernel32 OpenProcess, OpenThread, GetExitCodeProcess, GetExitCodeThread, FlushFileBuffers and GetFileSizeEx veneers |
| 45 | Two-page RX guest import arena, separate RW state page and relocated TLS/FLS/SEH references |

The private live completion list has a 536-byte pointer-free header and
record array, with an even/odd generation counter. Readers must sample
an even generation, read with acquire ordering, and verify that the
generation is unchanged. Acknowledgement still uses the ordinary
sequence-checked journal services. The same read-only maximum-protection
section backing is used for the immutable version-1 snapshot. A section
grant uses a registered section ID (not a process handle) when the new
policy bit is set. Both are deliberately RC95-private contracts, not
claims of binary compatibility with the Windows ALPC completion ring.

Process basic queries require a registered guest PEB32; thread basic
queries require a registered guest TEB32 and use a private kernel
information class. Native PEB/TEB pointers are not truncated into guest
records. Supported additional classes are ProcessWow64Information,
ProcessTimes, ProcessHandleCount, ProcessSessionInformation and
ThreadTimes. IDs that cannot be represented in 32 bits fail; affinity
masks are narrowed to the available guest width. Handle-open requests
capture the guest IDs and object attributes and roll back a native handle
if guest publication fails. Named process/thread opens are not supported.

Asynchronous directory queries use the existing kernel IOSB tagging and
guest request ownership; only FileNamesInformation is enabled, with a
1 MiB limit, a captured counted search name, disjoint guest output/IOSB
ranges and separate native completion event. Cancellation tracks the
directory IRP alongside read/write/control IRPs. Arbitrary directory
record classes and complete Windows APC semantics remain unsupported.

Filesystem redirection recognizes the GLOBAL?? DOS-device namespace.
Selected CLSID, Interface and TypeLib subtrees in both per-user Classes
forms are redirected to Wow6432Node; shared subtrees and explicit native
views remain unchanged. An explicit registry view selector on a
relative key open is rejected rather than silently selecting the wrong
view. This is a bounded redirection policy, not full registry reflection.

The extended import arena preserves W^X separation and existing veneer
entry IDs. Host tests cover second-page veneer relocation, new syscall
argument layouts, process/thread query and open contracts, ALPC fixed-width
lists and grant forwarding, and redirection. Native tests add live
completion protection, acknowledgement and disconnect checks, guest
thread basic information and asynchronous directory completion. The
native tests require a target build/VM; host tests alone do not validate
kernel mapping, multithreaded I/O or Windows ABI behavior.

## Runtime phases 46–55: section authority, memory and context operations

ABI 14 appends 26 guest operations and three RC95-private native service
ordinals without renumbering earlier slots.

| Phase | Implemented work |
| --- | --- |
| 46 | Read-only ALPC registration authority and NtRc95AlpcQueryPortSection |
| 47 | NtRc95AlpcRevokeRequestCapabilities: atomic retirement of unclaimed grant and/or impersonation snapshot |
| 48 | NtRc95AlpcCloseCompletionList: freeze a live mirror and release its kernel writer; retain quota until cleanup |
| 49 | NtFlushInstructionCache, NtLockVirtualMemory, NtUnlockVirtualMemory, NtFlushVirtualMemory and NtQuerySection marshalling |
| 50 | NtSuspendThread and NtResumeThread with optional 32-bit previous suspend count |
| 51 | NtGetContextThread/NtSetContextThread through the RC95 RTL compatibility-context helpers |
| 52 | Kernel32 VirtualAlloc, VirtualFree, VirtualProtect, VirtualQuery, FlushInstructionCache, SuspendThread and ResumeThread |
| 53 | User32 GetDesktopWindow, GetClientRect, GetWindowRect, GetCursorPos; Gdi32 SetPixel |
| 54 | Fixed-width process/thread priority-boost queries and selected scalar setters |
| 55 | VM status propagation, output preflight, native/host regressions and ABI/veneer validation |

The new ALPC interfaces retain unsigned registration IDs in the guest
bridge. A read-only registration permits only QUERY and MAP_READ
authority through this transport even when the imported section itself
is writable. Explicit completion-list retirement freezes the previous
generation and section, without acknowledging journal records. The
next open can create a separate live mirror. Revocation flags retire
any selected still-unclaimed request capabilities under the same
transport lock; previously claimed handles and impersonation references
are unaffected. See the kernel ALPC documentation for details.

Memory calls capture guest base/size slots, preflight both output words,
validate page-rounded ranges below the guest ceiling and use native
SIZE_T staging. SectionBasicInformation is converted into a 16-byte
record with a checked 32-bit base, attributes and two 32-bit size words;
SectionImageInformation and other unverified classes are rejected.
The instruction cache service accepts NULL/zero for a whole-cache
request. Working-set locks validate MAP_PROCESS/MAP_SYSTEM and retain
the native access/privilege checks. FlushVirtualMemory has a real
marshalling path but the current ARM3 backing implementation is still
unimplemented: the service now reports STATUS_NOT_IMPLEMENTED rather
than advertising false success. Unlock propagates the existing native
operation's actual status. Output preflight cannot prevent concurrent
guest unmap after a state-changing native operation.

Context get/set captures the public fixed-size WOW64_CONTEXT, duplicates
the target handle, verifies registered guest thread identity and
rejects self-context changes. The bridge takes and balances an
additional native suspension around the RTL call. It therefore requires
query/context/suspend-resume access, and the target must actually be in
AMD64 compatibility mode when captured; a native-mode gate frame is
not fabricated as a guest context. Existing RTL restrictions apply
(control, integer, debug and unchanged segment state only). x87/SSE,
XSAVE and arbitrary native-mode suspended guest state remain unsupported.
Callers must coordinate debugger operations; a competing resume or
force-termination of a manipulating thread is not made atomic by this
user-mode bridge.

Selected thread setters allow Priority, BasePriority, AffinityMask and
PriorityBoost, and selected process setters allow AffinityMask,
PriorityBoost and DefaultHardErrorMode. Affinity and RC95 native thread
boost widths are converted explicitly. Private registration, token,
arbitrary pointer-bearing or unknown classes are never forwarded.
ProcessPriorityBoost, ProcessDefaultHardErrorMode and ThreadPriorityBoost
queries return fixed-width ULONG records.

The Win32 virtual-memory and thread wrappers reuse the checked native
operations. USER/GDI additions use scalar handles and staged 32-bit
RECT/POINT coordinates, not guest window procedures or native pointers.
The two-page RX import arena remains sufficient. Full Win32k, CSR,
message pump, window creation, loader startup and general Windows
debugger behavior are still outside this controlled subset.

Host validation includes new slot counts and service mapping, unsigned
registration IDs, section query overflow, overlapping VM outputs,
native flush error propagation, affinity widening and balanced
context suspension including an error path and self rejection. Native
NtAlpc tests add read-only imported-section authority, combined request
capability revocation and mirror close/reopen; Rc95Wow64 adds cache
flush and section basic queries. The native regressions require target
build and VM validation. No Windows-private ABI equivalence is claimed.

## Phases 56–60: managed views and synchronization

ABI 15 appends twelve guest operations and three RC95-private native
service ordinals, leaving earlier values unchanged.

| Phase | Implemented work |
| --- | --- |
| 56 | ARM3 pagefile mapping identity and atomic identity-checked unmap |
| 57 | Owner-scoped ALPC managed section view map/query/delete and bounded retirement |
| 58 | Fixed 24-byte guest view records, import and syscall routing, stable-handle rollback |
| 59 | Native mutant create/open/query/release and callback-free timer create/open/query/set/cancel |
| 60 | Host and native regression coverage, ABI and lifecycle documentation |

A managed view is a distinct RC95-private resource, not an ordinary
section handle or a Windows ALPC data-view attribute. Map accepts an
owner's committed pagefile-backed registration and read-only or
read-write protection; the MM selects a noninherited low address.
The guest output is preflighted and staged, and a duplicated port
handle remains valid through the copy/rollback. Native registration
and view IDs are unsigned 32-bit values. Explicit deletion, section
retirement and disconnect cannot unmap an unrelated replacement VAD,
even when it mapped the same section at the same address.

MutantBasicInformation uses an eight-byte x86 record. TimerBasicInformation
uses a sixteen-byte x86 record with explicitly zeroed padding. Mutation
and query paths check widths, lengths, output overlap and guest address
ranges. Timer previous-state output is one byte; a timer's signed 64-bit
due time and signed period are captured before the native call. Guest
timer APC routine/context pointers are rejected, not passed into native
execution. MutantOwnerInformation and other unverified information classes
are likewise rejected. Named objects reuse the checked OBJECT_ATTRIBUTES
translation; no new kernel32 mutex/timer veneers are implied.

Host regressions exercise native service mapping, malformed view output
rollback, guest address rejection, mutex state and timer padding/boolean
widths. Native NtAlpc adds managed view registration, protection, manual
unmap/address reuse, and section deletion retirement checks. The latter
requires an actual target OS build and execution; host mocks do not prove
MM, scheduler, or teardown behavior.

## Phases 61–71: explicit security, grant acceptance and timing

ABI 16 appends twelve guest operations and six RC95-private native
service ordinals without changing earlier values.

| Phase | Implemented work |
| --- | --- |
| 61 | Bounded client security-context registration and query |
| 62 | Thread/effective-token identity and modification-ID validation |
| 63 | Revocation/deletion, outstanding-request retirement and disconnect cleanup |
| 64 | Atomic explicit-security request submission |
| 65 | Fixed-width security context guest marshalling and import/syscall routing |
| 66 | Receiver-owned section registration directly from a one-shot grant |
| 67 | Guest section-grant marshalling and managed-view output validation |
| 68 | Nonalertable native signal-and-wait without a split signal/wait race |
| 69 | System time, performance counter, timer resolution and zero-argument native yield |
| 70 | Separate process and kernel timer-resolution vote accounting |
| 71 | Native/host regressions, error propagation and documentation |

Security registrations use a fixed 16-byte metadata record and an
unsigned ID, not an impersonation token handle. Creation uses a stable
operation-owned duplicate for guest copy-fault rollback; query, revoke
and deletion are scoped to the creating process. Attachment to a
request additionally requires the creating thread and unchanged
captured effective token/modified ID. Explicit submission is a separate
nine-slot operation; it reuses the existing inline message/context
conversion and cancellation rules. A blocking send deliberately does
not duplicate the port handle across the wait: last-handle close must
remain capable of disconnecting the channel.

A delivered section grant can be accepted directly into a registration
on the receiving communication endpoint. The 16-byte result describes
the new registration with attenuated access, not a sender's virtual
address. The receiver can map it using ABI 15 managed views. A failed
guest result copy retires the new registration using an operation-owned
duplicate. The grant is one-shot after claim even if subsequent access,
quota or output checks fail. Both map and query paths now validate
returned managed view metadata before exposing it to the guest.

NtSignalAndWaitForSingleObject is supported for nonalertable calls only;
the atomic native operation is never split. Alertable signal-and-wait
needs further guest APC integration. NtQuerySystemTime,
NtQueryPerformanceCounter, NtQueryTimerResolution and
NtSetTimerResolution use staged fixed-width outputs with overlap and
access preflight. The timer-resolution-not-set status still returns its
native actual-resolution output. NtYieldExecution is specifically
recognized as a zero-argument native operation. The timer resolution
kernel fix counts one vote per process and one aggregate kernel vote;
repeated sets cannot leak references, and an unregistered process
cannot release another caller's vote. The smallest applied increment
is retained until the final vote is released; this is not a per-vote
minimum recomputation implementation.

Host tests cover the new operation counts, unsigned context IDs, security
record state, invalid flags, grant attenuation/rollback, 64-bit clock
results, overlapping outputs, native status preservation and zero-argument
dispatch. Native NtAlpc tests exercise same-process wrong-thread and
changed-token rejection, quota, receiver impersonation, revocation,
direct section acceptance and read-only managed mapping. Native Timer
adds output-fault accounting coverage. Target kernel execution, actual
cross-process stress, guest timer APCs, full x87/SSE contexts and Windows
public-ABI verification remain necessary.

## Remaining work for general 32-bit applications

- Full Windows-style process/thread startup, arbitrary native-to-guest APC delivery, complete
  unwind/SEH and context APIs, and comprehensive thread teardown.
- General guest bootstrap/loader and DLL initialization, Windows-compatible
  i386 heap and parameter semantics, NLS fallback, general multi-module TLS,
  fibers and full SysWOW64 initialization.
- Guest syscall dispatch coverage (additional memory services, process/thread,
  wider file/IOCP coverage, full I/O APC and cancellation semantics, additional synchronization, Win32k, CSR, and other pointer-bearing
  structures), complete filesystem/registry redirection, context APIs and debugger
  integration.
- Complete ALPC features: standard shared-view negotiation and handle/security message attributes,
  Windows-compatible mapped completion rings and RPC/COM integration; payload-specific marshaling
  belongs to each protocol rather than this generic transport.
- Real NT target builds with GCC, MSVC and Clang, boot/guest execution and
  Windows public-ABI conformance testing.

The default native build does not enable BUILD_WOW64_ENABLED or automatic PE32 startup. Cross-built media can launch the controlled subset; the staged guest NTDLL is not yet initialized as a full Windows-compatible loader.
