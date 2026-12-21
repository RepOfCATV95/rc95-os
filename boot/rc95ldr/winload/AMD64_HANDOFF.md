# RC95LDR native AMD64 final handoff

This implementation adds the final AMD64 transfer primitive while reusing the
existing BIOS, UEFI, WINLOAD, native-preparation, memory-map and module
infrastructure. It does not define a new loader-block ABI.

## Shared WINLOAD contract

Cold-boot preparation continues through
`Rc95LdrPrepareNativeLoaderBlock`. The selected OS profile owns construction
of its loader block and metadata. The resulting
`RC95LDR_KERNEL_HANDOFF_CONTEXT` is validated with
`Rc95LdrValidateKernelHandoff` before the firmware callback is entered.

The appended `ExitFirmwareAndValidatedHandoff` platform callback receives the
complete mutable handoff. AMD64 must use this callback; WINLOAD will not fall
back to the older entry-point/loader-block-only callback for AMD64. Existing
i386 providers retain the original callback and module handoff ABI.

## BIOS

The AMD64 BIOS startup binds
`Rc95LdrBiosAmd64TransferHandoff` when the caller has not supplied a
provider-specific validated callback. The BIOS provider must already have
entered long mode, completed its provider-owned transition, and ensured that
the target address space maps the handoff frame, stack, kernel, HAL and loader
block. No legacy BIOS interrupt is invoked by the final transfer.

## UEFI

`Rc95LdrUefiAmd64ValidatedHandoff` is the WINLOAD callback adapter.
Its `RC95LDR_UEFI_AMD64_HANDOFF_CONTEXT` must be embedded in the platform
provider's composite context and contain the validated image context plus a
preallocated, identity-mapped final memory-map buffer.

The provider initializes `RC95LDR_UEFI_AMD64_HANDOFF_CONTEXT` with
`Rc95LdrUefiInitializeAmd64HandoffContext` before WINLOAD starts. This
allocates a 256-KiB EFI_LOADER_DATA buffer and records its exact physical extent
in the provider-wide `RC95LDR_NATIVE_ALLOCATION_SET`. The same allocation set
must track every native allocation made by that provider; WINLOAD publishes
the complete set into `RC95LDR_NATIVE_PREPARE_REQUEST` so the final OS memory
map reserves the buffer.

The UEFI startup record carries that context in
`FirmwareHandoffContext`. `Rc95LdrUefiWinloadEntry` copies the platform
record, invokes `Rc95LdrUefiBindAmd64Handoff`, and dispatches the full context
through the dedicated `ExitFirmwareContext` slot. This does not overwrite
the ordinary platform context used by filesystem, allocation and preparation
callbacks. An optional idempotent quiesce callback can be attached with
`Rc95LdrUefiSetAmd64HandoffQuiesce`; it closes provider-owned file/protocol
handles before the final memory-map capture. No boot-service calls are made
between the final GetMemoryMap and ExitBootServices. If WINLOAD returns before
ExitBootServices succeeds, the entry releases the preallocated map pages and
removes them from the allocation ledger.

The UEFI frontend attaches it with the single provider call
`Rc95LdrUefiAttachAmd64HandoffContext(&Image, &NativeAllocations, &Startup, &FinalHandoff)`.
The platform's allocation callbacks and native-preparation request builder
must use that same `NativeAllocations` ledger for every loader-owned
allocation; WINLOAD overwrites the request's allocation list with this
authoritative ledger and rejects an untracked/missing UEFI map allocation.
The startup record and handoff context must remain alive until
`Rc95LdrUefiWinloadEntry` returns (which happens only on a pre-exit failure).

The adapter reuses `Rc95LdrUefiExitBootServices`: it captures the final map,
retries a stale map key as that helper specifies, calls ExitBootServices,
publishes the final map/system-table/runtime-service addresses into the
handoff, validates the completed context again, and transfers. Once
ExitBootServices succeeds, any validation/transfer failure is fatal and
halts; it never attempts to return to dead boot services. The map buffer must
be reserved before this callback and must remain mapped under the target CR3.

## Native AMD64 executable imports

The BIOS and UEFI native RC95 configurations use the same WINLOAD image
transaction. PE32+ DIR64 relocation arithmetic uses the full unsigned
64-bit base difference, including relocation from a high canonical preferred
base into the final kernel virtual mapping. PE parsing and import binding use
the physical backing while export addresses and relocation values are virtual. WINLOAD stages an import-bearing
kernel only when the linked RC95 native builder owns the transaction and no
external import resolver is installed. The builder maps the HAL against the
kernel's export table, loads the imported kdcom.dll and bootvid.dll from
SystemRoot's system32 directory against the kernel and HAL exports, then
binds the staged kernel against the attested base-module set before
constructing the loader block or page tables. The support DLLs are load-order
modules, not boot-start drivers, and may have a zero entry point.

The resolver accepts exact export names and ordinals and matches imported
module basenames case-insensitively. AMD64 boot-start drivers can import from
the base modules and previously loaded drivers. Bounded named and ordinal export forwarders resolve through the admitted
module set. The provider scans boot-driver imports for known system support
libraries before binding the drivers. Missing modules, malformed tables,
forwarder cycles and dependencies outside the admitted set fail closed. An explicitly supplied platform resolver retains
precedence. No staged kernel is handed off after a failed import binding.

The PE host tests exercise high/low canonical-base relocation, bidirectional
kernel/HAL imports, ordinal lookup and invalid export/import rejection.
These tests do not replace full AMD64 BIOS, UEFI, WIM and installed-system
boot validation.

## AMD64 transfer preconditions

`Rc95LdrAmd64TransferKernel` always calls
`Rc95LdrValidateKernelHandoff` before entering assembly. It additionally
checks canonical addresses, CR3 alignment, register-frame layout/alignment,
the kernel entry and loader-block argument, and stack bounds/alignment.
Compile-time offset checks keep the C register frame synchronized with the
assembly offsets.

The assembly disables interrupts, loads the supplied CR3, switches to the
prepared stack, restores the prepared general-purpose register image, and
transfers to the validated RIP. The register-frame RSP is a 16-byte-aligned
stack top; the actual x64 C entry observes RSP = top - 40, including a
32-byte home area and a fatal return target. RC95-OS replaces the firmware
GDT with its kernel-owned GDT/TSS and explicitly reloads CS, DS, ES, SS and TR
during BSP initialization. It installs its IDT before CPU probing; the BIOS
transition GDT does not contain the kernel's TSS descriptor. The frame, stack, kernel and loader block must all be
mapped by the new page tables. The transfer stub does not construct a PCR,
PRCB, page tables, HAL, hive, metadata or any OS loader block.

## OS-family separation and compatibility

The assembly transfer code is architecture-only. The C adapter invokes the
RC95-specific loader-block translator only for the native AMD64 BIOS high-half
contract; it does not reinterpret Windows NT legacy or modern Windows blocks.
Those remain the responsibility of their existing WINLOAD profile and
native-preparation paths. In particular, RC95-OS preparation remains distinct
from Windows NT preparation. The R95M module handoff ABI and i386 BIOS/UEFI
entry paths are unchanged.



## AMD64 boot verification and remaining address-space work

The RC95 baseline AMD64 root contains the NT recursive PML4 slot 0x1ed and a
zeroed, supervisor-writable, non-executable shared-data page at
0xfffff78000000000 (NX when supported). The shared page is backed by the
reserved page-table arena. Noncanonical images and collisions with the
recursive slot are rejected.

An ISO-level execution test is available independently of the host
preparation tests:

    python boot/rc95ldr/tests/amd64_bios_kernel_execution_tests.py bootcd.iso --map <matching-rc95ldr.map>

It boots the ISO with legacy BIOS, stops at the real transfer callback and
then at the dynamically resolved kernel entry, and verifies CR3, RCX, RSP
and the fatal return target. QEMU and GDB are required. An entry pass is not
a full kernel or Setup boot pass.

The native AMD64 BIOS baseline provider places kernel, HAL, support libraries
and boot-driver images at 0xfffff80000000000 + physical address (below 4 GiB).
The physical backing remains accessible to the loader until the final CR3
switch. The baseline page tables map the PE sections with section permissions,
and map retained loader data and stack at supervisor-only high aliases. Page
table storage uses the recursive mapping; raw WIM/ramdisk backing and physical
memory descriptors retain their physical addresses.

Before transfer, the RC95 loader-block translator validates the low pointer
graph and all required extents, translates NT list links, module/driver
references, strings, hardware configuration tree, NLS and ARC metadata, and
sets the high-half format flag. The transfer frame uses the high loader-block
argument and stack. The kernel consumes the same validated ABI; the kernel can
clear its user-half PXEs without losing those aliases. A custom page-table
provider and the UEFI path retain their existing address-space contract.

Rebuild the loader and kernel together when enabling this contract. Host
tests cover pointer conversion, relocation and the high mapping after removal
of low PXEs; the BIOS ISO-level test additionally requires high RIP, RCX and
RSP. Full kernel initialization and Setup still require an actual VM boot.


## BIOS native preparation scratch

The native AMD64 BIOS executable supplies an image-resident
`RC95LDR_NATIVE_PREPARE_RESULT` workspace through WINLOAD's platform
contract. The Stage-1 B95I payload reservation already protects that storage.
It is bookkeeping used only before transfer, not the separately allocated
kernel loader block, memory descriptors, page tables, stack or register
frame. WINLOAD initializes it for each cold preparation and never passes
it to the firmware page-free callback. UEFI and callers without this
workspace still allocate the preparation result through their platform.

The native-dispatch screen's stage 9, detail 0x204 identifies failure to
allocate the dynamic preparation-result extent. This request was 0x1e000
bytes in the supplied December 19 MSVC AMD64 image. A malformed supplied
workspace reports detail 0x20f instead. The image-resident scratch removes
that dynamic allocation from the production AMD64 BIOS path without
weakening allocation attestation for any kernel-owned object.


## Support-library reservations and hardware-tree ABI

The final memory map reserves zero-role executable dependency modules (such
as kdcom.dll and bootvid.dll) as LoaderBootDriver memory, including their
allocation tails. Their load-order entries remain dependencies, not entries
in the boot-driver list. Previously the reservation pass skipped these
modules while the page-table builder mapped them; the shared RC95 validator
then rejected the free-memory descriptors during the final BIOS transfer
(detail 0x20b). The regression builds that invalid block, verifies rejection,
then publishes a corrected memory map and successfully translates the graph.

The shared RC95 loader-block ABI is now version 3. Its hardware tree uses the
native CONFIGURATION_COMPONENT_DATA layout (parent/child/sibling first,
followed by the ARC component and configuration-data pointer), including
native-width pointers. The kernel directly consumes ConfigurationRoot, so
the prior field ordering was incompatible with its tree walkers. Kernel
compile-time offset checks and host layout tests enforce the contract.

WINLOAD also validates the complete low-address RC95 AMD64 BIOS loader-block
graph after final preparation and before the firmware transfer callback.
Detail 0x210 identifies a graph/final-memory-map rejection; 0x20b remains a
failure returned by the subsequent transfer callback. A clean rebuild of
both RC95LDR and NTOSKRNL is required.

## Native machine metadata and precise graph diagnostics

The production BIOS image starts with a zeroed provider input and no
pre-populated BaseInput. The automatic BaseInput set Architecture from
native pointer width but omitted the COFF MachineType. HAL and dependency
loaders tolerated zero, so preparation completed, then the shared block
validator rejected the AMD64 header (detail 0x210). The December 19 MSVC
BIOS image confirms that the validator compares the field against 0x8664.

Both provider entry paths now normalize missing machine metadata before
using it (AMD64 0x8664, I386 0x014c), reject explicitly conflicting values,
and the RC95 block builder refuses to serialize an inconsistent x86 header.
The embedded AMD64 NT architecture union remains zero; it is not the
outer header MachineType. This change does not alter the wire layout.

The graph validator now reports exact native-dispatch details from 0x211
through 0x228 (see the shared loaderblock.h). For module, memory and driver
record failures the upper 16 bits hold the one-based record index. For
example 0x00040223 denotes the fourth module missing reserved backing.
0x213 denotes an invalid machine/architecture pairing; 0x228 denotes an
inconsistent embedded kernel block. Existing boolean validation and
pointer translation remain fail-closed. No kernel ABI version change
is necessary for these diagnostics.
