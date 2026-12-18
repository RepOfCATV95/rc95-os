# AMD64 BIOS mode-transition design

Status: design contract; no native transition entry is installed yet.

The 16-bit island at `arch/amd64/{,gas/}island.S` is only the BIOS-service
half. Its entry contract is real mode with CS:IP at the island page base,
DS=0, ES addressing the workspace packet, and SS:SP using the reserved
workspace stack. CS uses the island segment; ES and SS use the workspace
base segment. It must not be called from long mode.


## Transition image format and normalized entry ABI

The transition image is a flat, position-independent byte image installed at
the workspace physical base. Its first 32 bytes are a little-endian header:
signature `RT64`, header size, version, total image size, fixed entry offset
`0x20` (immediately after the header), fixed internal return offset `0x100`, relocation-table offset, and
relocation count (zero: no relocations are needed). The image is limited to the
4-KiB executable page and must remain wholly below physical `0xA0000`.

Each 8-byte relocation record contains a 32-bit patch offset and a 32-bit
type. Version 1 supports only `ABS64_BASE`: the aligned 64-bit value at the
patch site is an image-relative addend and is converted to
`PhysicalBase + addend`. Addends must point inside the image. Records must be
strictly ordered, non-overlapping with the header/table, and unique. The
validator checks the entire image and relocation table before the relocation
routine writes any destination bytes; a short destination or malformed
record leaves the destination untouched. The source remains unmodified.

After a platform-specific C-call adapter, the image entry receives
`RCX = image physical base` and `RDX = transition packet physical address`.
The adapter normalizes the Windows x64 and System V AMD64 calling conventions,
captures the complete CPU-state image, and enters with `IF=0`, `DF=0`, and
`TF=0`. The call site obeys the platform's 16-byte stack-alignment rule, and
the ordinary call return address remains at `[RSP]` for the pre-mode-change
error path. The captured `CPU_STATE.RIP` points to the adapter's final
`RET` label and `Gpr[RSP]` is the adapter-entry stack pointer. A successful
round-trip restores the original entry RSP and jumps to the saved adapter
restore stub. That stub unwinds the preserved GPR/RFLAGS frame and executes
RET; it does not return through the temporary image-call frame. The image entry must not
dereference a caller virtual address after paging is disabled. This defines
the image format and entry boundary only; it does not claim that a mode-switch
body or NMI-safe real-mode interval has been implemented.


## Low-workspace executable image placement

The 32-KiB workspace reserves separate, page-aligned executable pages for the
long-mode RT64 transition image and the 16-bit BIOS service island. Their
physical bases are respectively
`WorkspacePhysicalBase + TRANSITION_IMAGE_OFFSET` (offset `0x0000`) and
`WorkspacePhysicalBase + ISLAND_OFFSET` (offset `0x1000`). Each image is
capped at one 4-KiB page. This prevents the previous collision in which both
flat images were independently copied to workspace offset zero.

The remaining fixed slots are: transition stack at `0x2000`, descriptor
image at `0x3000`, packet at `0x4000`, and CPU save image at `0x5000`.
The workspace remains `0x8000` bytes; its final two pages are reserved for
future transition metadata. The page-table preflight treats exactly the first
two pages as executable and requires all later workspace pages to be writable
and NX through both aliases. The descriptor builder derives its emergency
handler address using the island offset, not the workspace base directly.

## First RT64 image artifact

`arch/amd64/gas/transition_image.S` now emits a real flat RT64 v1 image
through the GNU assembler/linker path. Its current serialized layout is 260
bytes: a 32-byte header, entry code at offset `0x20`, a reserved return
instruction at `0x100`, and an empty relocation table at offset `0x104`.
The post-link CMake checker verifies the signature, version, fixed offsets,
image size, relocation offset, and zero relocation count. The corresponding
ML64 source is present at `arch/amd64/transition_image.S`. GNU builds link the
GAS image into a flat binary; MSVC builds extract the identical bytes from the
MASM twin with `tools/masm_image_to_bin.py` and run the same post-link checker.

The entry stub at 0x20 is a `JMP rel32` into the body, which starts after the
reserved return slot (0x100, `RET`, with INT3 padding); the 0x20..0xFF window is
too small to hold it. The empty relocation table sits at `ImageSize` because all
16/32-bit offsets are workspace-relative constants (`CODE16`/`DATA16` are based
at the workspace). The body, in order:

1. Preflight (may return normally): image base == RIP-derived base, packet
   identity and BUSY ownership, captured-state completeness, and the mode
   policy (PE+PG without EM/TS, PAE, no PCIDE/VMXE/CET, EFER LME+LMA, CR3 and
   CR0/CR4 representable in 32 bits). The untrusted-base rejection performs no
   store through RCX. Then `PHASE_STATE_SAVED` is published.
2. First mode-changing write: mask NMI via CMOS port 0x70. Nothing returns after
   this point; faults vector through the fail-stop IDT to the island handler.
3. Load the temporary GDT, switch to the dedicated low stack, far-return into
   compatibility mode, clear CR0.PG, then (paging off) clear EFER.LME.
4. Far-jump to 16-bit protected `CODE16`, load `DATA16`, clear CR0.PE, far-return
   to real mode with CS = base>>4, set the real-mode IVT, re-open NMI only if the
   caller had it open, far-call the island.
5. On return rederive the base from CS (BIOS registers are untrusted), re-mask
   NMI, set PE, enter 32-bit protected mode, restore CR4, CR3, EFER (LMA masked),
   then CR0 (PG), far-return to 64-bit code.
6. Restore GDTR/IDTR and data/stack selectors, reload the caller's CS, restore
   FS/GS/KERNEL_GS bases (after the selector loads that clobber them) and CR2,
   clear BUSY, publish `PHASE_RESTORED` then the completion token, restore the
   exact CMOS index byte, load the caller's RSP and jump to the adapter's
   restore stub, which unwinds the GPR/XMM/MXCSR/x87/RFLAGS frame.

The MASM twin (`arch/amd64/transition_image.S`) carries the identical bytes,
generated by `tools/gen_rt64_masm.py` because ML64 cannot assemble code16/code32.
The image is validated by the emulator harness (see AMD64-BIOS-BRIDGE.md).

## Platform call adapters

The MASM and GAS `transition.S` files are platform ABI adapters and the
first architectural-state capture boundary. Both save RFLAGS and all fifteen
non-RSP GPRs before using scratch registers. The shared ABI header defines the
304-byte save-frame offsets for both dialects: a 176-byte extended-state area
followed by the 128-byte RFLAGS/GPR frame. The saved RSP is the adapter's
entry RSP; the saved RIP is the adapter's final restore stub. A successful
round-trip restores the original stack and jumps to that stub, which backs up
to the private save frame and restores all saved GPRs and RFLAGS before RET.

The adapters obtain the CPU-state physical address from the validated packet,
clear the complete 256-byte state image, and capture GPRs, RFLAGS, CR0/2/3/4,
EFER, FS_BASE, GS_BASE, KERNEL_GS_BASE, visible selectors, TR/LDTR, exact
10-byte GDTR/IDTR images, and the CMOS/NMI index byte. The private adapter
frame also saves XMM6-XMM15, MXCSR, and the x87 control word so the Windows x64
nonvolatile SIMD/control state survives the BIOS call. They set each capture
bitmap bit only after its field group has been written. The CMOS port is read
but not modified. Before using SIMD instructions, the adapters require CR0.EM=0, CR0.TS=0,
and CR4.OSFXSR=1; otherwise they unwind with an unsupported result. The
Windows x64 call reserves 40 bytes (32-byte shadow area plus alignment); the System V call reserves 8 bytes to align the call site.
Both normalize image entry arguments to RCX/RDX and call executable code at
`image_base + 0x20`, not a pointer slot.

A normal image return is reserved for a pre-mode-change error path; the
adapter unwinds its private frame and returns the image status in RAX. A
successful transition must instead restore the captured state and jump to the
adapter's final `RET` label with the original RSP and RFLAGS. The adapters
do not themselves change CPU mode. The RT64 body performs the round trip and
the provider (`amd64provider.c`) is enabled for AMD64; see
AMD64-BIOS-BRIDGE.md for the contract, rejected environments and validation.

## CPU save-image contract and transition milestones

The 256-byte `RC95LDR_BIOS_AMD64_CPU_STATE` is a serialized save image, not
a C stack frame. Its `Gpr[16]` slots use the architectural register order
published in `rc95ldrbiosamd64abi.h`: RAX, RCX, RDX, RBX, RSP, RBP, RSI,
RDI, then R8 through R15. This order is fixed for both assembler dialects.
The dedicated `Rip` and `Rflags` fields are the continuation and flags
snapshot; the RSP slot is the caller's pre-transition stack pointer, not the
temporary stack pointer used by the transition image.

The `Flags` field at offset 248 is a capture-completion bitmap. The six
required bits describe completed capture of GPR/continuation state, control
registers, EFER and FS/GS base MSRs, segment selectors, GDTR/IDTR, and
platform state (including the CMOS/NMI index policy). A capture routine must
zero the whole image first, write every field in a group, and set that group's
bit only after the group is complete. The image is eligible for restoration
only when all bits in `STATE_CAPTURE_REQUIRED` are set and both reserved
fields are zero. Partial images are diagnostic only and must never be used
as a restore source.

Capture must happen before the transition changes CR0, CR3, CR4, EFER, segment
state, or the caller's stack. Save `SGDT` and `SIDT` as their exact
10-byte long-mode memory images; save visible selectors separately. Read
FS_BASE, GS_BASE, and KERNEL_GS_BASE independently with the architectural
MSR interface. Save CR2 as well as the control registers that are changed:
it is caller-visible state even though this transition does not intentionally
write it. Preserve the original RFLAGS image before using CLI/CLD internally.
The adapter must provide the transition image with an unambiguous pre-thunk
continuation and original RSP; the image must not mistake the adapter's
shadow-space/call frame for the caller's stack.

The phase constants in the shared ABI header define a monotonic diagnostic
state machine: PREPARED, STATE_SAVED, COMPATIBILITY, REAL_MODE,
RETURN_PROTECTED, RETURN_LONG_MODE, RESTORED, or terminal FAILED. The phase
word is private workspace metadata, not an extension of the 256-byte CPU
state ABI. Publish a phase only after the corresponding architectural
boundary has been crossed. Before the first mode-changing control-register
write, errors may unwind normally. From that first write onward, any
unexpected fault or failed invariant must enter the low-memory fail-stop
handler; no phase may transition from FAILED back to a recoverable state.

Restoration is deliberately asymmetric. Re-establish the original paging
configuration and long-mode execution before using any saved caller virtual
address. Then restore the caller's descriptor-table state and segment
selectors, FS/GS/KERNEL_GS bases, original RSP and continuation. Restore
RFLAGS last so the original IF/DF state is not exposed while temporary
descriptors, stacks, or mappings remain active. The BIOS register result
packet is separate from this CPU save image: publishing INT results must not
overwrite the saved machine context.

## Save-image validation and adapter boundary

The C bridge now exposes `Rc95LdrBiosAmd64ValidateCpuState`. It rejects a
null image, any image whose capture bitmap is not exactly the six required
bits, and any nonzero reserved field. This is a serialization-integrity gate,
not proof that a captured CR3, selector, descriptor table, MSR value, RIP, or
RSP is architecturally usable. The privileged restore path must still validate
those values against the active CPU capabilities and transition invariants.
Host tests cover null, incomplete, complete, reserved-field, and unknown-bit
cases.

The shared ABI header is the single source of truth for the sixteen GPR slot
indices. The older duplicate index definitions in the bridge header used a
different order and have been removed; the shared order is now RAX, RCX, RDX,
RBX, RSP, RBP, RSI, RDI, R8-R15. Do not introduce a second set of register
indices in C headers or assembler sources.

The adapters now materialize the complete serialized CPU-state image
before invoking RT64. They save the caller-visible register values from their
private entry frame, store the adapter-return continuation and original entry
RSP, and publish capture bits only after each architectural group is complete.
The state validator remains an integrity check, not a proof that the saved
CR3, selectors, descriptor tables, MSRs, RIP, or RSP are usable. The future
transition image must validate those values again before restoring them.

## Required execution topology

The transition must execute from the low physical workspace after paging is
disabled. It must not depend on the caller's stack, GDT, IDT, code, or data
being reachable after CR0.PG is cleared.

1. In long mode, validate the packet, workspace identity mapping, executable
   island mapping, writable workspace pages, and all physical addresses.
2. Save the caller's complete GPR image, RFLAGS, RIP/RSP, CR0/2/3/4, EFER,
   FS/GS/KERNEL_GS bases, selectors, GDTR and IDTR into the state page.
   Save a private copy of any descriptor data needed after paging changes;
   an original GDTR/IDTR base alone is not a usable temporary descriptor
   table while paging is off.
3. Disable maskable interrupts and switch to a transition stack wholly inside
   the low workspace. The low transition code and its temporary GDT must be
   reachable by physical/identity addresses.
4. Far-transfer from 64-bit code to a 32-bit compatibility code descriptor
   while IA-32e paging is still active. Clear CR0.PG while executing from the
   identity-mapped transition page; only after PG is clear may EFER.LME be
   cleared. Do not clear CR4.PAE merely to leave long mode: PAE may remain set
   throughout the legacy protected-/real-mode interval. Do not change
   CR4.LA57 while paging is enabled.
5. Clear CR0.PE and far-transfer into 16-bit real mode. Establish real-mode
   segments and the dedicated stack, then far-call the island segment at
   offset zero. ES addresses the workspace base and DI is the packet offset
   `0x4000`.
6. On island return, re-enter protected mode using the transition GDT
   and establish a 32-bit flat environment with CR0.PE=1 and CR0.PG=0.
   Reconstruct the original paging configuration before enabling paging:
   while PG=0, restore CR4.PAE and the original CR4.LA57 value, then load the
   original CR3 root (whose format depends on LA57), restore the required
   EFER state with LME set, and only then set CR0.PG. Far-transfer through the
   64-bit code descriptor after IA-32e mode is active. Preserve all other
   CR0/CR4/EFER bits not explicitly changed.
7. Only after long mode and the caller's address space are restored may the
   transition reload the caller's original selectors, descriptor registers,
   FS/GS bases, stack, and continuation. Restore flags last, preserving the
   caller's original interrupt-enable state.
8. Publish BIOS register results and clear the packet BUSY flag only after
   successful return to the original execution environment.

## Safety constraints

- The low transition code may use only workspace-relative/physical addresses
  until paging is restored. No C calls are permitted between clearing and
  restoring paging.
- The transition must not assume a 4-level page table. A 5-level caller must
  return with CR4.LA57 and the original CR3 intact. CR4.LA57 is modified only
  while CR0.PG=0; restore the original LA57 setting before loading the original
  CR3 so the processor interprets the root at the correct paging depth.
- Keep CR4.PAE set when re-entering IA-32e mode. PAE is a prerequisite for
  IA-32e paging, not a bit that should be cleared as a generic step in leaving
  long mode. If any implementation temporarily changes it, that change must
  occur with paging disabled and the exact original value must be restored
  before EFER.LME/CR0.PG reactivation.
- The transition must not overwrite the caller's GDT/IDT or depend on their
  virtual addresses while paging is disabled. Use the fixed `RC95LDR_BIOS_AMD64_DESCRIPTOR_IMAGE` layout in the descriptor
  workspace page: a 16-entry GDT at offset `0x000`, a 256-entry 8-byte IDT
  at `0x100`, and 10-byte GDTR/IDTR images at `0x900`/`0x90a`. The C layout
  is compile-time checked against the assembler-safe ABI constants. A C builder
  emits flat 32-bit code/data, 64-bit code/data, and workspace-based 16-bit
  code (0x28) and data (0x30) descriptors (64-KiB byte-granular limits),
  plus 256 fail-stop 32-bit interrupt gates targeting a low physical emergency handler exported by the island at offset `0x700`.
  The descriptor-image builder derives the workspace base from the descriptor-page address and rejects any handler address other than that exact island-relative physical address; callers cannot redirect all temporary exception gates to an unrelated low-memory routine.
  The handler uses only mode-independent `CLI`, `CLD`, `HLT`, and short-jump
  instructions, so it can stop the processor in either 16-bit or 32-bit
  decode mode without returning through an unknown stack frame. The
  transition must populate valid code/data descriptors and fail-closed
  exception gates before loading either table.
- The active long-mode page tables must have EFER.NXE enabled. Every
  transition-island page must be executable, while every stack, descriptor,
  packet, and CPU-state page must be writable and non-executable through both
  its low identity alias and its long-mode virtual alias. The preflight walker
  rejects executable data aliases rather than relying on the caller's mapping
  policy.
- Preserve CR0/CR4/EFER bits not explicitly changed for the transition. Restore
  CR3 and paging mode before dereferencing caller virtual addresses.
- Preserve FS_BASE, GS_BASE and KERNEL_GS_BASE independently of their visible
  selectors. Do not treat selector restoration as MSR-base restoration.
- The BIOS island may modify legacy hardware state. CMOS/NMI index handling
  and NMI policy must be explicit; an IF=0 state does not mask NMI.

### CMOS index and NMI-mask lifecycle

The adapter's captured `CPU_STATE.CmosIndex` is the original byte read from
port `0x70`, including both the seven-bit CMOS register selector and bit 7
(the NMI-mask bit). The transition image owns that byte until the caller has
been restored. Do not infer NMI state from RFLAGS.IF.

Use this sequence:

1. Before the first mode-changing control-register write, write
   `CmosIndex | 0x80` to port `0x70`. This masks NMI while the processor is
   crossing execution modes and while the temporary descriptor tables and
   stacks are being installed.
2. After entering real mode, establish the real-mode segments, stack, and
   firmware IVT environment before applying the caller's original NMI policy.
   If the saved bit 7 was clear, write the saved byte to port `0x70` before
   entering the BIOS service island, allowing firmware's NMI vector to run.
   If the saved bit 7 was set, leave NMI masked. Do not unconditionally enable
   NMI on behalf of a caller that deliberately masked it.
3. Immediately after the BIOS island returns, mask NMI again by writing
   `CmosIndex | 0x80` before beginning the reverse mode transition.
4. Keep NMI masked while the temporary IDT, GDT, stack, and paging state are
   being replaced. Only after long mode, the original CR3, the original IDTR,
   and the caller's stack/segment context are valid may the transition write
   the exact saved `CmosIndex` byte back to port `0x70`.
5. Restore the original byte on the successful return path only. If a fault
   occurs after mode switching begins, remain fail-stopped with NMI masked;
   do not attempt a port-I/O cleanup from an unknown processor mode.

The original byte must be retained separately from any scratch value used to
set bit 7. BIOS code may change the CMOS selector while it runs; restoring
the saved byte intentionally restores the caller's selector and NMI policy.
This is a narrow restoration of the RTC index/mask latch, not a rollback of
BIOS changes to CMOS register contents. The implementation must document the
small interval in which a pending NMI can be delivered after the original
policy is re-enabled, and must ensure that the active IVT/IDT is valid for
that interval.
- A failure detected before the first mode change returns normally. Once the
  first control-register transition begins, there must be a deterministic
  non-returning failure policy; attempting a C error return from an unknown
  processor mode is unsafe.
- `Rc95LdrBiosBuildPlatform` dispatches to the AMD64 provider when
  `RC95LDR_BIOS_NATIVE_AMD64` is defined; the provider refuses every BIOS call
  until a validated workspace exists and disarms itself on any broken
  invariant.

## Implementation split

- `transition.S` and `gas/transition.S`: platform call adapters plus CPU-state
  capture. They normalize the Windows x64/System V call ABI, materialize the
  256-byte save image, and invoke the executable entry at `image_base + 0x20`;
  they do not contain the mode-switch body.
- A separate, flat, position-independent transition-image source must be
  added for each supported assembler dialect (for example,
  `transition_image.S` and `gas/transition_image.S`). Its build must emit
  the versioned `RT64` image, including the fixed entry/return offsets and
  relocation records, and verify the resulting image layout. Do not overload
  the adapter source or treat an object-file symbol address as a serialized
  image.
- `amd64transition.c`: the AMD64-only
  `Rc95LdrBiosAmd64PrepareTransition` path validates the transition-image
  format, active 4-/5-level page-table aliases, workspace metadata, and island
  bounds before staging the relocated RT64 image, island, temporary GDT/IDT,
  packet, and cleared CPU-state slot. It does not change processor state,
  invoke the adapter, or publish BIOS results. Adapter invocation and result
  publication remain unimplemented; no C code may emulate the privileged
  mode switch.
- Host tests: packet/state validation, descriptor-image layout, relocation
  and image-size checks, and all preflight rejection paths.
- Hardware/emulator tests: round-trip from 4-level and 5-level long mode,
  BIOS INT 10h/13h/15h, caller register/stack/flags preservation, and fault
  injection at each transition boundary.

The CMake wiring is split across the BIOS platform and WINLOAD entry
targets. The platform library includes `amd64transition.c` only when
`ARCH=amd64`; it remains excluded from the i386 BIOS gateway build. The
separate `rc95ldr_winload_bios_entry` library builds `entry.S` and
`entry.c`. The 16-bit island is emitted as a standalone flat binary and
size-checked. The preparation API stages caller-supplied image artifacts but
does not invoke the transition adapter or execute firmware. Keep the AMD64
provider gated on the validation listed in AMD64-BIOS-BRIDGE.md (host model
plus the qemu round-trip harness).

The implementation must not enable the AMD64 BIOS provider merely because
the flat image assembles. Assembly success is not evidence that a processor
can safely round-trip through real mode.


## Diagnostic phase publication policy

The host-side `Rc95LdrBiosAmd64AdvancePhase` helper enforces the phase word's
monotonic contract: ordinary progress advances exactly one milestone,
`FAILED` is terminal, and it may be recorded only from STATE_SAVED through
RETURN_LONG_MODE. PREPARED failures remain recoverable and cannot be marked
FAILED; RESTORED is final success. The helper serializes policy for C-side
preflight and diagnostics only. It is not an exception handler and must not
be called after a processor fault in an unknown mode; the low-memory assembly
fail-stop handler remains responsible for that interval.