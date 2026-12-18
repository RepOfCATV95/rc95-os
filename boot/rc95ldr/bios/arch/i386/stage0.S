#include <asm.inc>

/*
 * RC95LDR BIOS Stage 0 (512-byte boot sector).
 *
 * Input: DL = BIOS boot drive. B95S is read from LBA 1; Stage 1 is
 * loaded from LBA 2 using INT HEX(13) extensions (AH=HEX(42)).
 *
 * B95S layout: signature, version, header size, load address, exact
 * image length, entry offset, CRC-32/IEEE, flags, reserved.
 *
 * This sector deliberately does not parse B95I or call the protected-mode
 * manifest loader. It only loads and verifies the low-memory Stage-1 image.
 */
.code16
PUBLIC _Rc95LdrBiosStage0
_Rc95LdrBiosStage0:
    cli
    cld
    xor ax, ax
    mov ds, ax
    mov es, ax
    mov ss, ax
    mov sp, HEX(07C00)
    sti
    mov byte ptr [BootDrive], dl

    /* Require EDD extensions; there is no CHS fallback for this format. */
    mov bx, HEX(055AA)
    mov ah, HEX(041)
    mov dl, byte ptr [BootDrive]
    int HEX(013)
    jc BootFailure
    cmp bx, HEX(0AA55)
    jne BootFailure
    test cl, 1
    jz BootFailure

    /* Read the single B95S header sector from LBA 1 to 0000:0600. */
    /* The initial DAP is fully initialized in the sector. */
    mov si, OFFSET DiskPacket
    mov dl, byte ptr [BootDrive]
    mov ah, 42h
    int 13h

    jc BootFailure

    xor ax, ax
    mov ds, ax
    mov es, ax

    /* Validate fixed header fields before using any address or length. */
    mov si, HEX(0600)
    mov eax, dword ptr [si]
    cmp eax, HEX(053353942)
    jne BootFailure
    cmp dword ptr [si + 4], HEX(00200001)
    jne BootFailure
    mov eax, dword ptr [si + 28]
    or eax, dword ptr [si + 24]
    jnz BootFailure
    mov eax, dword ptr [si + 8]
    cmp eax, HEX(08000)
    jne BootFailure
    mov ecx, dword ptr [si + 12]
    test ecx, ecx
    jz BootFailure
    cmp ecx, HEX(08000)
    ja BootFailure
    mov word ptr [ImageLength], cx
    mov eax, dword ptr [si + 16]
    cmp eax, ecx
    jae BootFailure
    add ax, HEX(08000)
    mov word ptr [EntryFarPointer], ax

    /* EDD DAP supports the complete Stage-1 extent in one transfer.
       The packager caps Stage 1 at the 32-KiB CS=0 window. */
    mov ax, word ptr [ImageLength]
    add ax, 511
    shr ax, 9
    /* Length validation above guarantees 1..64 sectors. */
    mov word ptr [DiskPacket + 2], ax
    mov word ptr [DiskPacket + 4], 0
    mov word ptr [DiskPacket + 6], HEX(0800)
    inc word ptr [DiskPacket + 8]
    mov si, offset DiskPacket
    mov dl, byte ptr [BootDrive]
    mov ah, HEX(042)
    int HEX(013)
    jc BootFailure
    xor ax, ax
    mov ds, ax
    mov es, ax

    /* CRC-32/IEEE over ImageLength bytes (exclude sector padding). */
    mov eax, HEX(0FFFFFFFF)
    mov si, HEX(08000)
    mov cx, word ptr [ImageLength]
CrcByte:
    xor al, byte ptr [si]
    mov bl, 8
CrcBit:
    shr eax, 1
    jnc CrcNoXor
    xor eax, HEX(0EDB88320)
CrcNoXor:
    dec bl
    jnz CrcBit
    inc si
    loop CrcByte
    not eax
    mov si, HEX(0614)
    cmp eax, dword ptr [si]
    jne BootFailure

    mov dl, byte ptr [BootDrive]
    xor ax, ax
    mov ds, ax
    mov es, ax
    /* FF /5 with a 16-bit absolute memory operand: JMP FAR m16:16. */
    db HEX(0FF), HEX(02E)
    dw offset EntryFarPointer

BootFailure:
    xor ax, ax
    mov ds, ax
    mov es, ax
    mov ax, HEX(0E45)
    xor bx, bx
    int HEX(010)
FailureHalt:
    cli
    hlt
    jmp FailureHalt

.align 4
BootDrive:
    .byte 0
ImageLength:
    .word 0
EntryFarPointer:
    .word 0, 0
DiskPacket:
    .byte 16, 0
    .word 1
    .word HEX(0600), 0
    .long 1, 0

/* Explicit forward padding: a negative count is an assembly error. */
    db (510 - ($ - _Rc95LdrBiosStage0)) dup (0)
    .byte HEX(055), HEX(0AA)
.endcode16
END
