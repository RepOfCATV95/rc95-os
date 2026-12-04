# AMD64 BIOS transition bridge contract

## Status

The native BIOS interrupt gateway is currently implemented only for i386.
The AMD64 build has an AMD64 entry/handoff path, but it does **not** yet have
an AMD64 BIOS interrupt bridge. The initial low-memory workspace layout,
E820-based placement selector, transactional map/reserve helper, active
page-table walker, and fixed CPU save-image layout are implemented. They are not yet wired into a
native provider or transition assembly. The
AMD64 platform provider must remain unavailable until the complete transition
and return-path validation described here are implemented and tested.

This is an intentional fail-closed boundary. Do not route AMD64 calls through
`arch/i386/gateway.S`, `arch/i386/gateway.c`, or the i386 startup gateway.
Those files require 32-bit protected mode with paging disabled, fixed 32-bit
selectors, a 32-bit stack, and fixed low-memory state. Those assumptions are
not valid for an AMD64 caller executing in IA-32e long mode.

## AMD64 entry bridge state discipline

The current AMD64 C-entry bridge is not the BIOS interrupt transition island.
It only establishes a private C stack and calls the startup coordinator while
the processor remains in long mode. Even at this entry boundary it must not
silently alter the caller's interrupt or direction-flag state.

Both MASM and GAS entry implementations now save RFLAGS before executing
`CLI` and `CLD`, run the C coordinator with interrupts disabled and the
direction flag clear, and restore the exact saved RFLAGS on both the valid
return path and the rejected-magic path. The saved flags live on the original
caller stack; the private 32 KiB C stack remains separate. The Windows x64
nonvolatile-register and shadow-space requirements remain in force.

This closes an entry-state leak; it does not implement the long-mode-to-real-
mode BIOS transition, nor does it make BIOS interrupts callable from long
mode. That remains a separate implementation gate above.

## Required execution model

An AMD64 caller remains a long-mode caller before and after every BIOS call.
The bridge temporarily enters a dedicated real-mode execution island, invokes
the requested IVT service there, then restores the original long-mode CPU
execution context. It is not a VM86 implementation and does not expose the
i386 thunk as an AMD64 service.

The transition island must be separately linked/relocated for a physical
address below 1 MiB. Its code, descriptors, stack, interrupt packet, and
transition data must occupy explicitly reserved low memory. Every byte used
while paging is disabled must be addressable by physical address, and the
bridge must validate that the caller's page-table configuration permits the
required transition and return mappings before changing processor mode.

## Initial low-memory workspace contract

The first AMD64 workspace contract is now represented by
`rc95ldrbiosamd64bridge.h` and validated by `amd64bridge.c`. The
`Rc95LdrBiosAmd64ValidatePageTables` walker now checks the live paging context
(CR0.PG, CR4.PAE/LA57, EFER.LMA/NXE, CR3, and physical/virtual address widths).
It walks both aliases page by page, supports 4-/5-level paging, 1-GiB/2-MiB
large pages and 4-KiB PTEs (including the leaf PAT bit), checks effective
writable/executable permissions, and rejects reserved address bits. The platform maps page-table pages through explicit
callbacks; this code never treats a C pointer as a physical address. It defines one
32-KiB, page-aligned physical extent below the VGA aperture, with workspace
descriptor version 2 and this fixed layout. The 4-KiB state page begins with the 256-byte
`RC95LDR_BIOS_AMD64_CPU_STATE` save image, whose register, control-register,
segment, descriptor-table, and CMOS-index offsets are asserted by tests. The
host regression target `rc95ldr_bios_amd64_workspace_tests`
checks the layout arithmetic, CPU save-image size and offsets,
4-/5-level page walks, rejection of 1-GiB/2-MiB aliases that cannot separate code/data permissions, 4-KiB executable/RW-NX mappings,
physical-page mismatches, reserved PTE bits (including NX without EFER.NXE),
CR3 physical-width violations, large-page PAT acceptance and reserved
large-page address-bit rejection, top-down selection across
unordered E820 descriptors, reservation avoidance, mapping validation and
rollback, E820 rejection, overlap rejection, and idempotent reservation:

| Offset | Size | Purpose |
| --- | ---: | --- |
| `0x0000` | 4 KiB | RT64 long-mode transition image |
| `0x1000` | 4 KiB | 16-bit BIOS service island |
| `0x2000` | 4 KiB | Dedicated transition/real-mode stack |
| `0x3000` | 4 KiB | GDT/IDT and descriptor scratch |
| `0x4000` | 4 KiB | BIOS register packet and call data |
| `0x5000` | 4 KiB | Saved long-mode CPU state |
| `0x6000` | 8 KiB | Reserved transition metadata |

The physical base and long-mode virtual mapping are separate fields. The
validator does not infer identity mapping. Before accepting the workspace it
checks the exact extent and version, page alignment, the conventional-memory
bounds `[0x20000, 0xA0000)`, full coverage by one E820 type-1 range, and
overlap against existing memory reservations. It then records the entire
extent as `LoaderMemoryData`. Exact repeat reservation is idempotent.

The 16-bit real-mode service island is now present as parallel MASM and
GAS sources under `arch/amd64/island.S` and
`arch/amd64/gas/island.S`. The AMD64 build creates a separately linked flat
binary, `rc95ldr_bios_amd64_island.bin`, using ML/asm16 on MSVC and an ELF32
`.code16` object plus objcopy on GAS builds. Assembly-time checks pin the
entry at offset `0`, the post-BIOS return point at `0x400`, and the complete
image below the 4-KiB service-island page limit; the build also rejects empty,
truncated, or oversized images. Both dialects consume the shared packet and
register offsets from `rc95ldrbiosamd64abi.h`.

The island's real-mode contract is deliberately narrow: the future transition
trampoline must enter with CS and ES set to the workspace segment, DS zero,
SS:SP set to the reserved workspace stack (`SS=workspace segment`,
`SP=0x3000`), and DI pointing at the packet page (offset `0x4000`). CS
uses the island segment at workspace offset `0x1000`; ES uses the workspace
segment so packet offsets remain workspace-relative. It resolves the requested IVT vector, marshals the 32-bit
BIOS GPR/segment image, synthesizes the software-INT IRET frame, invokes the
handler, captures returned registers/flags, writes them back to the packet,
and far-returns to the transition's 16-bit continuation. Both assembler
implementations prepare the handler's IF/TF state before restoring the final
BIOS input GPRs, so the temporary use of AX cannot corrupt the requested EAX
value; `amd64_bios_island_source_tests.py` guards this ordering in both
sources. The code and scratch area use CS-relative references, so the image
can be copied to the workspace without internal relocations.

The synthetic IRET frame preserves the requested input EFLAGS, including
IF and TF, so the BIOS handler's IRET has normal software-INT return semantics.
The island's first return-continuation operation saves the returned flags with
PUSHFD, then executes CLI and stores the saved flags directly to CS-relative
scratch without clobbering a BIOS output GPR. This leaves the BIOS-returned
EFLAGS intact in the packet, including CF, IF, and TF, while keeping maskable
interrupts disabled during the subsequent register/segment snapshot. As with
a normal IRET, an interrupt or single-step trap may be recognized at the
architectural return boundary before the continuation executes. The AMD64
transition is responsible for restoring the caller's original long-mode
RFLAGS from the separately captured CPU-state image; the BIOS packet contains
the BIOS-visible result flags, not the caller's original machine-state flags.
NMI handling remains governed by the separate CMOS/NMI lifecycle policy.

**This is not yet a complete AMD64 BIOS bridge.** The 64-bit-to-compatibility-
mode-to-real-mode entry, the reverse transition, CPU-state save/restore, and
the native invocation wrapper are not implemented or connected. The island
must not be called directly from long mode, and the AMD64 provider remains
disabled. The platform must still supply correct `MapLowMemory` and
`ValidateMapping` implementations.
`ValidateMapping` should invoke the page-table walker using live CR0/CR3/CR4/
EFER values and callbacks that safely map the physical pages containing the
page tables. The helper does not create page tables or read control registers
itself. It also does not copy/relocate the transition island or invoke BIOS
interrupts. The AMD64 provider remains disabled until those
operations and both assembly dialects are implemented and validated. In
particular, a non-null `VirtualBase` is a mapping-callback result, not proof
that the active CR3 retains the mapping required by the transition.

## Transition packet ABI

The C/assembly handoff now has a versioned
`RC95LDR_BIOS_AMD64_TRANSITION_PACKET` definition. Its signature is `RB64`,
version is 1, and its fixed 120-byte layout is checked by the host regression
test. The assembler-safe `include/rc95ldrbiosamd64abi.h` file contains only
preprocessor constants for every packet and saved-state field offset, so it
can be included by C, GAS, and the MASM-preprocessed sources without pulling
C structure declarations into an assembler. `amd64bridge.c` has C99
compile-time offset/size assertions against those constants; a C layout
change therefore fails compilation instead of silently desynchronizing the
assembly contract. Both native entry sources also check the packet header,
register-image boundaries, and CPU-state offsets/sizes at assembly time. The
reserved packet and CPU-state fields are included in the C layout checks.
The `bios_amd64_workspace_tests` host regression now checks every packet,
register-image, and CPU-state field offset against the shared constants, in
addition to the C compile-time assertions. The first 80 bytes are
assembler-visible metadata; the existing 40-byte
`RC95LDR_BIOS_REGISTERS` image begins at offset 80. Address members are
physical addresses, not C virtual pointers. Island entry and return members
are offsets from the island's physical base.

The portable `Rc95LdrBiosAmd64ValidateTransitionPacket` helper now checks
signature, exact version and size, supported flags, reserved bytes, workspace
bounds, and every fixed physical slot (island, stack, descriptors, state, and
inline register image). It rejects out-of-island entry/return offsets before
any assembly is called. Host tests cover valid packets and malformed signatures, structure sizes,
versions, flags, every reserved byte, each fixed physical slot, entry and
return offsets (including equal offsets), and out-of-range workspaces.
This remains packet validation only; it does not perform a mode transition.

The AMD64 MASM/GAS call adapters now capture the full 256-byte CPU-state
image and invoke the separate RT64 entry. They still do not implement the
long-mode/compatibility-mode/real-mode transition, and the RT64 entry remains
fail-stop. The C orchestration wrapper is still a placeholder. The provider
remains unavailable, and the packet must not be used to enter firmware until
the transition/return path and emulator validation are complete.

## State preservation

Before leaving long mode, save (at minimum):

- all general-purpose registers and the caller's RSP/RFLAGS;
- Windows x64 nonvolatile XMM6-XMM15, MXCSR, and the x87 control word;
- CS, SS, DS, ES, FS, GS, FS/GS base state where applicable;
- CR0, CR2, CR3, CR4, EFER, and relevant XCR0 state if the bridge uses it;
- GDTR and IDTR, plus the descriptor selectors needed for the transition;
- the caller's interrupt-enable state and the bridge's NMI-mask/RTC-index
  bookkeeping.

The original page tables must remain intact. The transition must not silently
replace CR3 with an unrelated identity-map root or assume that arbitrary
loader virtual addresses are physical addresses. The bridge uses its reserved
low-memory island while paging is disabled, then reinstates the saved paging
configuration and performs a far transfer to the original 64-bit execution
context.

The real-mode interrupt packet uses the existing
`RC95LDR_BIOS_REGISTERS` layout and `RC95LDR_BIOS_SERVICES` callback ABI.
Capture the BIOS-returned general/segment registers and carry flag before
restoring the caller's machine context. Keep the existing i386 implementation
and the public service-table ABI unchanged.

Preserve CPU execution state, not the external world: BIOS calls may
intentionally change video mode, disk state, keyboard state, or other device
state. Do not roll back such firmware side effects as part of CPU restoration.

## Transition invariants

1. Validate CPU long-mode capability, paging mode, physical-address width,
   descriptor limits, and low-memory reservations before the first call.
2. Enter the transition with maskable interrupts controlled and NMI handling
   explicitly accounted for. Do not leave NMI masked after either success or
   a recoverable failure.
3. Use valid 64-bit, 32-bit compatibility, and 16-bit descriptors. The
   long-mode exit/return sequence must follow the processor-defined ordering
   for clearing and restoring IA-32e enablement and paging.
4. Use a dedicated real-mode stack and preserve the caller's stack untouched.
5. Restore the original GDT/IDT, segment state, CR0/CR3/CR4/EFER, stack,
   registers, and flags on every return path.
6. Reject re-entry unless the implementation explicitly supports nested calls.
   The first implementation should be non-reentrant and serialize calls.
7. On any pre-transition validation failure, return without changing CPU
   mode. Once a transition has begun, any unrecoverable restoration failure
   must halt/fail-stop rather than return with a partially restored machine.

## Implementation gates

The AMD64 provider may be enabled only after all of these exist:

- AMD64-specific transition assembly for both supported assembler dialects;
- a C wrapper that validates and owns the transition workspace and marshals
  the existing register packet;
- reservation integration for the complete low-memory island;
- mode and state validation before each transition (or a validated immutable
  setup token whose invariants cannot be invalidated);
- unit/source-contract tests for packet marshalling, rejection paths,
  register/flag preservation, and non-reentrancy;
- emulator validation exercising multiple BIOS interrupts and checking that
  long mode, paging, CR3, descriptor tables, stack, and nonvolatile registers
  are unchanged on return.

The current AMD64 entry routine alone does not satisfy these gates. In
particular, entering `Rc95LdrBiosEntryMain` in long mode is not evidence that
BIOS INT services are available from that environment.
