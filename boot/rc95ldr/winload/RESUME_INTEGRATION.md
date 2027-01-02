# RC95-OS native hibernation resume

RC95-OS resume is performed by the selected RC95-OS `winload.exe` (BIOS) or
`winload.efi` (UEFI). The RC95 profile selects
`Rc95LdrResumeApplicationRc95Winload`; it never selects Windows'
`winresume.exe` or `winresume.efi`. The Windows-modern profile's separate
resume-application identifiers are not valid for `Rc95LdrOsRc95`.

## Native firmware inspection status

Native BIOS and UEFI providers now supply independent read-only range and
topology inspection callbacks. The common WINLOAD entry selects
`Rc95LdrResumeInspectOnly` for persistent RC95 installations when both
callbacks are present (not WIM/SDI boot). A committed image stops automatic
cold boot and is inspected through the scoped filesystem provider; an absent
or incomplete image permits normal boot. A successful inspection is still
reported as unsupported for resume: no pages are overwritten and firmware
services are not terminated. A committed image must be resumed by a
supported loader or explicitly discarded; native deletion is not supplied
by these inspection callbacks. The legacy UP restore path retains its
separate writable mapping contract. See
[`SMP_HIBERNATION.md`](../../../ntoskrnl/po/SMP_HIBERNATION.md) for the
version-5 format and HAL restart prerequisites.

## Platform setup

The winload platform must provide the normal file callbacks and append the
resume callbacks to the size-versioned `RC95LDR_WINLOAD_PLATFORM` structure:

- `ValidateResumeRange` rejects bad, firmware-owned and loader-owned pages.
- `MapPhysicalRange` / `UnmapPhysicalRange` map a bounded physical range
  through a temporary writable window.
- `ValidateResumeProcessorState` validates the saved architecture state.

The callback contract belongs to WINLOAD platform backends. The migration is
not yet complete: ROSLOAD and UEFILDR still compile the legacy FreeLoader
resume reader, architecture trampolines and page-table setup. Do not treat a
FreeLoader adapter as the final implementation or enable this path in a
firmware target until WINLOAD installs equivalent callbacks directly.

The I386 and AMD64 mapping windows are temporary, writable, page-aligned and
limited to 64 KiB per mapping. The WINLOAD memory-map validator must permit
writes only to explicitly eligible free pages. It must reject the loader's code, stacks,
heap, page tables, firmware-owned pages and bad pages, even if a hiberfile
chunk references them. The temporary restore window is a separate mapping
and is never a hiberfile destination.

## Image validation and restore order

The reader opens the optional request `HiberFilePath` (default `\\hiberfil.sys`) and validates the complete header,
machine type, version, header checksum, page count, payload length, CPU-state
metadata and resume-flag page. It then makes a full first pass over every
chunk, checking chunk ordering, page alignment, memory-map eligibility and
the checksum of the decompressed bytes. Only after the entire image passes
does the second pass map physical ranges and restore the memory.

The bounded kernel LZ stream uses one control byte for up to eight tokens.
Clear bits are literal bytes; set bits are little-endian 16-bit references
with a 12-bit offset-minus-one and a 4-bit length-minus-three. Compressed
chunks store the original uncompressed byte count in the first four payload
bytes, and the high bit of the chunk length marks compression. Checksums
always cover the original uncompressed page bytes.

After all pages are restored, the reader sets the physical resume flag to one,
closes the hiberfile, and invokes the I386 or AMD64 processor-state callback.
The RC95LDR-owned `arch/i386/resume.S` and `arch/amd64/resume.S` trampolines
restore the saved control registers, descriptor tables, debug registers,
FPU/SSE state and execution context. The `Rc95LdrRestoreProcessorState`
callback validates the architecture/size/FX layout and invokes the matching
trampoline. A successful trampoline does not return.

## LoadAndBootWindows policy

`LoadAndBootWindows` handles `Rc95LdrResumeInsideWinload` before opening or
mapping the cold-boot kernel image. This ordering prevents temporary kernel
buffers from occupying pages that belong to the saved image. If validation,
mapping or processor-state restoration fails, the loader reports the error
and stops; it does not silently cold-boot over a requested resume and does
not fall back to either Windows resume executable.

The architecture backend and `hibernate_resume.S` trampolines must be built
into the BIOS and UEFI WINLOAD targets for I386 and AMD64. Both WINLOAD
platform backends must provide equivalent safe physical mapping services
before enabling `Rc95LdrResumeInsideWinload`. Until then both native
backends use `Rc95LdrResumeInspectOnly`: the selected scoped volume is
probed for a committed header, and a complete image blocks cold boot unless
explicitly discarded through a supported deletion provider. An incomplete
preallocated file does not request resume. The declared payload must fit in
the file but need not consume its reserved trailing capacity.
The architecture restore routine
is linked into the WINLOAD policy library and is not a platform callback.

## RC95LDR architecture trampoline ABI

`rc95ldrresume.h` declares the native non-returning entry points:
`Rc95LdrI386ResumeTrampoline(state, flags)` (I386 stdcall) and
`Rc95LdrAmd64ResumeTrampoline(state, flags)` (AMD64 native ABI). The state
buffer is the kernel's saved processor-state image; its layout is not translated
by the loader. I386 uses the 0x320-byte image with the special-register block
at 0x2cc; AMD64 uses the 0x5b0-byte image. The resume reader calls
`Rc95LdrRestoreProcessorState` directly after restoring memory and setting the
resume flag. The final transition is therefore owned by WINLOAD and cannot be
redirected through a firmware adapter or legacy FreeLoader callback.

The WINLOAD CMake target includes the matching assembly and bridge only for
native I386 or AMD64 builds. Host regression builds continue to compile the
portable reader without assembling privileged instructions. The trampoline
must execute only after the reader has restored every image page and set the
resume flag; it disables interrupts and transfers to the saved execution
context without returning.


## Isolated staged restore environment

The native staged reader first inspects the image without restoring memory.
It then supports either a fully disjoint staging arena or compact relocation:
`Rc95LdrQueryHiberRequirements` scans sorted RAM extents against available
firmware memory, rejects contradictory non-available descriptors, finds a
physical gap for protected metadata, and counts materialized pages.
`Rc95LdrAcquireHiberStage` reserves that exact island in the firmware allocator,
attests ownership of the island and a separate contiguous data allocation,
and decodes the image into owned pages. The data pool may overlap future
restore destinations, but the island cannot. All-zero pages need no source
allocation except the resume-flag page.

The relocation planner emits a dependency-ordered sequence of physical page
copies and zero fills. Identity copies are omitted; an isolated bounce page
breaks cycles. Saved page-table walks read the decoded pages, not the live
firmware RAM. A private identity root maps the island, data pool and
destination pages. A separate bridge root clones saved kernel page tables
on write and adds identity mappings only for the reserved prefix; occupied
or restrictive identity paths are rejected rather than replaced. The
copied BSP state selects the bridge root; the intact saved kernel state
restores the original CR3 once execution reaches the kernel.

The prefix contains the copy environment, state, relocation-free copy tail,
copied native resume trampoline, private stack, bounce page in compact mode,
and two page-table pools. The copy tail switches to the private root,
clears global translations, copies/zeros only validated physical ranges
without BIOS/EFI calls, and transfers to the copied processor trampoline.
i386 non-PAE and AMD64 four-/five-level paging are implemented; PCID/XSAVE
and incompatible paging modes are rejected.

The BIOS and UEFI allocators now implement exact-address arena allocation.
`Rc95LdrBiosBindHiberHandoff` and `Rc95LdrUefiBindHiberHandoff` require
explicit quiescence and isolation callbacks. In UEFI the final provider
exits boot services using a preallocated memory-map buffer before entering
the isolated copy code; an irreversible exit or isolation failure halts.
The BIOS provider requires successful firmware-I/O quiescence and isolation
before entering the native tail. The final caller must guarantee identity
mapping, interrupt/NMI and DMA isolation, stable physical allocations and
firmware-runtime compatibility. No production caller certifies that full
contract yet. Do not enable destructive resume merely because the relocation
plan can be prepared. A sufficiently large contiguous materialized-page
pool and protected island are still required; fragmented allocation and
independent polled streaming restore are not implemented.

Host tests exercise staged v5 payloads, root walks, bridge preservation,
resume-flag placement, insufficient space, overlap, cycles, zero fills, layout
discovery, and malformed chunks. The assembly can be assembled by GNU as
without relocations, but actual privileged execution, full native builds,
firmware exit and SMP S4 cycles remain unverified.
