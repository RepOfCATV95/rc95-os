/* RC95LDR BIOS Stage 1: EDD 3.0 flat-address B95I loader (MASM). */
#include <asm.inc>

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

    /* A no-emulation El Torito drive exposes 2048-byte blocks. Resolve the
       boot image's ISO RBA so B95I extents remain relative to that image. */
    mov BYTE PTR [HEX(6f80)], HEX(12)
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
    pushf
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
    mov eax, DWORD PTR [HEX(6f90)]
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

    /* Require EDD extensions; the 24-byte flat-address DAP is mandatory. */
    push ds
    push es
    xor ax, ax
    mov ds, ax
    mov es, ax
    mov bx, HEX(55aa)
    mov ah, HEX(41)
    mov dl, BYTE PTR [BootDrive]
    int HEX(13)
    pushf
    pop WORD PTR [BiosFlags]
    pop es
    pop ds
    push WORD PTR [BiosFlags]
    popf
    cld
    jc Stage1Failure
    cmp bx, HEX(aa55)
    jne Stage1Failure
    /* A 16-byte EDD 1.x/2.x DAP cannot carry the high-memory flat buffer. */
    cmp ah, HEX(30)
    jb Stage1Failure
    test cl, 1
    jz Stage1Failure

    /* Read the fixed-size B95I manifest to the reserved HEX(7000) buffer. */
    mov BYTE PTR [DAP_PHYSICAL], HEX(18)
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
    mov WORD PTR [DAP_PHYSICAL + 4], HEX(ffff)
    mov WORD PTR [DAP_PHYSICAL + 6], HEX(ffff)
    /* EDD 3.0 DAP layout: 64-bit LBA at +8, flat buffer at +16. */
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

    /* Segment extents are page-aligned and loaded with 24-byte EDD DAPs.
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
    cmp eax, 127
    jbe ChunkSizeReady
    mov eax, 127
ChunkSizeReady:
    mov WORD PTR [DAP_PHYSICAL + 2], ax
    mov WORD PTR [DAP_PHYSICAL + 4], HEX(ffff)
    mov WORD PTR [DAP_PHYSICAL + 6], HEX(ffff)
    /* EDD 3.0 DAP: LBA precedes the 64-bit flat destination address. */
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
    add si, 32
    dec DWORD PTR [SegmentsRemaining]
    jmp LoadNextSegment

AllSegmentsLoaded:
    /* Do not switch stacks or call Stage1Main until its code and the complete
       16-KiB protected stack are both contained in loaded B95I extents. */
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
    sub ecx, HEX(4000)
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
    mov BYTE PTR [B95H_PHYSICAL + 10], 0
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

ReadExtended:
    pushad
    push ds
    push es
    xor ax, ax
    mov ds, ax
    mov es, ax
    mov dl, BYTE PTR [BootDrive]
    mov ah, HEX(42)
    mov si, DAP_PHYSICAL
    int HEX(13)
    pushf
    pop WORD PTR [BiosFlags]
    pop es
    pop ds
    popad
    push WORD PTR [BiosFlags]
    popf
    cld
    ret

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
FailureText BYTE "RC95LDR: Stage1 EDD/B95I error", 0
A20FailureText BYTE "RC95LDR: A20 enable/verify failed", 0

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
