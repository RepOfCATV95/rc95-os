# IA-32 BIOS PAE build

Configure a separate IA-32 build directory with `-DARCH=i386 -DRC95_I386_PAE=ON`.
The default remains non-PAE. Use RC95LDR, the kernel, HAL and boot drivers
from the same build; the 32-bit PAE and non-PAE paging ABIs are not
interchangeable. This option has no effect on AMD64. The native Vista-target
loader now checks the kernel's private boot compatibility record before
handoff. The record distinguishes PAE from non-PAE independently of the
executable filename, so renaming a mismatched kernel cannot bypass the check.

## Kernel build targets

Both processor configurations use the same paging ABI selected at configure time:

| Configuration | Kernel target and canonical image | Additional PAE target and image |
| --- | --- | --- |
| UP | `ntoskrnl` / `ntoskrnl.exe` | `ntkrnlpa` / `ntkrnlpa.exe` |
| MP | `ntkrnlmp` / `ntkrnlmp.exe` | `ntkrpamp` / `ntkrpamp.exe` |

In a PAE build, run `cmake --build <build-dir> --target ntkrnlpa ntkrpamp`
(add `--config Debug` or `--config Release` for multi-config generators).
The UP and MP executable targets link directly to `ntkrnlpa.exe` and
`ntkrpamp.exe`, respectively. The build generates byte-identical canonical
`ntoskrnl.exe` and `ntkrnlmp.exe` copies alongside them. Both names are
registered in the installation WIM and live media. The canonical names and
kernel import-library ABI remain available to Setup and RC95LDR. The PAE
targets are not present in a non-PAE or AMD64 configuration. This avoids
advertising a kernel that cannot boot with the image's loader and HAL.
The existing `ntkrlpamp` directory spelling is accepted as a build-target
alias for `ntkrpamp`. Only the MP configuration defines `CONFIG_SMP`.

The native PAE path requires CPUID, TSC, CMPXCHG8B, PAE, MSR and NX.
The loader sets NXE before enabling paging; the kernel checks the active
paging mode at entry. This configuration uses always-on execute protection
rather than falling back to non-PAE on an unsupported processor.

The native IA-32 BIOS handoff exposes this layout:

| Virtual address | Purpose |
| --- | --- |
| 0x80000000 + physical address | Retained boot images and metadata |
| 0xC0000000–0xC07FFFFF | 64-bit recursive PTE array |
| 0xC0600000–0xC0603FFF | Four contiguous virtual PDE pages |
| 0xC0800000–0xC0BFFFFF | Per-process hyperspace |
| 0xC09FF000 | Private PDPT mapping |
| 0xFFC00000–0xFFFFFFFF | HAL aperture |

PDPT entries contain physical directory addresses and Present; the root is
allocated below 4 GiB. ARM3 manages the two pageable levels, with four wired
directories per process. Native PAE does not use the optional explicit
high-memory loader window. Firmware memory descriptors retain high RAM
(up to the lesser of the CPU physical-address width and 8 GiB); the kernel
maps that RAM dynamically rather than identity-mapping it in the loader.
The 8 GiB ceiling is a conservative initial policy for the 32-bit PFN
database / kernel virtual address layout, not the architectural PAE limit.

The native BIOS entry uses a 512 KiB private stack on both MSVC and GAS.
The live BSP GDT, IDT, PCR and TSS are in their own LoaderMemoryData extent,
not in the reclaimable loader heap. The transfer checks every page of its
identity-mapped instruction stream, the retained physical and virtual stack,
and the consumed paging arena before loading CR3. The handoff register
frame lives in the retained descriptor workspace rather than the BIOS stack.
The trampoline switches to the physical retained stack, installs identity
emergency descriptors, enables paging, and then installs the high-half
descriptors and stack. The synthetic stdcall entry frame is aligned for
GCC and MSVC, with a far return to refresh CS and enter KiSystemStartup.
A kernel return reaches a non-returning halt sentinel. Both native modes
require the high-half aliases for the loader block, stack and descriptor
workspace, and check the memory descriptor ownership of the live stack and
page tables. All PE module headers and supplied entry points must resolve to
their loaded physical pages (and entry points must be executable in PAE).
The PAE root must have four distinct directories, wired to the expected
recursive mappings.

On entry NTOSKRNL validates the live CR0/CR3, paging mode, GDTR/IDTR,
PCR/TSS selectors and bases, TSS CR3/ESP0, cleared IF/DF and PGE/PSE,
the live recursive root arrangement, and the stack/page-table/descriptor
memory types before initializing the BSP. Native block failures report the validation
detail as bugcheck parameter 2 (0x229 for IA-32 state and 0x22a for ownership).
The AP path continues to receive the already-converted NT loader block.
The MP HAL prepares a temporary four-page SIPI allocation below 1 MiB,
checks the active PDPT and all four recursive directory aliases, preserves
the upper kernel mappings, and creates an executable low identity mapping.
The AP enables NXE and loads the PAE/PSE control state before the first page
walk, then switches to the BSP's real CR3 before entering the kernel.
SIPI data is bounds-checked and the AP publishes its PRCB before acknowledging
startup. If an AP is dispatched but does not acknowledge within the timeout,
startup fails explicitly rather than freeing a potentially live AP's stack.
Shared PAE PDEs and released system PTEs are published/cleared atomically;
the latter receive a synchronous TLB shootdown before the VA can be reused.

## Non-PAE BIOS configuration

Configure with `-DARCH=i386 -DRC95_I386_PAE=OFF` for the ordinary two-level
paging layout (4 KiB pages and the recursive PDE at 0xC0300000).
Both modes use the same 752 MiB retained boot-object aperture, with a
16 MiB system-PTE reserve preceding the fixed PFN database at 0xB0000000.
This is a boot allocation address constraint, not a total RAM limit:
non-PAE uses physical addresses below 4 GiB and cannot enforce hardware NX.
UP and MP use matching non-PAE loader/kernel/HAL images; MP uses the same
processor startup acknowledgement and synchronous x86 TLB rendezvous,
but constructs a two-level temporary SIPI mapping without PAE or NX.

## Qualification

This is an opt-in development configuration. The host baseline-page-table
tests exercise native PAE, reserved PDPTE bits, recursive mappings, high
physical leaf addresses, NX, and non-PAE/AMD64 regression checks. A successful
host test is not a successful NT kernel boot.

CI includes independent IA-32 PAE Debug and Release builds under GCC,
Clang, MSVC and clang-cl, alongside existing non-PAE/AMD64 jobs.
The host kernel boot contract tests also assemble the AP trampoline in both
paging modes and check the C/assembler data offsets.

Before enabling it by default, build the complete IA-32 image in all toolchains,
boot on a PAE/NX virtual CPU with RAM below and above 4 GiB, and exercise
process creation/exit, memory pressure, paging, DMA, WIM boot, and multiprocessor
startup. Validate unsupported CPU rejection and a non-PAE build independently.
