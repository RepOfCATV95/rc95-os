# AMD64 BIOS transition bridge contract

## Status

The i386 BIOS gateway remains i386-only and is never used by AMD64 code. AMD64 has
its own bridge: workspace placement, the page-table walker, the CPU save image,
the platform call adapters, the RT64 transition image (long mode -> compatibility
-> 32-bit protected -> 16-bit protected -> real mode -> BIOS island and back), the
C orchestration wrapper, and the provider that exposes it as the ordinary
`RC95LDR_BIOS_SERVICES` are implemented (`amd64bridge.c`, `amd64transition.c`,
`amd64provider.c`, `amd64platform.c`, `arch/amd64/gas/transition_image.S`).
See "AMD64 BIOS bridge provider" below for the contract, the result protocol,
the environments that are rejected, and how this is validated.

Do not route AMD64 calls through `arch/i386/gateway.S`, `arch/i386/gateway.c`,
or the i386 startup gateway. Those files require 32-bit protected mode with
paging disabled, fixed 32-bit selectors, a 32-bit stack, and fixed low-memory
state, none of which hold for an AMD64 caller executing in IA-32e long mode.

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
overlap against existing memory reservations. In the native Stage-1 layout,
`[0x20000, 0x28000)` is reserved for the live page tables and descriptors, so
workspace selection starts at or above `0x28000`. It then records the entire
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

The platform supplies `MapLowMemory`/`UnmapLowMemory`, a live paging reader and
a W^X write window through `RC95LDR_BIOS_AMD64_PLATFORM_OPS`; the page-table
walker validates the workspace through both of its aliases on every mapping
and every call. A non-null `VirtualBase` is a mapping-callback result, not proof
that the active CR3 retains the mapping the transition needs, which is why the
walker runs against the live CR0/CR3/CR4/EFER each time.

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

The AMD64 MASM/GAS call adapters capture the full 256-byte CPU-state image and
invoke the RT64 entry. A normal return from the image means it rejected the call
before its first mode-changing write (CPU context unchanged); a successful round
trip jumps back to the adapter's restore stub. See the provider section for the
completion protocol.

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

## AMD64 BIOS bridge provider

### What it provides

`Rc95LdrBiosAmd64BuildPlatform` (selected by `Rc95LdrBiosBuildPlatform` when
`RC95LDR_BIOS_NATIVE_AMD64` is defined) builds the same `RC95LDR_BIOS_SERVICES`
the i386 provider builds, with `Services->Context` = the caller-owned
`RC95LDR_BIOS_AMD64_BRIDGE`. The caller supplies `RC95LDR_BIOS_AMD64_PLATFORM_OPS`
(low-memory map/unmap, live paging reader, W^X write window, adapter call, the
embedded RT64 and island images, and loader-owned low exclusions) and attaches
the bridge with `Rc95LdrBiosAmd64AttachBridge`. For GNU x86-64 identity-mapped
loaders `Rc95LdrBiosAmd64InitializeIdentityPlatformOps` fills all of it,
including the images embedded by `tools/embed_amd64_images.cmake`.

### Workspace bootstrap

Choosing the workspace needs the E820 map and reading E820 needs the
workspace. The provider breaks the cycle in two steps: a bootstrap extent below
the BDA conventional-memory top (never over loader exclusions or the scratch
window) runs the first INT 15h/E820 calls; the final extent is then chosen by
`Rc95LdrBiosAmd64MapWorkspace` against the real E820 map and reservations,
mapped, validated and reserved, and the bootstrap mapping is released. If E820
is smaller than the BDA claims, the final extent differs from the bootstrap
one (covered by the host model test).

### Result protocol (RAX is never status)

A successful round trip restores the caller's original RAX, so no return value
carries status. The provider accepts a call **only** when the transition
metadata page (workspace +0x6000) reads `PHASE_RESTORED` and the completion
token `0x454E4F44`, the packet's BUSY flag is clear, and the packet signature is
intact. The RT64 image writes these after the caller's CR4/CR3/EFER/CR0,
descriptor tables, segments and FS/GS bases are restored. Any normal return
without them means the image refused the call before changing CPU mode; the
provider maps the reported `RT64_ERR_*` code to a status. A return with a phase
beyond `PREPARED` is an invariant violation (the image never returns after
its first mode-changing write): the provider reports `Rc95LdrCorruptData` and
permanently disarms the bridge.

### Descriptor model (changed from the earlier draft)

`CODE16` (0x28) and the new `DATA16` (0x30) are based at the workspace base
with 64-KiB byte-granular limits. This makes every 16-bit offset an
image-relative assemble-time constant (no relocations) and supplies the
real-mode-compatible hidden segment limits the SDM requires before clearing
CR0.PE. The earlier base-0 `CODE16` could not address a workspace at or above
0x20000.

### Environments rejected before any CPU mode change

CR0 without PE+PG, or with EM/TS; CR4 without PAE; CR4.PCIDE, CR4.VMXE or
CR4.CET set (PG cannot be cleared with PCIDE; VMX/CET are unsupported);
CR4/CR0 bits above 31; EFER without LME+LMA; CR3 at or above 4 GiB (a 32-bit
`MOV CR3` could not reload it). The provider checks these in C and the RT64
image re-checks them from the adapter-captured state; each yields
`Rc95LdrUnsupported` (or `InvalidParameter` for image/packet identity faults).

### W^X and staging

The validator requires the RT64 and island pages to be mapped non-writable.
Staging must nevertheless write them, so the provider brackets
`PrepareTransition` with `BeginWorkspaceWrite`/`EndWorkspaceWrite` (the default
ops clear and restore only CR0.WP) and the write window is provably closed
before the adapter runs.

### Validation

- `bios_amd64_provider_bridge_tests`: host model with a synthetic W^X
  page-table tree, a fake adapter/BIOS, bootstrap/final relocation, exclusions,
  policy rejection and failure injection for every result-protocol clause.
- `bios_amd64_provider_tests` (built for `ARCH=amd64`, and in the host project
  with `RC95LDR_BIOS_NATIVE_AMD64`): `BuildPlatform` fails closed on garbage
  storage, a provider with no bridge, and an uninitialized bridge, without
  mutating caller-owned storage.
- `tests/emulator/amd64`: boots the production C, adapter, RT64 image, island,
  provider and default ops on SeaBIOS under qemu, compares every GPR, XMM6-15,
  CR0/CR3/CR4, EFER, FS/GS/KERNEL_GS bases, GDTR/IDTR, selectors, RFLAGS,
  MXCSR and x87 CW before and after 50+ real INT 12h/10h/15h/1Ah calls, drives
  13 hostile-environment preflight rejections against the image entry, and runs
  the whole `BuildPlatform` lifecycle. qemu must exit with status 33.
  Skipped (CTest exit 77) when qemu or a GNU toolchain is missing.
- `amd64_transition_source_tests.py`: ordering invariants of the RT64 source
  (NMI mask before the first mode change, PG cleared before LME, CR4->CR3->
  EFER->CR0 re-entry order, success published once and only after restoration,
  no store through an untrusted base) with mutation self-tests.
- `amd64_rt64_masm_sync_tests.py`: builds the GAS image like production and
  proves the MASM twin is byte-identical and generator-produced.

### Known limitations

- Both toolchains embed the flat images. GNU links the GAS image. MSVC cannot
  assemble the RT64 stages with ML64, so `tools/masm_image_to_bin.py` reads the
  bytes back out of the MASM twin (byte-identical to the GAS image, proven by
  `amd64_stage1_long_mode_tests.py`), `check_amd64_transition_image.cmake`
  validates it, and it is embedded together with the ML-assembled island by
  `embed_amd64_images.cmake`, after the island size check. MSVC and GNU
  therefore both link `amd64platform.c`, whose privileged-register access uses
  MSVC intrinsics or inline assembly respectively. The MSVC compile and link
  itself has not been run in this environment.
- The AMD64 Stage-1 loader (see README, "AMD64 Stage 1") hands the payload an
  identity map with 4-KiB PTEs below 2 MiB; use
  `Rc95LdrBiosAmd64InitializeStage1PlatformOps` with such a payload so the
  workspace is mapped W^X when the provider maps it.
- Validated under emulation (qemu TCG, SeaBIOS). Real firmware, SMM/SMI
  behaviour, and hypervisor/VMX environments are not covered; PCID and CET
  paths are rejected rather than exercised (TCG does not provide PCID).
- `amd64platform.c` assumes identity-mapped low memory and page-table pages;
  other loaders must supply their own ops.
- The startup coordinator's AMD64 branch is not unit-tested on the host (no
  host target compiles it with `RC95LDR_BIOS_NATIVE_AMD64`); its provider
  dependencies are covered by the tests above.
- BIOS calls that wait for interrupts rely on the firmware's own handlers and
  the PIC state the loader inherited; the bridge does not reprogram either.
