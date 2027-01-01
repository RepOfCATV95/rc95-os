# Multiprocessor hibernation: snapshot and resume prerequisites

This work prepares the multiprocessor save/resume path. It deliberately does
not advertise working SMP S4 until the HAL and native firmware resume
backends can perform the complete transfer. Version 4 remains a uniprocessor
contract; version 5 now defines the processor-table serialization contract.

## Processor rendezvous

`hibersmp.c` supplies a separate PASSIVE_LEVEL preparation and teardown
stage for the x86/x64 SMP kernel. The initiating thread must be pinned to
logical processor zero. Each enabled application processor has a dedicated,
pinned system thread that remains schedulable during storage preparation.
The active processor mask must be dense and include the BSP, and must
continue to match the captured processor count.

After the BSP raises its IRQL and disables interrupts, the park operation
wakes the AP workers. Each captures its control state, FPU state, xAPIC ID
and live kernel continuation, then publishes its parked phase with an
interlocked operation. Arrival and park polls are bounded. The release
operation is nonblocking; teardown waits for every created thread to exit
before freeing the context. A partial thread-creation failure or timeout
releases all participants, including workers that have not started yet.

The internal `PopHiberSystemHandlerEx` transaction now prepares, parks,
serializes and restarts these workers. It requires a pinned BSP in the system
process, a polled dump stack and a prepared nonblocking final S4 callback.
An unsuccessful or returning callback revokes and flushes the commit before
releasing any AP; revocation failure bugchecks. Production reporting and the
ordinary handler still reject SMP until a hardware backend is bound.

## Memory capture while the other processors are parked

The polled image writer now reserves its range list, serialization buffer,
compression scratch space and private physical mapping window before
capturing processor state. The private window uses CPU-local TLB invalidation
and the RAM PFN cache attributes instead of the cross-CPU shootdowns and
system-PTE allocation in `MmMapIoSpace`. Filesystem-mediated writes retain
the ordinary mapping path and must not be used while APs are parked.

The window is inaccessible to other CPUs by contract (its virtual address
is private to the writer). Clear every reserved slot on resume: the page
containing its PTEs might have been written while a mapping was active.
Release its reservation and allocations at PASSIVE_LEVEL. The SMP transaction
also owns a contiguous, cached restore island below 0x2f000000, sized for the
16 MiB code/table prefix and 77 bytes of relocation metadata per RAM page.
It excludes that physical allocation from serialization independently of driver
discard registrations, and frees it after abort or resume. Reservation failure
rejects the transaction before capture.

A hibernation file being present does not prove that the processor
configuration can resume it. SystemS4 reporting therefore uses the
support predicate rather than the existence of an allocated hiberfile.

## Loader topology

`Rc95LdrValidateHiberProcessorTopology` compares the ordered saved processor
identities (BSP first) with enabled ACPI MADT/MPS xAPIC identities independently
of firmware enumeration order. It rejects a different BSP, missing, added,
or duplicate APIC IDs, broadcast IDs, x2APIC, and a changed local APIC base.
Disabled hotplug entries are not considered active processors. The version-4
reader still rejects non-UP, unknown flags and nonzero
reserved fields before writing any restored memory.

## Version 5 processor table and commit protocol

The shared private format is defined in `sdk/include/reactos/hibersmpformat.h`.
The native version-4 header layout is unchanged. Version 5 uses flag
0x40 instead of the UP flag; its Reserved field contains the length of
the processor table at HeaderSize. PayloadSize includes the table and
all memory chunks; PageCount counts only RAM pages. The table contains a
40-byte header (version, size, record size, CPU count, BSP xAPIC ID, LAPIC
physical base, CRC-32) and Count-1 fixed 2080-byte records in logical CPU
order. Each record contains APIC ID, logical index, native
KPROCESSOR_STATE, packed 512-byte FXSAVE state, lengths, flags, CRC-32,
and zeroed unused bytes. BSP state remains in the primary header. No
pointers to temporary serialization buffers are part of the wire format
(native CPU registers may of course contain saved virtual addresses).
This private ABI is self-defined; it is not a Windows hiberfile format.

The rendezvous allocates the table at PASSIVE_LEVEL and encodes it only
while all APs are parked. V5 rejects x2APIC, APIC base mismatch,
non-FXSAVE and OSXSAVE captures, and IA-32 PAE. The internal
`PopHiberSerializeSmpSnapshot` entry consumes this table and uses the
prepared polled memory writer. It invalidates and flushes the initial
header before overwriting payload, writes CPU records, then RAM chunks,
flushes payload before setting IMAGE_COMPLETE, and flushes the final
header. It attempts to revoke the commit on write/flush failure. The
caller must prevent power-off on failure (including failed invalidation)
and own the BSP/AP lifecycle and pre-capture preparation.

## Native firmware read-only preflight

The BIOS provider binds its E820 memory descriptors and ACPI/MPS table
mapping, and the UEFI provider binds its captured firmware descriptors
and configuration-table addresses. The shared topology reader checks
ACPI/MPS checksums without probing PCI BARs, compares the enabled APIC
set and the CPUID BSP identity, and rejects ambiguous default MPS
configurations. The existing firmware parser limits topology to 32
entries even though the disk format can represent 64.

The reader uses the selected volume's scoped file provider instead of its
inactive firmware fallback callbacks. The native WINLOAD entry promotes
persistent RC95 boot requests to InspectOnly when both inspection
callbacks are present; WIM/SDI boot is excluded. Missing or uncommitted
hiberfiles allow cold boot. A committed image is inspected and blocks
automatic cold boot, including when inspection succeeds, unless a certified
final handoff is bound or the saved image is explicitly discarded.

Inspection checks the v5 prefix, firmware topology, complete compressed
RAM chunk stream, sorted nonoverlapping ranges, checksums, BSP resume
flag/root, and saved instruction/stack mappings for BSP and all APs.
It accepts preallocated bytes beyond the declared payload. Historical
RAM may overlap live loader/boot-services pages during this read-only
pass; these checks do NOT grant writable restore-window access.
Inspection never maps or restores physical RAM and never exits firmware.
A separate staged native path can decode into firmware-owned RAM; the legacy
in-place v5 restore remains prohibited. Staging now preflights equal saved
CR3 and disabled IF across BSP/AP records before constructing the copy plan.

## HAL interrupt state and scheduler gate

The APIC HAL registers private versioned callbacks with the kernel,
without extending the public HAL dispatch table. Each parked CPU saves
its xAPIC base, identity/version, destination/priority/spurious registers,
LVTs, timer divider and counts in the resident rendezvous allocation
(which is captured by the RAM image). The I/O APIC shadow already in
resident HAL memory is checked against hardware, including pending
delivery/remote IRR and firmware-owned SMI routes. Unsupported LAPIC
modes, active pending/in-service interrupt state, and timer deadline
mode are rejected. Extended AMD LVTs, x2APIC, and pending IRQ replay
are not implemented.

After restored RAM and architectural AP startup become available, the
BSP coordinator stages the shared I/O routes masked and restores its
local APIC masked. The restarted AP continuation must already have
its saved PCR/GS, stack, and page tables; it restores control/MSR/FPU
state and local APIC routing, then acknowledges. The BSP waits for every
AP, orders local timer/LVT activation, waits for each activation
acknowledgement, restores shared I/O APIC destinations and unmasks saved
routes, then releases the scheduler gate. No AP may lower IRQL and
restore IF before the final gate. Timeouts or controller failures
prevent release. This is distinct from the normal live thaw/abort path.
The HAL now has distinct i386 and AMD64 resume entries for already-started
AP identities. The BSP serializes INIT/SIPI against the shared low page,
clones the active paging hierarchy, and waits for the parked thread's
Restored acknowledgement before reusing the page. The AP first moves into
resident HAL code, loads its saved CR3, descriptor tables, TSS/LDT, stack,
PCR selectors/GS base, CR8 on AMD64, and saved register/flags frame, then
returns via IRET. The parked thread completes MSR/FPU and local APIC
restoration. A timeout stops the AP and bugchecks; cold startup counts
are untouched. The BSP resume branch consumes the resident rendezvous
pointer serialized by the v5 writer and releases it after the scheduler
barrier. These paths remain unavailable to production S4 until a platform-specific
final S4 callback and firmware isolation are certified and validated.

## Remaining activation requirements

1. Bind certified DMA/NMI and firmware-runtime isolation in both native
   firmware providers. Exact-address arena allocation, compact staging,
   overlap-aware relocation and the final handoff entry points are present;
   the data allocation still requires a contiguous pool of nonzero pages.
2. Extend preflight to validate descriptor tables, saved architectural MSRs,
   memory-layout identity and per-CPU capability compatibility. Validate
   actual SIPI/IRET execution, including APIC reset state.
3. Bind the prepared final S4 backend to production power transitions.
   Device preparation no longer sends S4 to the system power FDO before
   image commitment; the SMP transaction abort path durably revokes an
   image before releasing APs. The hardware-specific final callback must
   not require normal power IRPs or scheduling.
4. Test complete S4 cycles under BIOS and UEFI on i386 and AMD64 with 1, 2,
   4 and more CPUs, topology changes, storage failure, rendezvous timeout,
   S4 failure, and repeated hibernate/resume. PAE and XSAVE remain gated.

Host tests cover the processor-set/phase policy, topology comparison and
malformed version-4 CPU contract rejection, v5 encoded-prefix
round trips, scoped file preflight, malformed RAM/AP execution mapping,
firmware range coverage, overlap/cycle/zero-fill relocation, read-only arena
layout discovery, and scheduler gate policy. These do not execute privileged
kernel or HAL instructions, and are not evidence of a successful S4 cycle.
