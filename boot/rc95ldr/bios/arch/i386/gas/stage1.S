/* RC95LDR BIOS Stage 1: EDD conventional-buffer B95I loader (GAS).
 *
 * Built twice from this source: the default i386 image enters the payload in
 * 32-bit protected mode; with RC95LDR_STAGE1_LONG_MODE (ARCH=amd64) the same
 * EDD/B95I loader continues from protected mode into IA-32e mode and enters
 * the payload in 64-bit mode. See include/rc95ldrbiosamd64stage1.h.
 */
#ifdef RC95LDR_STAGE1_LONG_MODE
#include "rc95ldrbiosamd64stage1.h"
#endif
.intel_syntax noprefix
.section .text
.code16
.global Rc95LdrBiosStage1Entry
.equ B95I_SIGNATURE, 0x49353942
.equ B95I_VERSION, 1
.equ B95I_HEADER_SIZE, 536
.equ B95I_MAX_SEGMENTS, 16
.equ B95C_SIGNATURE, 0x43353942
.equ B95C_VERSION, 2
.equ B95C_SECTOR_SHIFT_DISK, 9
.equ B95C_SECTOR_SHIFT_CD, 11
.equ B95H_SIGNATURE, 0x48353942
.equ B95H_PHYSICAL, 0x6f00
.equ DAP_PHYSICAL, 0x6f40
.equ MANIFEST_PHYSICAL, 0x7000
.equ STAGE1_STACK_TOP, 0x6e00
#ifdef RC95LDR_STAGE1_LONG_MODE
.equ B95H_MODE_AMD64, 1
.equ LM_PML4, RC95LDR_BIOS_AMD64_S1_PML4
.equ LM_PDPT, RC95LDR_BIOS_AMD64_S1_PDPT
.equ LM_PD, RC95LDR_BIOS_AMD64_S1_PD
.equ LM_PT, RC95LDR_BIOS_AMD64_S1_PT
.equ LM_GDT, RC95LDR_BIOS_AMD64_S1_GDT
.equ LM_GDTR, RC95LDR_BIOS_AMD64_S1_GDTR
.equ LM_IDTR, RC95LDR_BIOS_AMD64_S1_IDTR
#endif

Rc95LdrBiosStage1Entry:
    cli
    cld
    xor ax, ax
    mov ds, ax
    mov es, ax
    mov ss, ax
    mov esp, STAGE1_STACK_TOP
    sti
    mov BYTE PTR [BootDrive], dl

    /* Check the packager-patched B95C before using any of its addresses. */
    mov si, OFFSET FLAT:Stage1Config
    cmp DWORD PTR [si], B95C_SIGNATURE
    jne Stage1Failure
    cmp WORD PTR [si + 4], B95C_VERSION
    jne Stage1Failure
    cmp WORD PTR [si + 6], 32
    jne Stage1Failure
    cmp DWORD PTR [si + 8], 0
    je Stage1Failure
    test DWORD PTR [si + 8], 3
    jnz Stage1Failure
    cmp DWORD PTR [si + 12], 0
    je Stage1Failure
    test DWORD PTR [si + 12], 3
    jnz Stage1Failure
    cmp DWORD PTR [si + 16], 0x00100000
    jb Stage1Failure
    test DWORD PTR [si + 16], 0x0f
    jnz Stage1Failure
    cmp DWORD PTR [si + 20], 0x00100000
    jb Stage1Failure
    mov eax, DWORD PTR [si + 28]
    cmp eax, B95C_SECTOR_SHIFT_DISK
    je Stage1DiskImage
    cmp eax, B95C_SECTOR_SHIFT_CD
    jne Stage1Failure

    /* The hybrid MBR uses the same CD image on 512-byte EDD disks.
       Stage 0 preserves EBP/EDI on its validated resident-image path. */
    cmp ebp, 0x48353952
    jne Stage1OpticalImage
    cmp edi, 16
    jb Stage1Failure
    cmp edi, 0x3fffffff
    ja Stage1Failure
    mov DWORD PTR [BootImageBaseLba], edi
    mov BYTE PTR [HybridBoot], 1
    cmp DWORD PTR [si + 24], 1
    jb Stage1Failure
    jmp Stage1ConfigValidated

Stage1OpticalImage:
    /* A no-emulation El Torito drive exposes 2048-byte blocks. Resolve the
       boot image's ISO RBA so B95I extents remain relative to that image. */
    mov BYTE PTR [0x6f80], 0x13
    mov BYTE PTR [0x6f81], 0
    mov BYTE PTR [0x6f82], 0
    mov BYTE PTR [0x6f83], 0
    mov DWORD PTR [0x6f84], 0
    mov WORD PTR [0x6f88], 0
    mov WORD PTR [0x6f8a], 0
    mov WORD PTR [0x6f8c], 0
    mov WORD PTR [0x6f8e], 0
    mov DWORD PTR [0x6f90], 0
    xor ax, ax
    mov ds, ax
    mov es, ax
    mov eax, 0x4b01
    mov dl, BYTE PTR [BootDrive]
    mov si, 0x6f80
    int 0x13
    /* Firmware may clobber DS; preserve flags before normalizing it. */
    pushf
    xor ax, ax
    mov ds, ax
    pop WORD PTR [BiosFlags]
    push WORD PTR [BiosFlags]
    popf
    cld
    jc Stage1Failure
    cmp BYTE PTR [0x6f80], 0x13
    jb Stage1Failure
    cmp BYTE PTR [0x6f81], 0
    jne Stage1Failure
    mov al, BYTE PTR [BootDrive]
    cmp BYTE PTR [0x6f82], al
    jne Stage1Failure
    mov eax, DWORD PTR [0x6f84]
    test eax, eax
    jz Stage1Failure
    mov DWORD PTR [BootImageBaseLba], eax
    mov si, OFFSET FLAT:Stage1Config
    cmp DWORD PTR [si + 24], 1
    jb Stage1Failure
    jmp Stage1ConfigValidated

Stage1DiskImage:
    mov DWORD PTR [BootImageBaseLba], 0
    cmp DWORD PTR [si + 24], 3
    jb Stage1Failure
Stage1ConfigValidated:
    mov eax, DWORD PTR [Stage1Config + 28]
    mov DWORD PTR [SectorShift], eax

#ifdef RC95LDR_STAGE1_LONG_MODE
    /* An AMD64 payload needs CPUID, long mode, NX (the BIOS bridge refuses an
       address space without EFER.NXE), PAE, MSRs and SSE2. Refuse before the
       disk or any high memory is touched. */
    call Stage1CheckLongMode
    jc Stage1LongModeFailure
    /* Do not clear paging structures beyond conventional memory. */
    cmp WORD PTR [0x413], (RC95LDR_BIOS_AMD64_S1_AREA_BASE + RC95LDR_BIOS_AMD64_S1_AREA_LENGTH) / 1024
    jb Stage1Failure
#endif

    /* Require extended reads, not optional flat-address DAP support. */
    push ds
    push es
    xor ax, ax
    mov ds, ax
    mov es, ax
    mov bx, 0x55aa
    mov ah, 0x41
    mov dl, BYTE PTR [BootDrive]
    int 0x13
    /* Firmware may clobber DS; preserve flags before normalizing it. */
    pushf
    xor ax, ax
    mov ds, ax
    pop WORD PTR [BiosFlags]
    pop es
    pop ds
    push WORD PTR [BiosFlags]
    popf
    cld
    jc Stage1Failure
    cmp bx, 0xaa55
    jne Stage1Failure
    test cl, 1
    jz Stage1Failure

    /* Read the fixed-size B95I manifest to the reserved 0x7000 buffer. */
    mov BYTE PTR [DAP_PHYSICAL], 0x10
    mov BYTE PTR [DAP_PHYSICAL + 1], 0
    mov eax, DWORD PTR [SectorShift]
    cmp eax, B95C_SECTOR_SHIFT_CD
    jne Stage1ReadTwoManifestSectors
    mov WORD PTR [DAP_PHYSICAL + 2], 1
    jmp Stage1ManifestCountReady
Stage1ReadTwoManifestSectors:
    mov WORD PTR [DAP_PHYSICAL + 2], 2
Stage1ManifestCountReady:
    mov ax, WORD PTR [DAP_PHYSICAL + 2]
    mov WORD PTR [ManifestReadSectors], ax
    mov WORD PTR [DAP_PHYSICAL + 4], MANIFEST_PHYSICAL
    mov WORD PTR [DAP_PHYSICAL + 6], 0
    /* Conventional DAP: 64-bit LBA at +8. */
    mov eax, DWORD PTR [Stage1Config + 24]
    add eax, DWORD PTR [BootImageBaseLba]
    jc Stage1Failure
    mov DWORD PTR [DAP_PHYSICAL + 8], eax
    mov DWORD PTR [DAP_PHYSICAL + 12], 0
    mov DWORD PTR [DAP_PHYSICAL + 16], MANIFEST_PHYSICAL
    mov DWORD PTR [DAP_PHYSICAL + 20], 0
    call ReadExtended
    jc Stage1Failure
    mov ax, WORD PTR [DAP_PHYSICAL + 2]
    cmp ax, WORD PTR [ManifestReadSectors]
    jne Stage1Failure

    /* Validate the B95I header and require its entry to be Stage1Main. */
    cmp DWORD PTR [MANIFEST_PHYSICAL], B95I_SIGNATURE
    jne Stage1Failure
    cmp WORD PTR [MANIFEST_PHYSICAL + 4], B95I_VERSION
    jne Stage1Failure
    cmp WORD PTR [MANIFEST_PHYSICAL + 6], B95I_HEADER_SIZE
    jne Stage1Failure
    cmp DWORD PTR [MANIFEST_PHYSICAL + 12], 0
    jne Stage1Failure
    mov eax, DWORD PTR [MANIFEST_PHYSICAL + 16]
    cmp eax, DWORD PTR [Stage1Config + 20]
    jne Stage1Failure
    cmp DWORD PTR [MANIFEST_PHYSICAL + 20], 0
    jne Stage1Failure
    mov eax, DWORD PTR [MANIFEST_PHYSICAL + 8]
    test eax, eax
    jz Stage1Failure
    cmp eax, B95I_MAX_SEGMENTS
    ja Stage1Failure
    mov DWORD PTR [SegmentsRemaining], eax

    /* Segment extents are page-aligned and loaded through a conventional bounce buffer.
       The C handoff verifier checks CRCs before StageMain. */
    mov eax, DWORD PTR [Stage1Config + 24]
    mov edx, 1
    cmp DWORD PTR [SectorShift], B95C_SECTOR_SHIFT_DISK
    jne ManifestBlockCountReady
    inc edx
ManifestBlockCountReady:
    add eax, edx
    jc Stage1Failure
    mov DWORD PTR [ManifestEndLba], eax

    /* Preflight all records before any payload write. This prevents an
       overlapping extent from overwriting the protected Stage1Main entry. */
    mov eax, DWORD PTR [SegmentsRemaining]
    mov DWORD PTR [OuterRemaining], eax
    mov si, MANIFEST_PHYSICAL + 24
PreflightOuter:
    cmp DWORD PTR [OuterRemaining], 0
    je PreflightComplete
    cmp DWORD PTR [si + 4], 0
    jne Stage1Failure
    cmp DWORD PTR [si + 12], 0
    jne Stage1Failure
    cmp DWORD PTR [si + 20], 0
    jne Stage1Failure
    cmp DWORD PTR [si + 28], 0
    jne Stage1Failure
    mov eax, DWORD PTR [si + 8]
    test eax, eax
    jz Stage1Failure
    test eax, 0xfff
    jnz Stage1Failure
    mov edx, DWORD PTR [si + 16]
    cmp edx, 0x00100000
    jb Stage1Failure
    test edx, 0xfff
    jnz Stage1Failure
    mov DWORD PTR [OuterBase], edx
    add eax, edx
    jc Stage1Failure
    mov DWORD PTR [OuterEnd], eax
    call CheckExtentE820
    mov eax, DWORD PTR [si]
    cmp eax, DWORD PTR [ManifestEndLba]
    jb Stage1Failure
    mov DWORD PTR [OuterLba], eax
    mov edx, DWORD PTR [si + 8]
    mov ecx, DWORD PTR [SectorShift]
    shr edx, cl
    add eax, edx
    jc Stage1Failure
    mov DWORD PTR [OuterLbaEnd], eax

    mov di, si
    add di, 32
    mov eax, DWORD PTR [OuterRemaining]
    dec eax
    mov DWORD PTR [InnerRemaining], eax
PreflightInner:
    cmp DWORD PTR [InnerRemaining], 0
    je PreflightNextOuter
    cmp DWORD PTR [di + 4], 0
    jne Stage1Failure
    cmp DWORD PTR [di + 12], 0
    jne Stage1Failure
    cmp DWORD PTR [di + 20], 0
    jne Stage1Failure
    cmp DWORD PTR [di + 28], 0
    jne Stage1Failure
    mov eax, DWORD PTR [di + 8]
    test eax, eax
    jz Stage1Failure
    test eax, 0xfff
    jnz Stage1Failure
    mov edx, DWORD PTR [di + 16]
    cmp edx, 0x00100000
    jb Stage1Failure
    test edx, 0xfff
    jnz Stage1Failure
    mov DWORD PTR [InnerBase], edx
    add eax, edx
    jc Stage1Failure
    mov DWORD PTR [InnerEnd], eax
    mov eax, DWORD PTR [di]
    cmp eax, DWORD PTR [ManifestEndLba]
    jb Stage1Failure
    mov DWORD PTR [InnerLba], eax
    mov edx, DWORD PTR [di + 8]
    mov ecx, DWORD PTR [SectorShift]
    shr edx, cl
    add eax, edx
    jc Stage1Failure
    mov DWORD PTR [InnerLbaEnd], eax

    mov eax, DWORD PTR [OuterBase]
    cmp eax, DWORD PTR [InnerEnd]
    jae PreflightNoPhysicalOverlap
    mov eax, DWORD PTR [InnerBase]
    cmp eax, DWORD PTR [OuterEnd]
    jb Stage1Failure
PreflightNoPhysicalOverlap:
    mov eax, DWORD PTR [OuterLba]
    cmp eax, DWORD PTR [InnerLbaEnd]
    jae PreflightNoLbaOverlap
    mov eax, DWORD PTR [InnerLba]
    cmp eax, DWORD PTR [OuterLbaEnd]
    jb Stage1Failure
PreflightNoLbaOverlap:
    add di, 32
    dec DWORD PTR [InnerRemaining]
    jmp PreflightInner

PreflightNextOuter:
    add si, 32
    dec DWORD PTR [OuterRemaining]
    jmp PreflightOuter

PreflightComplete:
    /* BDA conventional-memory size in KiB must cover the bounce page. */
    cmp WORD PTR [0x413], 68
    jb Stage1Failure
    /* High-memory EDD flat-address transfers require A20 to be active first. */
    push ds
    push es
    mov ax, 0x2401
    int 0x15
    xor ax, ax
    mov ds, ax
    mov ax, 0xffff
    mov es, ax
    in al, 0x92
    or al, 0x02
    and al, 0xfe
    out 0x92, al

    /* Non-destructive alias test: 0000:0500 must not alias FFFF:0510. */
    mov al, BYTE PTR ds:[0x0500]
    mov ah, BYTE PTR es:[0x0510]
    push ax
    mov BYTE PTR ds:[0x0500], 0x00
    mov BYTE PTR es:[0x0510], 0xff
    cmp BYTE PTR ds:[0x0500], 0x00
    pop ax
    mov BYTE PTR ds:[0x0500], al
    mov BYTE PTR es:[0x0510], ah
    pop es
    pop ds
    cld
    jne Stage1A20Failure

    mov eax, DWORD PTR [MANIFEST_PHYSICAL + 8]
    mov DWORD PTR [SegmentsRemaining], eax
    mov si, MANIFEST_PHYSICAL + 24

LoadNextSegment:
    cmp DWORD PTR [SegmentsRemaining], 0
    je AllSegmentsLoaded
    cmp DWORD PTR [si + 4], 0
    jne Stage1Failure
    cmp DWORD PTR [si + 12], 0
    jne Stage1Failure
    cmp DWORD PTR [si + 20], 0
    jne Stage1Failure
    cmp DWORD PTR [si + 28], 0
    jne Stage1Failure
    mov eax, DWORD PTR [si + 8]
    test eax, eax
    jz Stage1Failure
    test eax, 0xfff
    jnz Stage1Failure
    mov DWORD PTR [BytesRemaining], eax
    mov ecx, DWORD PTR [SectorShift]
    shr eax, cl
    mov DWORD PTR [SectorsRemaining], eax
    mov eax, DWORD PTR [si]
    cmp eax, DWORD PTR [ManifestEndLba]
    jb Stage1Failure
    add eax, DWORD PTR [BootImageBaseLba]
    jc Stage1Failure
    mov DWORD PTR [CurrentLba], eax
    mov eax, DWORD PTR [si + 16]
    cmp eax, 0x00100000
    jb Stage1Failure
    test eax, 0xfff
    jnz Stage1Failure
    mov edx, eax
    add edx, DWORD PTR [BytesRemaining]
    jc Stage1Failure
    mov DWORD PTR [CurrentAddress], eax

ReadSegmentChunk:
    mov eax, DWORD PTR [SectorsRemaining]
    test eax, eax
    jz SegmentLoaded
    /* Limit each transfer to 4 KiB at physical 0x10000. */
    mov ecx, DWORD PTR [SectorShift]
    mov edx, 4096
    shr edx, cl
    cmp eax, edx
    jbe ChunkSizeReady
    mov eax, edx
ChunkSizeReady:
    mov WORD PTR [DAP_PHYSICAL + 2], ax
    mov WORD PTR [DAP_PHYSICAL + 4], 0
    mov WORD PTR [DAP_PHYSICAL + 6], 0x1000
    /* Conventional DAP: read into the bounce page. */
    mov eax, DWORD PTR [CurrentLba]
    mov DWORD PTR [DAP_PHYSICAL + 8], eax
    mov DWORD PTR [DAP_PHYSICAL + 12], 0
    mov eax, DWORD PTR [CurrentAddress]
    mov DWORD PTR [DAP_PHYSICAL + 16], eax
    mov DWORD PTR [DAP_PHYSICAL + 20], 0
    movzx eax, WORD PTR [DAP_PHYSICAL + 2]
    mov DWORD PTR [ChunkSectors], eax
    call ReadExtended
    jc Stage1Failure
    mov ax, WORD PTR [ChunkSectors]
    cmp WORD PTR [DAP_PHYSICAL + 2], ax
    jne Stage1Failure
    call CopyBounceBuffer
    mov eax, DWORD PTR [ChunkSectors]
    sub DWORD PTR [SectorsRemaining], eax
    mov ecx, DWORD PTR [SectorShift]
    shl eax, cl
    add DWORD PTR [CurrentAddress], eax
    jc Stage1Failure
    mov edx, DWORD PTR [ChunkSectors]
    add DWORD PTR [CurrentLba], edx
    jc Stage1Failure
    jmp ReadSegmentChunk

SegmentLoaded:
    call VerifyLoadedSegment
    add si, 32
    dec DWORD PTR [SegmentsRemaining]
    jmp LoadNextSegment

AllSegmentsLoaded:
    /* Do not switch stacks or call Stage1Main until its code and the complete
       architecture-specific stack are both contained in loaded B95I extents. */
    mov eax, DWORD PTR [MANIFEST_PHYSICAL + 8]
    mov DWORD PTR [SegmentsRemaining], eax
    mov DWORD PTR [EntryCovered], 0
    mov DWORD PTR [StackCovered], 0
    mov si, MANIFEST_PHYSICAL + 24
CheckLoadedEntryAndStack:
    cmp DWORD PTR [SegmentsRemaining], 0
    je CheckLoadedEntryAndStackDone
    mov eax, DWORD PTR [si + 16]
    mov edx, DWORD PTR [si + 8]
    add edx, eax
    jc Stage1Failure
    mov DWORD PTR [SegmentBase], eax
    mov DWORD PTR [SegmentEnd], edx
    mov ebx, DWORD PTR [Stage1Config + 20]
    cmp ebx, DWORD PTR [SegmentBase]
    jb CheckStackInSegment
    cmp ebx, DWORD PTR [SegmentEnd]
    jae CheckStackInSegment
    mov DWORD PTR [EntryCovered], 1
CheckStackInSegment:
    mov ebx, DWORD PTR [Stage1Config + 16]
    mov ecx, ebx
#ifdef RC95LDR_STAGE1_LONG_MODE
    sub ecx, RC95LDR_BIOS_AMD64_S1_STACK_SIZE
#else
    sub ecx, 0x80000
#endif
    jc Stage1Failure
    cmp ecx, DWORD PTR [SegmentBase]
    jb CheckNextEntrySegment
    cmp ebx, DWORD PTR [SegmentEnd]
    ja CheckNextEntrySegment
    mov DWORD PTR [StackCovered], 1
CheckNextEntrySegment:
    add si, 32
    dec DWORD PTR [SegmentsRemaining]
    jmp CheckLoadedEntryAndStack
CheckLoadedEntryAndStackDone:
    cmp DWORD PTR [EntryCovered], 1
    jne Stage1Failure
    cmp DWORD PTR [StackCovered], 1
    jne Stage1Failure

    /* Build the fixed 32-byte B95H handoff below 1 MiB. */
    mov DWORD PTR [B95H_PHYSICAL], B95H_SIGNATURE
    mov WORD PTR [B95H_PHYSICAL + 4], 2
    mov WORD PTR [B95H_PHYSICAL + 6], 32
    mov al, BYTE PTR [BootDrive]
    mov BYTE PTR [B95H_PHYSICAL + 8], al
    mov al, BYTE PTR [Stage1Config + 28]
    mov BYTE PTR [B95H_PHYSICAL + 9], al
#ifdef RC95LDR_STAGE1_LONG_MODE
    mov BYTE PTR [B95H_PHYSICAL + 10], B95H_MODE_AMD64
#else
    mov BYTE PTR [B95H_PHYSICAL + 10], 0
#endif
    mov BYTE PTR [B95H_PHYSICAL + 11], 0
    mov eax, DWORD PTR [Stage1Config + 8]
    mov DWORD PTR [B95H_PHYSICAL + 12], eax
    mov eax, DWORD PTR [Stage1Config + 12]
    mov DWORD PTR [B95H_PHYSICAL + 16], eax
    mov eax, DWORD PTR [Stage1Config + 16]
    mov DWORD PTR [B95H_PHYSICAL + 20], eax
    mov eax, DWORD PTR [Stage1Config + 24]
    mov DWORD PTR [B95H_PHYSICAL + 24], eax
    mov DWORD PTR [B95H_PHYSICAL + 28], 0

    /* A20 was enabled and alias-tested before any high-memory payload read. */
    xor ax, ax
    mov ds, ax
    mov es, ax
    cli
    lgdt [Stage1Gdtr]
    mov eax, cr0
    or eax, 1
    mov cr0, eax
    .byte 0x66, 0xea
    .long Stage1ProtectedEntry
    .word 0x0008

/* Establish a flat ES cache only while copying; BIOS calls always see
   conventional real-mode segments. A20 has already been verified. */
CopyBounceBuffer:
    pushf
    cli
    pushad
    push ds
    push es
    lgdt [Stage1Gdtr]
    mov eax, cr0
    or eax, 1
    mov cr0, eax
    mov ax, 0x10
    mov es, ax
    mov eax, cr0
    and eax, 0xfffffffe
    mov cr0, eax
    mov edi, DWORD PTR [CurrentAddress]
    mov eax, DWORD PTR [ChunkSectors]
    mov ecx, DWORD PTR [SectorShift]
    shl eax, cl
    shr eax, 2
    mov ecx, eax
    cld
    xor esi, esi
    mov ax, 0x1000
    mov ds, ax
    .byte 0x67, 0x66, 0xf3, 0xa5
    pop es
    pop ds
    popad
    popf
    ret

/* Scan the entire E820 map for each extent: require one covering usable
   entry and reject any intersecting enabled non-RAM entry. */
CheckExtentE820:
    pushad
    mov DWORD PTR [E820Covered], 0
    mov DWORD PTR [E820Budget], 512
    xor ebx, ebx
E820Next:
    dec DWORD PTR [E820Budget]
    jz Stage1MemoryFailure
    xor ax, ax
    mov es, ax
    mov di, 0x6fa0
    mov DWORD PTR [0x6fb4], 1
    mov eax, 0xe820
    mov edx, 0x534d4150
    mov ecx, 24
    int 0x15
    pushf
    push eax
    xor ax, ax
    mov ds, ax
    mov es, ax
    pop eax
    popf
    jc Stage1MemoryFailure
    cmp eax, 0x534d4150
    jne Stage1MemoryFailure
    cmp ecx, 20
    jb Stage1MemoryFailure
    cmp ecx, 24
    jb E820Enabled
    test DWORD PTR [0x6fb4], 1
    jz E820Continue
E820Enabled:
    cmp DWORD PTR [0x6fa4], 0
    jne E820Continue
    mov eax, DWORD PTR [0x6fa8]
    mov edx, DWORD PTR [0x6fac]
    mov ecx, eax
    or ecx, edx
    jz E820Continue
    add eax, DWORD PTR [0x6fa0]
    adc edx, 0
    jc Stage1MemoryFailure
    mov ecx, DWORD PTR [0x6fa0]
    cmp ecx, DWORD PTR [OuterEnd]
    jae E820Continue
    test edx, edx
    jnz E820Intersects
    cmp eax, DWORD PTR [OuterBase]
    jbe E820Continue
E820Intersects:
    cmp DWORD PTR [0x6fb0], 1
    jne Stage1MemoryFailure
    cmp ecx, DWORD PTR [OuterBase]
    ja E820Continue
    test edx, edx
    jnz E820Covers
    cmp eax, DWORD PTR [OuterEnd]
    jb E820Continue
E820Covers:
    mov DWORD PTR [E820Covered], 1
E820Continue:
    test ebx, ebx
    jnz E820Next
    cmp DWORD PTR [E820Covered], 1
    jne Stage1MemoryFailure
    popad
    cld
    ret

/* Read back the actual destination through a flat ES cache, including
   every stack byte, while still executing on the low bootstrap stack. */
VerifyLoadedSegment:
    pushf
    cli
    pushad
    push es
    lgdt [Stage1Gdtr]
    mov eax, cr0
    or eax, 1
    mov cr0, eax
    mov ax, 0x10
    mov es, ax
    mov eax, cr0
    and eax, 0xfffffffe
    mov cr0, eax
    mov edi, DWORD PTR [si + 16]
    mov ecx, DWORD PTR [si + 8]
    mov eax, 0xffffffff
VerifyCrcByte:
    movzx edx, BYTE PTR es:[edi]
    xor eax, edx
    mov bl, 8
VerifyCrcBit:
    shr eax, 1
    jnc VerifyCrcNextBit
    xor eax, 0xedb88320
VerifyCrcNextBit:
    dec bl
    jnz VerifyCrcBit
    inc edi
    dec ecx
    jnz VerifyCrcByte
    not eax
    cmp eax, DWORD PTR [si + 24]
    jne Stage1CrcFailure
    pop es
    popad
    popf
    ret

Stage1CrcFailure:
    pop es
    popad
    popf
    mov si, OFFSET CrcFailureText
    jmp Stage1Print
Stage1MemoryFailure:
    mov si, OFFSET MemoryFailureText
    jmp Stage1Print

ReadExtended:
    pushad
    push ds
    push es
    xor ax, ax
    mov ds, ax
    mov es, ax
    cmp BYTE PTR [HybridBoot], 0
    je ReadExtendedInvoke
    /* Convert logical ISO LBAs/counts into 512-byte EDD units. */
    shl DWORD PTR [DAP_PHYSICAL + 8], 1
    rcl DWORD PTR [DAP_PHYSICAL + 12], 1
    shl DWORD PTR [DAP_PHYSICAL + 8], 1
    rcl DWORD PTR [DAP_PHYSICAL + 12], 1
    shl WORD PTR [DAP_PHYSICAL + 2], 2
ReadExtendedInvoke:
    mov dl, BYTE PTR [BootDrive]
    mov ah, 0x42
    mov si, DAP_PHYSICAL
    int 0x13
    /* Firmware may clobber DS; preserve flags before normalizing it. */
    pushf
    xor ax, ax
    mov ds, ax
    pop WORD PTR [BiosFlags]
    cmp BYTE PTR [HybridBoot], 0
    je ReadExtendedRestore
    test WORD PTR [DAP_PHYSICAL + 2], 3
    jz ReadExtendedCount
    or WORD PTR [BiosFlags], 1
ReadExtendedCount:
    shr WORD PTR [DAP_PHYSICAL + 2], 2
ReadExtendedRestore:
    pop es
    pop ds
    popad
    push WORD PTR [BiosFlags]
    popf
    cld
    ret

#ifdef RC95LDR_STAGE1_LONG_MODE
/* CF=0: the CPU can run the AMD64 payload. CF=1: it cannot. Clobbers
   EAX/EBX/ECX/EDX; EFLAGS (including IF and ID) is restored. */
Stage1CheckLongMode:
    pushfd
    pop eax
    mov ecx, eax
    xor eax, RC95LDR_BIOS_AMD64_S1_CPUID_EFLAGS_ID
    push eax
    popfd
    pushfd
    pop eax
    push ecx
    popfd
    xor eax, ecx
    test eax, RC95LDR_BIOS_AMD64_S1_CPUID_EFLAGS_ID
    jz Stage1CheckLongModeFail
    mov eax, 0x80000000
    cpuid
    cmp eax, RC95LDR_BIOS_AMD64_S1_CPUID_EXT_MAX
    jb Stage1CheckLongModeFail
    mov eax, RC95LDR_BIOS_AMD64_S1_CPUID_EXT_MAX
    cpuid
    and edx, RC95LDR_BIOS_AMD64_S1_CPUID_EXT_EDX
    cmp edx, RC95LDR_BIOS_AMD64_S1_CPUID_EXT_EDX
    jne Stage1CheckLongModeFail
    mov eax, 1
    cpuid
    and edx, RC95LDR_BIOS_AMD64_S1_CPUID_STD_EDX
    cmp edx, RC95LDR_BIOS_AMD64_S1_CPUID_STD_EDX
    jne Stage1CheckLongModeFail
    clc
    ret
Stage1CheckLongModeFail:
    stc
    ret

Stage1LongModeFailure:
    cld
    mov si, OFFSET FLAT:LongModeFailureText
    jmp Stage1Print
#endif

Stage1A20Failure:
    cld
    mov si, OFFSET FLAT:A20FailureText
    jmp Stage1Print

Stage1Failure:
    cld
    mov si, OFFSET FLAT:FailureText
Stage1Print:
    cld
    lodsb
    test al, al
    jz Stage1Halt
    mov ah, 0x0e
    xor bx, bx
    int 0x10
    jmp Stage1Print
Stage1Halt:
    cli
    hlt
    jmp Stage1Halt

.code32
Stage1ProtectedEntry:
    mov ax, 0x0010
    mov ds, ax
    mov es, ax
    mov fs, ax
    mov gs, ax
    mov ss, ax
#ifdef RC95LDR_STAGE1_LONG_MODE
    /* Still on the real-mode Stage-1 stack (0x6e00, identity mapped below).
       Build the first AMD64 address space and descriptor table, then switch
       to IA-32e mode. Nothing here may touch memory the payload owns. */
    cld

    /* 1. Clear every paging structure and the descriptor page. */
    xor eax, eax
    mov edi, RC95LDR_BIOS_AMD64_S1_AREA_BASE
    mov ecx, RC95LDR_BIOS_AMD64_S1_AREA_LENGTH / 4
    rep stosd

    /* 2. PML4[0] -> PDPT; PDPT[0..3] -> PD0..PD3 (each covers 1 GiB). */
    mov DWORD PTR [LM_PML4], LM_PDPT + RC95LDR_BIOS_AMD64_S1_PTE_TABLE
    mov DWORD PTR [LM_PDPT + 0x00], LM_PD + 0x0000 + RC95LDR_BIOS_AMD64_S1_PTE_TABLE
    mov DWORD PTR [LM_PDPT + 0x08], LM_PD + 0x1000 + RC95LDR_BIOS_AMD64_S1_PTE_TABLE
    mov DWORD PTR [LM_PDPT + 0x10], LM_PD + 0x2000 + RC95LDR_BIOS_AMD64_S1_PTE_TABLE
    mov DWORD PTR [LM_PDPT + 0x18], LM_PD + 0x3000 + RC95LDR_BIOS_AMD64_S1_PTE_TABLE

    /* 3. PD0[0] -> PT0 (4-KiB pages for the first 2 MiB); the remaining 2047
       directory entries are 2-MiB RW+X identity leaves up to 4 GiB. The high
       dword of every leaf stays zero from the clear above. */
    mov DWORD PTR [LM_PD], LM_PT + RC95LDR_BIOS_AMD64_S1_PTE_TABLE
    mov edi, LM_PD + 8
    mov eax, 0x00200000 + RC95LDR_BIOS_AMD64_S1_PTE_LARGE
    mov ecx, 2047
Stage1BuildLargePages:
    mov DWORD PTR [edi], eax
    add eax, 0x00200000
    add edi, 8
    dec ecx
    jnz Stage1BuildLargePages

    /* 4. PT0: per-page permissions for the first 2 MiB (see the header). */
    mov edi, LM_PT
    xor ecx, ecx
Stage1BuildSmallPages:
    mov eax, ecx
    shl eax, 12
    or eax, RC95LDR_BIOS_AMD64_S1_PTE_TABLE
    xor edx, edx
    cmp ecx, RC95LDR_BIOS_AMD64_S1_PT_STAGE1_FIRST_PAGE
    jb Stage1SmallPageNx
    cmp ecx, RC95LDR_BIOS_AMD64_S1_PT_STAGE1_END_PAGE
    jb Stage1SmallPageCode
    cmp ecx, RC95LDR_BIOS_AMD64_S1_PT_PAYLOAD_FIRST_PAGE
    jb Stage1SmallPageNx
    jmp Stage1SmallPageStore
Stage1SmallPageCode:
    and eax, 0xfffffffd
    jmp Stage1SmallPageStore
Stage1SmallPageNx:
    mov edx, RC95LDR_BIOS_AMD64_S1_PTE_NX_HIGH
Stage1SmallPageStore:
    mov DWORD PTR [edi], eax
    mov DWORD PTR [edi + 4], edx
    add edi, 8
    inc ecx
    cmp ecx, RC95LDR_BIOS_AMD64_S1_PT_PAGES
    jb Stage1BuildSmallPages

    /* 5. GDT: null, 64-bit code, data, 32-bit code. The IDTR image at LM_IDTR
       stays zero (limit 0): the payload installs its own IDT. */
    mov DWORD PTR [LM_GDT + 0x08], RC95LDR_BIOS_AMD64_S1_DESC_LOW
    mov DWORD PTR [LM_GDT + 0x0c], RC95LDR_BIOS_AMD64_S1_DESC_CODE64
    mov DWORD PTR [LM_GDT + 0x10], RC95LDR_BIOS_AMD64_S1_DESC_LOW
    mov DWORD PTR [LM_GDT + 0x14], RC95LDR_BIOS_AMD64_S1_DESC_DATA
    mov DWORD PTR [LM_GDT + 0x18], RC95LDR_BIOS_AMD64_S1_DESC_LOW
    mov DWORD PTR [LM_GDT + 0x1c], RC95LDR_BIOS_AMD64_S1_DESC_CODE32
    mov WORD PTR [LM_GDTR], RC95LDR_BIOS_AMD64_S1_GDT_LIMIT
    mov DWORD PTR [LM_GDTR + 2], LM_GDT

    /* 6. Enter IA-32e mode in the architectural order: PAE, CR3, EFER.LME and
       NXE, descriptor tables, then CR0.PG. The code and stack stay mapped
       by the identity map, so execution continues in compatibility mode. */
    mov eax, cr4
    or eax, RC95LDR_BIOS_AMD64_S1_CR4_SET
    mov cr4, eax
    mov eax, LM_PML4
    mov cr3, eax
    mov ecx, RC95LDR_BIOS_AMD64_S1_MSR_EFER
    rdmsr
    or eax, RC95LDR_BIOS_AMD64_S1_EFER_SET
    wrmsr
    lgdt [LM_GDTR]
    lidt [LM_IDTR]
    mov eax, cr0
    and eax, RC95LDR_BIOS_AMD64_S1_CR0_KEEP
    or eax, RC95LDR_BIOS_AMD64_S1_CR0_SET
    mov cr0, eax
    .byte 0xea
    .long Stage1Long64
    .word RC95LDR_BIOS_AMD64_S1_SEL_CODE64

.code64
Stage1Long64:
    mov eax, RC95LDR_BIOS_AMD64_S1_SEL_DATA
    mov ds, ax
    mov es, ax
    mov ss, ax
    xor eax, eax
    mov fs, ax
    mov gs, ax
    /* Loads below zero-extend into the 64-bit registers. */
    mov esp, DWORD PTR [B95H_PHYSICAL + 20]
    and rsp, -16
    sub rsp, 32
    mov ecx, B95H_PHYSICAL
    mov edi, ecx
    /* mov eax, [Stage1Config + 20] with an absolute disp32 (SIB, no base),
       spelled out because this object is ELF32/PE32 and cannot carry the
       64-bit relocation the assembler would pick for a symbolic operand. */
    .byte 0x8b, 0x04, 0x25
    .long Stage1Config + 20
    call rax
Stage1LongReturned:
    cli
    hlt
    jmp Stage1LongReturned
#else
    mov esp, DWORD PTR [B95H_PHYSICAL + 20]
    and esp, 0xfffffff0
    /* i386 SysV call-site alignment: reserve 12 bytes before the one arg. */
    sub esp, 12
    push B95H_PHYSICAL
    mov eax, DWORD PTR [Stage1Config + 20]
    call eax
    add esp, 4
Stage1ProtectedReturned:
    cli
    hlt
    jmp Stage1ProtectedReturned
#endif

.code16
.balign 8
Stage1Gdt:
    .quad 0
    .word 0xffff, 0x0000, 0x9a00, 0x00cf
    .word 0xffff, 0x0000, 0x9200, 0x00cf
    .word 0xffff, 0x0000, 0x9200, 0x00cf
    .word 0xffff, 0x0000, 0x9200, 0x00cf
    .word 0xffff, 0x0000, 0x9200, 0x00cf
    .word 0xffff, 0x0000, 0x9200, 0x00cf
Stage1GdtEnd:
Stage1Gdtr:
    .word (Stage1GdtEnd - Stage1Gdt) - 1
    .long Stage1Gdt

.balign 4
BootDrive: .byte 0
HybridBoot: .byte 0
BiosFlags: .word 0
SectorShift: .long 0
BootImageBaseLba: .long 0
ManifestReadSectors: .word 0
SegmentsRemaining: .long 0
ManifestEndLba: .long 0
BytesRemaining: .long 0
SectorsRemaining: .long 0
CurrentLba: .long 0
CurrentAddress: .long 0
ChunkSectors: .long 0
OuterRemaining: .long 0
InnerRemaining: .long 0
OuterBase: .long 0
OuterEnd: .long 0
OuterLba: .long 0
OuterLbaEnd: .long 0
InnerBase: .long 0
InnerEnd: .long 0
InnerLba: .long 0
InnerLbaEnd: .long 0
SegmentBase: .long 0
SegmentEnd: .long 0
EntryCovered: .long 0
StackCovered: .long 0
E820Covered: .long 0
E820Budget: .long 0
MemoryFailureText: .asciz "RC95LDR: E820 destination rejected"
CrcFailureText: .asciz "RC95LDR: payload CRC mismatch"
FailureText: .asciz "RC95LDR: Stage1 EDD/B95I error"
#ifdef RC95LDR_STAGE1_LONG_MODE
LongModeFailureText: .asciz "RC95LDR: CPU lacks AMD64 long mode, NX or SSE2"
#endif
A20FailureText: .asciz "RC95LDR: A20 enable/verify failed"

.balign 4
.global Stage1Config
Stage1Config:
    .long B95C_SIGNATURE
    .word B95C_VERSION
    .word 32
    .long 0
    .long 0
    .long 0
    .long 0
    .long 0
    .long B95C_SECTOR_SHIFT_DISK
