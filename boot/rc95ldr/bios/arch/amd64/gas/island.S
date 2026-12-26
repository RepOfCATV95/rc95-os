/* RC95LDR AMD64 BIOS bridge: relocatable 16-bit IVT service island.
 *
 * Entry contract (provided by the not-yet-installed long-mode transition):
 *   CS = island physical base >> 4, IP = 0
 *   ES = workspace physical base >> 4, DI = 0x4000 (packet within ES)
 *   DS = 0, SS = workspace physical base >> 4, SP = 0x3000
 *   packet ABI version/size and all physical slots already validated
 *
 * This image is the real-mode service half only. It is not a long-mode
 * transition by itself. The return label is a far-return target for the
 * transition's 16-bit caller.
 */
.intel_syntax noprefix
#include "../../../include/rc95ldrbiosamd64abi.h"
.section .text
.code16
.set Rc95LdrBiosAmd64IslandImageStart, .
.global Rc95LdrBiosAmd64IslandEntry
.global Rc95LdrBiosAmd64IslandReturn
.global Rc95LdrBiosAmd64IslandFaultHandler
.global Rc95LdrBiosAmd64IslandImageEnd

.equ PACKET_INTERRUPT, RC95LDR_BIOS_AMD64_PACKET_OFF_INTERRUPT
.equ PACKET_REGISTERS, RC95LDR_BIOS_AMD64_PACKET_REGISTERS_OFFSET
.equ REG_EAX, RC95LDR_BIOS_AMD64_REG_OFF_EAX
.equ REG_EBX, RC95LDR_BIOS_AMD64_REG_OFF_EBX
.equ REG_ECX, RC95LDR_BIOS_AMD64_REG_OFF_ECX
.equ REG_EDX, RC95LDR_BIOS_AMD64_REG_OFF_EDX
.equ REG_ESI, RC95LDR_BIOS_AMD64_REG_OFF_ESI
.equ REG_EDI, RC95LDR_BIOS_AMD64_REG_OFF_EDI
.equ REG_EBP, RC95LDR_BIOS_AMD64_REG_OFF_EBP
.equ REG_EFLAGS, RC95LDR_BIOS_AMD64_REG_OFF_EFLAGS
.equ REG_DS, RC95LDR_BIOS_AMD64_REG_OFF_DS
.equ REG_ES, RC95LDR_BIOS_AMD64_REG_OFF_ES
.equ REG_FS, RC95LDR_BIOS_AMD64_REG_OFF_FS
.equ REG_GS, RC95LDR_BIOS_AMD64_REG_OFF_GS

.if PACKET_REGISTERS != 80
.error "AMD64 BIOS packet register offset mismatch"
.endif

Rc95LdrBiosAmd64IslandEntry:
    /* Save packet addressing before BIOS registers are loaded. */
    mov WORD PTR cs:[IslandWorkspaceSegment], es
    mov WORD PTR cs:[IslandPacketOffset], di

    /* The IVT is always addressed through physical 0000:0000. */
    xor ax, ax
    mov ds, ax
    movzx bx, BYTE PTR es:[di + PACKET_INTERRUPT]
    shl bx, 2
    mov ax, WORD PTR ds:[bx]
    mov WORD PTR cs:[IslandVectorOffset], ax
    mov ax, WORD PTR ds:[bx + 2]
    mov WORD PTR cs:[IslandVectorSegment], ax

    /* Stage requested segment values before ES/DS become BIOS inputs. */
    mov ax, WORD PTR es:[di + PACKET_REGISTERS + REG_DS]
    mov WORD PTR cs:[IslandInputDs], ax
    mov ax, WORD PTR es:[di + PACKET_REGISTERS + REG_ES]
    mov WORD PTR cs:[IslandInputEs], ax
    mov ax, WORD PTR es:[di + PACKET_REGISTERS + REG_FS]
    mov WORD PTR cs:[IslandInputFs], ax
    mov ax, WORD PTR es:[di + PACKET_REGISTERS + REG_GS]
    mov WORD PTR cs:[IslandInputGs], ax
    mov eax, DWORD PTR es:[di + PACKET_REGISTERS + REG_EFLAGS]
    mov DWORD PTR cs:[IslandInputEflags], eax

    /* Load all BIOS input GPRs; ESP remains the dedicated island stack. */
    /* Stage every requested GPR before changing any segment register. */
    mov eax, DWORD PTR es:[di + PACKET_REGISTERS + REG_EAX]
    mov DWORD PTR cs:[IslandInputEax], eax
    mov eax, DWORD PTR es:[di + PACKET_REGISTERS + REG_EBX]
    mov DWORD PTR cs:[IslandInputEbx], eax
    mov eax, DWORD PTR es:[di + PACKET_REGISTERS + REG_ECX]
    mov DWORD PTR cs:[IslandInputEcx], eax
    mov eax, DWORD PTR es:[di + PACKET_REGISTERS + REG_EDX]
    mov DWORD PTR cs:[IslandInputEdx], eax
    mov eax, DWORD PTR es:[di + PACKET_REGISTERS + REG_ESI]
    mov DWORD PTR cs:[IslandInputEsi], eax
    mov eax, DWORD PTR es:[di + PACKET_REGISTERS + REG_EDI]
    mov DWORD PTR cs:[IslandInputEdi], eax
    mov eax, DWORD PTR es:[di + PACKET_REGISTERS + REG_EBP]
    mov DWORD PTR cs:[IslandInputEbp], eax

    /* Segment setup uses AX; do it before loading the BIOS EAX value. */
    mov ax, WORD PTR cs:[IslandInputEs]
    mov es, ax
    mov ax, WORD PTR cs:[IslandInputFs]
    mov fs, ax
    mov ax, WORD PTR cs:[IslandInputGs]
    mov gs, ax
    mov ax, WORD PTR cs:[IslandInputDs]
    mov ds, ax

    /* Construct the same synthetic IRET frame as a software INT. */
    push WORD PTR cs:[IslandInputEflags]
    push cs
    push 0x400
    cli
    pushf
    pop ax
    and ax, 0xfcff                 /* IF=0 and TF=0 while BIOS handler runs */
    push ax
    popf

    /*
     * Load BIOS GPRs only after AX has been used to prepare the handler flags.
     * No scratch-register writes may follow this block before RETF.
     */
    mov eax, DWORD PTR cs:[IslandInputEax]
    mov ebx, DWORD PTR cs:[IslandInputEbx]
    mov ecx, DWORD PTR cs:[IslandInputEcx]
    mov edx, DWORD PTR cs:[IslandInputEdx]
    mov esi, DWORD PTR cs:[IslandInputEsi]
    mov edi, DWORD PTR cs:[IslandInputEdi]
    mov ebp, DWORD PTR cs:[IslandInputEbp]

    push WORD PTR cs:[IslandVectorSegment]
    push WORD PTR cs:[IslandVectorOffset]
    retf

    /* BIOS IRET lands here at the fixed, packet-visible return offset. */
    .org 0x400
Rc95LdrBiosAmd64IslandReturn:
    /* Preserve the IRET flags, then keep IRQs masked during snapshot. */
    pushfd
    cli
    pop DWORD PTR cs:[IslandOutputEflags]

    /* Snapshot all outputs before using scratch registers or segments. */
    mov DWORD PTR cs:[IslandOutputEax], eax
    mov DWORD PTR cs:[IslandOutputEbx], ebx
    mov DWORD PTR cs:[IslandOutputEcx], ecx
    mov DWORD PTR cs:[IslandOutputEdx], edx
    mov DWORD PTR cs:[IslandOutputEsi], esi
    mov DWORD PTR cs:[IslandOutputEdi], edi
    mov DWORD PTR cs:[IslandOutputEbp], ebp
    mov ax, ds
    mov WORD PTR cs:[IslandOutputDs], ax
    mov ax, es
    mov WORD PTR cs:[IslandOutputEs], ax
    mov ax, fs
    mov WORD PTR cs:[IslandOutputFs], ax
    mov ax, gs
    mov WORD PTR cs:[IslandOutputGs], ax

    /* Re-establish the workspace packet alias and publish BIOS results. */
    mov ax, WORD PTR cs:[IslandWorkspaceSegment]
    mov es, ax
    mov di, WORD PTR cs:[IslandPacketOffset]
    mov eax, DWORD PTR cs:[IslandOutputEax]
    mov DWORD PTR es:[di + PACKET_REGISTERS + REG_EAX], eax
    mov eax, DWORD PTR cs:[IslandOutputEbx]
    mov DWORD PTR es:[di + PACKET_REGISTERS + REG_EBX], eax
    mov eax, DWORD PTR cs:[IslandOutputEcx]
    mov DWORD PTR es:[di + PACKET_REGISTERS + REG_ECX], eax
    mov eax, DWORD PTR cs:[IslandOutputEdx]
    mov DWORD PTR es:[di + PACKET_REGISTERS + REG_EDX], eax
    mov eax, DWORD PTR cs:[IslandOutputEsi]
    mov DWORD PTR es:[di + PACKET_REGISTERS + REG_ESI], eax
    mov eax, DWORD PTR cs:[IslandOutputEdi]
    mov DWORD PTR es:[di + PACKET_REGISTERS + REG_EDI], eax
    mov eax, DWORD PTR cs:[IslandOutputEbp]
    mov DWORD PTR es:[di + PACKET_REGISTERS + REG_EBP], eax
    mov eax, DWORD PTR cs:[IslandOutputEflags]
    mov DWORD PTR es:[di + PACKET_REGISTERS + REG_EFLAGS], eax
    mov ax, WORD PTR cs:[IslandOutputDs]
    mov WORD PTR es:[di + PACKET_REGISTERS + REG_DS], ax
    mov ax, WORD PTR cs:[IslandOutputEs]
    mov WORD PTR es:[di + PACKET_REGISTERS + REG_ES], ax
    mov ax, WORD PTR cs:[IslandOutputFs]
    mov WORD PTR es:[di + PACKET_REGISTERS + REG_FS], ax
    mov ax, WORD PTR cs:[IslandOutputGs]
    mov WORD PTR es:[di + PACKET_REGISTERS + REG_GS], ax
    retf

    .org 0x600
IslandWorkspaceSegment: .word 0
IslandPacketOffset:    .word 0
IslandVectorOffset:    .word 0
IslandVectorSegment:   .word 0
IslandInputDs:         .word 0
IslandInputEs:         .word 0
IslandInputFs:         .word 0
IslandInputGs:         .word 0
IslandInputEflags:     .long 0
IslandInputEax:        .long 0
IslandInputEbx:        .long 0
IslandInputEcx:        .long 0
IslandInputEdx:        .long 0
IslandInputEsi:        .long 0
IslandInputEdi:        .long 0
IslandInputEbp:        .long 0
IslandOutputEax:       .long 0
IslandOutputEbx:       .long 0
IslandOutputEcx:       .long 0
IslandOutputEdx:       .long 0
IslandOutputEsi:       .long 0
IslandOutputEdi:       .long 0
IslandOutputEbp:       .long 0
IslandOutputEflags:    .long 0
IslandOutputDs:        .word 0
IslandOutputEs:        .word 0
IslandOutputFs:        .word 0
IslandOutputGs:        .word 0
.org RC95LDR_BIOS_AMD64_FAULT_HANDLER_OFFSET
Rc95LdrBiosAmd64IslandFaultHandler:
    /* Valid in both 16-bit and 32-bit decode modes; never returns. */
    cli
    cld
Rc95LdrBiosAmd64IslandFaultHalt:
    hlt
    jmp SHORT Rc95LdrBiosAmd64IslandFaultHalt

Rc95LdrBiosAmd64IslandImageEnd:

/*
 * The .org directives above pin the entry, BIOS return and fail-stop
 * handler. Validate their final flat-binary offsets after linking: GAS
 * cannot resolve these COFF section-relative differences in .if here.
 */


/* ORG/.org fixes the entry, return and emergency-handler offsets;
 * the post-link size/handler checker validates the serialized flat image.
 */
