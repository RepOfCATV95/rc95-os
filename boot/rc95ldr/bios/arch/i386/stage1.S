/* RC95LDR BIOS Stage 1: EDD conventional-buffer B95I loader (MASM).
 *
 * Built twice from this source: the default i386 image enters the payload in
 * 32-bit protected mode; with RC95LDR_STAGE1_LONG_MODE (ARCH=amd64) the same
 * EDD/B95I loader continues from protected mode into IA-32e mode and enters
 * the payload in 64-bit mode (see gas/stage1.S for the reference sequence and
 * include/rc95ldrbiosamd64stage1.h for the layout). ML cannot assemble
 * 64-bit code, so the final 64-bit stub is carried as DB bytes.
 */
#include <asm.inc>
#ifdef RC95LDR_STAGE1_LONG_MODE
#include <rc95ldrbiosamd64stage1.h>
/* The amd64 build does not get asm.inc's _M_IX86 CPU/model preamble. Select
   the CPU before any segment is opened so USE32 gets 32-bit addressing. */
.586P
#endif

.code16
PUBLIC Rc95LdrBiosStage1Entry
B95I_SIGNATURE EQU HEX(49353942)
B95I_VERSION EQU 1
B95I_HEADER_SIZE EQU 536
B95I_MAX_SEGMENTS EQU 16
B95C_SIGNATURE EQU HEX(43353942)
B95C_VERSION EQU 2
B95C_SECTOR_SHIFT_DISK EQU 9
B95C_SECTOR_SHIFT_CD EQU 11
B95H_SIGNATURE EQU HEX(48353942)
B95H_PHYSICAL EQU HEX(6f00)
DAP_PHYSICAL EQU HEX(6f40)
MANIFEST_PHYSICAL EQU HEX(7000)
STAGE1_STACK_TOP EQU HEX(6e00)
#ifdef RC95LDR_STAGE1_LONG_MODE
B95H_MODE_AMD64 EQU 1
LM_PML4 EQU RC95LDR_BIOS_AMD64_S1_PML4
LM_PDPT EQU RC95LDR_BIOS_AMD64_S1_PDPT
LM_PD EQU RC95LDR_BIOS_AMD64_S1_PD
LM_PT EQU RC95LDR_BIOS_AMD64_S1_PT
LM_GDT EQU RC95LDR_BIOS_AMD64_S1_GDT
LM_GDTR EQU RC95LDR_BIOS_AMD64_S1_GDTR
LM_IDTR EQU RC95LDR_BIOS_AMD64_S1_IDTR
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
    mov si, OFFSET Stage1Config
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
    cmp DWORD PTR [si + 16], HEX(00100000)
    jb Stage1Failure
    test DWORD PTR [si + 16], HEX(0f)
    jnz Stage1Failure
    cmp DWORD PTR [si + 20], HEX(00100000)
    jb Stage1Failure
    mov eax, DWORD PTR [si + 28]
    cmp eax, B95C_SECTOR_SHIFT_DISK
    je Stage1DiskImage
    cmp eax, B95C_SECTOR_SHIFT_CD
    jne Stage1Failure

    /* The hybrid MBR uses the same CD image on 512-byte EDD disks.
       Stage 0 preserves EBP/EDI on its validated resident-image path. */
    cmp ebp, HEX(48353952)
    jne Stage1OpticalImage
    cmp edi, 16
    jb Stage1Failure
    cmp edi, HEX(3fffffff)
    ja Stage1Failure
    mov DWORD PTR [BootImageBaseLba], edi
    mov BYTE PTR [HybridBoot], 1
    cmp DWORD PTR [si + 24], 1
    jb Stage1Failure
    jmp Stage1ConfigValidated

Stage1OpticalImage:
    /* A no-emulation El Torito drive exposes 2048-byte blocks. Resolve the
       boot image's ISO RBA so B95I extents remain relative to that image. */
    mov BYTE PTR [HEX(6f80)], HEX(13)
    mov BYTE PTR [HEX(6f81)], 0
    mov BYTE PTR [HEX(6f82)], 0
    mov BYTE PTR [HEX(6f83)], 0
    mov DWORD PTR [HEX(6f84)], 0
    mov WORD PTR [HEX(6f88)], 0
    mov WORD PTR [HEX(6f8a)], 0
    mov WORD PTR [HEX(6f8c)], 0
    mov WORD PTR [HEX(6f8e)], 0
    mov DWORD PTR [HEX(6f90)], 0
    xor ax, ax
    mov ds, ax
    mov es, ax
    mov eax, HEX(4b01)
    mov dl, BYTE PTR [BootDrive]
    mov si, HEX(6f80)
    int HEX(13)
    /* Firmware may clobber DS; preserve flags before normalizing it. */
    pushf
    xor ax, ax
    mov ds, ax
    pop WORD PTR [BiosFlags]
    push WORD PTR [BiosFlags]
    popf
    cld
    jc Stage1Failure
    cmp BYTE PTR [HEX(6f80)], HEX(13)
    jb Stage1Failure
    cmp BYTE PTR [HEX(6f81)], 0
    jne Stage1Failure
    mov al, BYTE PTR [BootDrive]
    cmp BYTE PTR [HEX(6f82)], al
    jne Stage1Failure
    mov eax, DWORD PTR [HEX(6f84)]
    test eax, eax
    jz Stage1Failure
    mov DWORD PTR [BootImageBaseLba], eax
    mov si, OFFSET Stage1Config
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
    cmp WORD PTR [HEX(413)], (RC95LDR_BIOS_AMD64_S1_AREA_BASE + RC95LDR_BIOS_AMD64_S1_AREA_LENGTH) / 1024
    jb Stage1Failure
#endif

    /* Require extended reads, not optional flat-address DAP support. */
    push ds
    push es
    xor ax, ax
    mov ds, ax
    mov es, ax
    mov bx, HEX(55aa)
    mov ah, HEX(41)
    mov dl, BYTE PTR [BootDrive]
    int HEX(13)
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
    cmp bx, HEX(aa55)
    jne Stage1Failure
    test cl, 1
    jz Stage1Failure

    /* Read the fixed-size B95I manifest to the reserved HEX(7000) buffer. */
    mov BYTE PTR [DAP_PHYSICAL], HEX(10)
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
    test eax, HEX(fff)
    jnz Stage1Failure
    mov edx, DWORD PTR [si + 16]
    cmp edx, HEX(00100000)
    jb Stage1Failure
    test edx, HEX(fff)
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
    test eax, HEX(fff)
    jnz Stage1Failure
    mov edx, DWORD PTR [di + 16]
    cmp edx, HEX(00100000)
    jb Stage1Failure
    test edx, HEX(fff)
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
    cmp WORD PTR [HEX(413)], 68
    jb Stage1Failure
    /* High-memory EDD flat-address transfers require A20 to be active first. */
    push ds
    push es
    mov ax, HEX(2401)
    int HEX(15)
    xor ax, ax
    mov ds, ax
    mov ax, HEX(ffff)
    mov es, ax
    in al, HEX(92)
    or al, HEX(02)
    and al, HEX(fe)
    out HEX(92), al

    /* Non-destructive alias test: 0000:0500 must not alias FFFF:0510. */
    mov al, BYTE PTR ds:[HEX(0500)]
    mov ah, BYTE PTR es:[HEX(0510)]
    push ax
    mov BYTE PTR ds:[HEX(0500)], HEX(00)
    mov BYTE PTR es:[HEX(0510)], HEX(ff)
    cmp BYTE PTR ds:[HEX(0500)], HEX(00)
    pop ax
    mov BYTE PTR ds:[HEX(0500)], al
    mov BYTE PTR es:[HEX(0510)], ah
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
    test eax, HEX(fff)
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
    cmp eax, HEX(00100000)
    jb Stage1Failure
    test eax, HEX(fff)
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
    mov WORD PTR [DAP_PHYSICAL + 6], HEX(1000)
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
    sub ecx, HEX(80000)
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
    lgdt FWORD PTR [Stage1Gdtr]
    mov eax, cr0
    or eax, 1
    mov cr0, eax
    DB HEX(66), HEX(ea)
    DD OFFSET Stage1ProtectedEntry
    DW HEX(0008)

/* Establish a flat ES cache only while copying; BIOS calls always see
   conventional real-mode segments. A20 has already been verified. */
CopyBounceBuffer:
    pushf
    cli
    pushad
    push ds
    push es
    lgdt FWORD PTR [Stage1Gdtr]
    mov eax, cr0
    or eax, 1
    mov cr0, eax
    mov ax, HEX(10)
    mov es, ax
    mov eax, cr0
    and eax, HEX(fffffffe)
    mov cr0, eax
    mov edi, DWORD PTR [CurrentAddress]
    mov eax, DWORD PTR [ChunkSectors]
    mov ecx, DWORD PTR [SectorShift]
    shl eax, cl
    shr eax, 2
    mov ecx, eax
    cld
    xor esi, esi
    mov ax, HEX(1000)
    mov ds, ax
    DB HEX(67), HEX(66), HEX(f3), HEX(a5)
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
    mov di, HEX(6fa0)
    mov DWORD PTR [HEX(6fb4)], 1
    mov eax, HEX(e820)
    mov edx, HEX(534d4150)
    mov ecx, 24
    int HEX(15)
    pushf
    push eax
    xor ax, ax
    mov ds, ax
    mov es, ax
    pop eax
    popf
    jc Stage1MemoryFailure
    cmp eax, HEX(534d4150)
    jne Stage1MemoryFailure
    cmp ecx, 20
    jb Stage1MemoryFailure
    cmp ecx, 24
    jb E820Enabled
    test DWORD PTR [HEX(6fb4)], 1
    jz E820Continue
E820Enabled:
    cmp DWORD PTR [HEX(6fa4)], 0
    jne E820Continue
    mov eax, DWORD PTR [HEX(6fa8)]
    mov edx, DWORD PTR [HEX(6fac)]
    mov ecx, eax
    or ecx, edx
    jz E820Continue
    add eax, DWORD PTR [HEX(6fa0)]
    adc edx, 0
    jc Stage1MemoryFailure
    mov ecx, DWORD PTR [HEX(6fa0)]
    cmp ecx, DWORD PTR [OuterEnd]
    jae E820Continue
    test edx, edx
    jnz E820Intersects
    cmp eax, DWORD PTR [OuterBase]
    jbe E820Continue
E820Intersects:
    cmp DWORD PTR [HEX(6fb0)], 1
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
    lgdt FWORD PTR [Stage1Gdtr]
    mov eax, cr0
    or eax, 1
    mov cr0, eax
    mov ax, HEX(10)
    mov es, ax
    mov eax, cr0
    and eax, HEX(fffffffe)
    mov cr0, eax
    mov edi, DWORD PTR [si + 16]
    mov ecx, DWORD PTR [si + 8]
    mov eax, HEX(ffffffff)
VerifyCrcByte:
    movzx edx, BYTE PTR es:[edi]
    xor eax, edx
    mov bl, 8
VerifyCrcBit:
    shr eax, 1
    jnc VerifyCrcNextBit
    xor eax, HEX(edb88320)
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
    mov ah, HEX(42)
    mov si, DAP_PHYSICAL
    int HEX(13)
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
   EAX/ECX/EDX (CPUID also EBX); EFLAGS (including IF and ID) is restored. */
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
    mov eax, HEX(80000000)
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
    mov si, OFFSET LongModeFailureText
    jmp Stage1Print
#endif

Stage1A20Failure:
    cld
    mov si, OFFSET A20FailureText
    jmp Stage1Print

Stage1Failure:
    cld
    mov si, OFFSET FailureText
Stage1Print:
    cld
    lodsb
    test al, al
    jz Stage1Halt
    mov ah, HEX(0e)
    xor bx, bx
    int HEX(10)
    jmp Stage1Print
Stage1Halt:
    cli
    hlt
    jmp Stage1Halt

/* Close the 16-bit code segment before opening the protected-mode segment. */
#ifdef RC95LDR_STAGE1_LONG_MODE
.endcode16
/* An explicit USE32 segment: the amd64 build has no .MODEL, so the .code32
   macro is unavailable. Memory operands below use numeric addresses or
   register bases only, which need no ASSUME. */
STAGE1_PM SEGMENT USE32 PUBLIC 'CODE'
Stage1ProtectedEntry:
    mov ax, HEX(0010)
    mov ds, ax
    mov es, ax
    mov fs, ax
    mov gs, ax
    mov ss, ax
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
    mov edi, LM_PML4
    mov DWORD PTR [edi], LM_PDPT + RC95LDR_BIOS_AMD64_S1_PTE_TABLE
    mov edi, LM_PDPT + HEX(00)
    mov DWORD PTR [edi], LM_PD + HEX(0000) + RC95LDR_BIOS_AMD64_S1_PTE_TABLE
    mov edi, LM_PDPT + HEX(08)
    mov DWORD PTR [edi], LM_PD + HEX(1000) + RC95LDR_BIOS_AMD64_S1_PTE_TABLE
    mov edi, LM_PDPT + HEX(10)
    mov DWORD PTR [edi], LM_PD + HEX(2000) + RC95LDR_BIOS_AMD64_S1_PTE_TABLE
    mov edi, LM_PDPT + HEX(18)
    mov DWORD PTR [edi], LM_PD + HEX(3000) + RC95LDR_BIOS_AMD64_S1_PTE_TABLE

    /* 3. PD0[0] -> PT0 (4-KiB pages for the first 2 MiB); the remaining 2047
       directory entries are 2-MiB RW+X identity leaves up to 4 GiB. The high
       dword of every leaf stays zero from the clear above. */
    mov edi, LM_PD
    mov DWORD PTR [edi], LM_PT + RC95LDR_BIOS_AMD64_S1_PTE_TABLE
    mov edi, LM_PD + 8
    mov eax, HEX(00200000) + RC95LDR_BIOS_AMD64_S1_PTE_LARGE
    mov ecx, 2047
Stage1BuildLargePages:
    mov DWORD PTR [edi], eax
    add eax, HEX(00200000)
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
    and eax, HEX(fffffffd)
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

    /* 5. GDT and emergency IA-32e exception gates (vectors 0..31). */
    mov edi, LM_GDT + HEX(08)
    mov DWORD PTR [edi], RC95LDR_BIOS_AMD64_S1_DESC_LOW
    mov edi, LM_GDT + HEX(0c)
    mov DWORD PTR [edi], RC95LDR_BIOS_AMD64_S1_DESC_CODE64
    mov edi, LM_GDT + HEX(10)
    mov DWORD PTR [edi], RC95LDR_BIOS_AMD64_S1_DESC_LOW
    mov edi, LM_GDT + HEX(14)
    mov DWORD PTR [edi], RC95LDR_BIOS_AMD64_S1_DESC_DATA
    mov edi, LM_GDT + HEX(18)
    mov DWORD PTR [edi], RC95LDR_BIOS_AMD64_S1_DESC_LOW
    mov edi, LM_GDT + HEX(1c)
    mov DWORD PTR [edi], RC95LDR_BIOS_AMD64_S1_DESC_CODE32
    mov edi, LM_GDTR
    mov WORD PTR [edi], RC95LDR_BIOS_AMD64_S1_GDT_LIMIT
    mov edi, LM_GDTR + 2
    mov DWORD PTR [edi], LM_GDT

    mov edi, RC95LDR_BIOS_AMD64_S1_EMERGENCY_IDT
    mov eax, OFFSET Stage1Emergency64
    mov ecx, 32
Stage1BuildEmergencyIdt:
    mov WORD PTR [edi], ax
    mov WORD PTR [edi + 2], RC95LDR_BIOS_AMD64_S1_SEL_CODE64
    mov WORD PTR [edi + 4], HEX(8e00)
    mov edx, eax
    shr edx, 16
    mov WORD PTR [edi + 6], dx
    add edi, 16
    dec ecx
    jnz Stage1BuildEmergencyIdt
    mov edi, LM_IDTR
    mov WORD PTR [edi], 511
    mov DWORD PTR [edi + 2], RC95LDR_BIOS_AMD64_S1_EMERGENCY_IDT
    /* Visible protected-mode checkpoint, independent of BIOS services. */
    mov edi, HEX(b8000)
    mov DWORD PTR [edi], HEX(1f4d1f50)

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
    mov edi, LM_GDTR
    lgdt FWORD PTR [edi]
    mov edi, LM_IDTR
    lidt FWORD PTR [edi]
    mov eax, cr0
    and eax, RC95LDR_BIOS_AMD64_S1_CR0_KEEP
    or eax, RC95LDR_BIOS_AMD64_S1_CR0_SET
    mov cr0, eax
    DB HEX(ea)
    DD OFFSET Stage1Long64
    DW RC95LDR_BIOS_AMD64_S1_SEL_CODE64

/* 64-bit stub, as bytes (verified against gas/stage1.S by
   tests/amd64_stage1_long_mode_tests.py). In order:
     mov eax, SEL_DATA; mov ds/es/ss, ax; xor eax, eax; mov fs/gs, ax
     mov esp, [B95H_PHYSICAL + 20]; and rsp, -16; sub rsp, 32
     mov ecx, B95H_PHYSICAL; mov edi, ecx
     mov eax, [Stage1Config + 20]; call rax; cli; hlt; jmp $-3 */
Stage1Long64:
    /* mov dword ptr [0xb8004], 0x1f4d1f4c (LM) */
    DB HEX(c7), HEX(04), HEX(25)
    DD HEX(b8004)
    DD HEX(1f4d1f4c)
    DB HEX(b8), HEX(10), HEX(00), HEX(00), HEX(00)
    DB HEX(8e), HEX(d8), HEX(8e), HEX(c0), HEX(8e), HEX(d0)
    DB HEX(31), HEX(c0), HEX(8e), HEX(e0), HEX(8e), HEX(e8)
    DB HEX(8b), HEX(24), HEX(25)
    DD B95H_PHYSICAL + 20
    DB HEX(48), HEX(83), HEX(e4), HEX(f0)
    DB HEX(48), HEX(83), HEX(ec), HEX(20)
    DB HEX(b9)
    DD B95H_PHYSICAL
    DB HEX(89), HEX(cf)
    DB HEX(8b), HEX(04), HEX(25)
    DD OFFSET Stage1Config + 20
    DB HEX(ff), HEX(d0)
Stage1LongReturned:
    /* Payload returned: display RT, then halt. */
    DB HEX(c7), HEX(04), HEX(25)
    DD HEX(b8008)
    DD HEX(4f544f52)
    DB HEX(fa), HEX(f4), HEX(eb), HEX(fc)
Stage1Emergency64:
    /* Fatal exception: no stack-dependent calls or attempt to resume. */
    DB HEX(c7), HEX(04), HEX(25)
    DD HEX(b8008)
    DD HEX(4f584f45)
    DB HEX(fa), HEX(f4), HEX(eb), HEX(fc)
STAGE1_PM ENDS
#else
.endcode16
.code32
Stage1ProtectedEntry:
    mov ax, HEX(0010)
    mov ds, ax
    mov es, ax
    mov fs, ax
    mov gs, ax
    mov ss, ax
    mov esp, DWORD PTR [B95H_PHYSICAL + 20]
    and esp, HEX(fffffff0)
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

_TEXT ENDS
#endif
.code16
ALIGN 8
Stage1Gdt:
    DQ 0
    DW HEX(ffff), HEX(0000), HEX(9a00), HEX(00cf)
    DW HEX(ffff), HEX(0000), HEX(9200), HEX(00cf)
    DW HEX(ffff), HEX(0000), HEX(9200), HEX(00cf)
    DW HEX(ffff), HEX(0000), HEX(9200), HEX(00cf)
    DW HEX(ffff), HEX(0000), HEX(9200), HEX(00cf)
    DW HEX(ffff), HEX(0000), HEX(9200), HEX(00cf)
Stage1GdtEnd:
Stage1Gdtr:
    DW (Stage1GdtEnd - Stage1Gdt) - 1
    DD OFFSET Stage1Gdt

ALIGN 4
BootDrive BYTE 0
HybridBoot BYTE 0
BiosFlags WORD 0
SectorShift DWORD 0
BootImageBaseLba DWORD 0
ManifestReadSectors WORD 0
SegmentsRemaining DWORD 0
ManifestEndLba DWORD 0
BytesRemaining DWORD 0
SectorsRemaining DWORD 0
CurrentLba DWORD 0
CurrentAddress DWORD 0
ChunkSectors DWORD 0
OuterRemaining DWORD 0
InnerRemaining DWORD 0
OuterBase DWORD 0
OuterEnd DWORD 0
OuterLba DWORD 0
OuterLbaEnd DWORD 0
InnerBase DWORD 0
InnerEnd DWORD 0
InnerLba DWORD 0
InnerLbaEnd DWORD 0
SegmentBase DWORD 0
SegmentEnd DWORD 0
EntryCovered DWORD 0
StackCovered DWORD 0
E820Covered DWORD 0
E820Budget DWORD 0
MemoryFailureText BYTE "RC95LDR: E820 destination rejected", 0
CrcFailureText BYTE "RC95LDR: payload CRC mismatch", 0
FailureText BYTE "RC95LDR: Stage1 EDD/B95I error", 0
A20FailureText BYTE "RC95LDR: A20 enable/verify failed", 0
#ifdef RC95LDR_STAGE1_LONG_MODE
LongModeFailureText BYTE "RC95LDR: CPU lacks AMD64 long mode, NX or SSE2", 0
#endif

ALIGN 4
PUBLIC Stage1Config
Stage1Config:
    DD B95C_SIGNATURE
    DW B95C_VERSION
    DW 32
    DD 0
    DD 0
    DD 0
    DD 0
    DD 0
    DD B95C_SECTOR_SHIFT_DISK

.endcode16
END
