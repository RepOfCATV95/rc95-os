#include <asm.inc>

/*
 * RC95LDR El Torito no-emulation boot image Stage 0.
 *
 * The BIOS loads the complete boot image at 07C0:0000. The image layout is:
 *   physical HEX(07C00)  512-byte CD boot sector
 *   physical HEX(07E00)  B95S Stage-1 header (512-byte padded slot)
 *   physical HEX(08000)  Stage-1 image, already resident from the El Torito load
 *
 * mkrc95biosimage.py emits this image and the ISO builder must set the El
 * Torito load segment to HEX(07C0) and load-sector count to ceil(image/512).
 * No disk-relative LBA assumptions or FreeLoader services are used here.
 */
.code16
PUBLIC _Rc95LdrBiosCdStage0
_Rc95LdrBiosCdStage0:
    cli
    /* Normalize El Torito's default CS=07C0, IP=0000 to CS=0000, IP=7C06. */
    .byte HEX(0EA)
    .word HEX(07C06)
    .word HEX(0000)

CdStage0Normalized:
    cld
    xor ax, ax
    mov ds, ax
    mov es, ax
    mov ss, ax
    mov sp, HEX(07C00)
    sti
    mov byte ptr [BootDrive], dl

    jmp CdValidate

CdReload:
    mov byte ptr [Reloaded], 1
    mov dl, byte ptr [BootDrive]
    /* Some BIOS implementations load only the first optical block despite
       the catalog count. Obtain the actual boot-image RBA and explicitly
       read the resident prefix into a non-overlapping scratch buffer. */
    mov si, offset CdBootSpec
    mov ax, HEX(04B01)
    int HEX(013)
    jc CdBootFailure
    xor ax, ax
    mov ds, ax
    mov es, ax
    mov eax, dword ptr [CdBootSpec + 4]
    mov dword ptr [CdReadPacket + 8], eax
    mov si, offset CdReadPacket
    mov dl, byte ptr [BootDrive]
    mov ah, HEX(042)
    int HEX(013)
    jc CdBootFailure
    cld
    mov ax, HEX(07E0)
    mov es, ax
    mov ax, HEX(01000)
    mov ds, ax
    mov si, 512
    xor di, di
    mov cx, HEX(04300)
    rep movsw
    xor ax, ax
    mov ds, ax
    mov es, ax

CdValidate:
    /* Validate the B95S header which was loaded with the boot image. */
    cmp dword ptr [HEX(07E00)], HEX(053353942)
    jne CdRetry
    cmp dword ptr [HEX(07E04)], HEX(00200001)
    jne CdRetry
    cmp dword ptr [HEX(07E08)], HEX(08000)
    jne CdRetry
    mov eax, dword ptr [HEX(07E18)]
    or eax, dword ptr [HEX(07E1C)]
    jne CdRetry

    mov ecx, dword ptr [HEX(07E0C)]
    test ecx, ecx
    jz CdRetry
    cmp ecx, HEX(08000)
    ja CdRetry

    mov eax, dword ptr [HEX(07E10)]
    cmp eax, ecx
    jae CdRetry
    add eax, HEX(08000)
    mov word ptr [EntryFarPointer], ax

    /* Stage 1 occupies physical HEX(08000) and is already loaded by El Torito. */
    mov si, HEX(08000)
    mov cx, word ptr [HEX(07E0C)]
    mov eax, -1
CdCrcByte:
    xor al, byte ptr [si]
    mov bl, 8
CdCrcBit:
    shr eax, 1
    jnc CdCrcNoXor
    xor eax, HEX(0EDB88320)
CdCrcNoXor:
    dec bl
    jnz CdCrcBit
    inc si
    loop CdCrcByte
    not eax
    cmp eax, dword ptr [HEX(07E14)]
    jne CdRetry

    mov dl, byte ptr [BootDrive]
    xor ax, ax
    mov ds, ax
    mov es, ax
    /* FF /5 with a 16-bit absolute m16:16 pointer (4-byte far pointer). */
    db HEX(0FF), HEX(02E)
    dw offset EntryFarPointer

CdRetry:
    cmp byte ptr [Reloaded], 0
    je CdReload
CdBootFailure:
    cld
    xor ax, ax
    mov ds, ax
    mov si, offset FailureText
CdPrint:
    lodsb
    test al, al
    jz CdHalt
    mov ah, HEX(0E)
    xor bx, bx
    int HEX(010)
    jmp CdPrint
CdHalt:
    cli
    hlt
    jmp CdHalt

.align 4
BootDrive:
    .byte 0
Reloaded:
    .byte 0
EntryFarPointer:
    .word 0, 0
.align 4
CdBootSpec:
    .byte 19
    db 18 dup (0)
.align 4
CdReadPacket:
    .byte 16, 0
    .word 17
    .word 0, HEX(01000)
    .long 0, 0
FailureText:
    .asciz "RC95LDR: CD bootstrap error"

.org 510
    .byte HEX(055), HEX(0AA)
.endcode16
END
