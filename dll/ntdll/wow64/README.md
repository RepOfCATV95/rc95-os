# RC95 WOW64 — syscall veneers, namespace policy and controlled startup, phase 6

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
ABI version 6 adds the fixed-width ALPC resource accounting query. Version 5 appends selected Win32, APC, SEH, cancellation and ALPC resource reserve operations without renumbering earlier slots.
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
slots and invoke the native cdecl gate. They are emitted in the RX gate page; FS-relative calls select the current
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
are converted to two 32-bit words. Guest I/O APCs, EAs and completion-port
association are not supported. Value queries support Basic/Full/Partial information with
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
FLS callbacks are not implemented.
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
  can receive these cooperative APCs. Native APC interception, I/O APCs
  and startup APCs are not implemented.
- Asynchronous file transfers stage native IOSBs, bounce buffers, file
  references and separate native/guest events. The completion worker
  copies output and signals the guest event only after publication.
  At most 16 requests of up to 1 MiB are outstanding per guest thread.
  Callers must retain distinct guest buffers, IOSBs and events until
  completion; cancellation and normal thread exit drain retained I/O.
  Overlapped Win32 calls require an explicit event without low-bit flags;
  IOCP and APC completions remain unsupported.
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

## Remaining work for general 32-bit applications

- Full Windows-style process/thread startup, native APC delivery, complete
  unwind/SEH and context APIs, and comprehensive thread teardown.
- General guest bootstrap/loader and DLL initialization, Windows-compatible
  i386 heap and parameter semantics, NLS fallback, general multi-module TLS,
  FLS and full SysWOW64 initialization.
- Guest syscall dispatch coverage (additional memory services, process/thread,
  IOCP/I/O APC marshalling, synchronization, Win32k, CSR, and other pointer-bearing
  structures), complete filesystem/registry redirection, context APIs and debugger
  integration.
- Complete ALPC features: shared sections/views, handle/security attributes,
  completion lists and RPC/COM integration; payload-specific marshaling
  belongs to each protocol rather than this generic transport.
- Real NT target builds with GCC, MSVC and Clang, boot/guest execution and
  Windows public-ABI conformance testing.

The default native build does not enable BUILD_WOW64_ENABLED or automatic PE32 startup. Cross-built media can launch the controlled subset; the staged guest NTDLL is not yet initialized as a full Windows-compatible loader.
