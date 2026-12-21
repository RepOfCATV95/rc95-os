/* RC95LDR AMD64 BIOS bridge: relocatable 16-bit IVT service island (MASM).
 * Entry: CS=(workspace_base+0x1000)>>4, IP=0; ES=workspace_base>>4,
 * DI=0x4000; DS=0; SS:SP=workspace_base:0x3000.
 * The long-mode transition that establishes this state is separate.
 */
#include <asm.inc>
#include <rc95ldrbiosamd64abi.h>

.code16
PUBLIC Rc95LdrBiosAmd64IslandEntry
PUBLIC Rc95LdrBiosAmd64IslandReturn
PUBLIC Rc95LdrBiosAmd64IslandFaultHandler
PUBLIC Rc95LdrBiosAmd64IslandImageEnd

Rc95LdrBiosAmd64IslandImageStart LABEL BYTE

PACKET_INTERRUPT EQU RC95LDR_BIOS_AMD64_PACKET_OFF_INTERRUPT
PACKET_REGISTERS EQU RC95LDR_BIOS_AMD64_PACKET_REGISTERS_OFFSET
REG_EAX EQU RC95LDR_BIOS_AMD64_REG_OFF_EAX
REG_EBX EQU RC95LDR_BIOS_AMD64_REG_OFF_EBX
REG_ECX EQU RC95LDR_BIOS_AMD64_REG_OFF_ECX
REG_EDX EQU RC95LDR_BIOS_AMD64_REG_OFF_EDX
REG_ESI EQU RC95LDR_BIOS_AMD64_REG_OFF_ESI
REG_EDI EQU RC95LDR_BIOS_AMD64_REG_OFF_EDI
REG_EBP EQU RC95LDR_BIOS_AMD64_REG_OFF_EBP
REG_EFLAGS EQU RC95LDR_BIOS_AMD64_REG_OFF_EFLAGS
REG_DS EQU RC95LDR_BIOS_AMD64_REG_OFF_DS
REG_ES EQU RC95LDR_BIOS_AMD64_REG_OFF_ES
REG_FS EQU RC95LDR_BIOS_AMD64_REG_OFF_FS
REG_GS EQU RC95LDR_BIOS_AMD64_REG_OFF_GS

.ERRNZ (PACKET_REGISTERS - 80)

Rc95LdrBiosAmd64IslandEntry:
    mov WORD PTR cs:[IslandWorkspaceSegment], es
    mov WORD PTR cs:[IslandPacketOffset], di
    xor ax, ax
    mov ds, ax
    movzx bx, BYTE PTR es:[di + PACKET_INTERRUPT]
    shl bx, 2
    mov ax, WORD PTR ds:[bx]
    mov WORD PTR cs:[IslandVectorOffset], ax
    mov ax, WORD PTR ds:[bx + 2]
    mov WORD PTR cs:[IslandVectorSegment], ax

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

    push WORD PTR cs:[IslandInputEflags]
    push cs
    push OFFSET Rc95LdrBiosAmd64IslandReturn
    cli
    pushf
    pop ax
    and ax, HEX(0fcff)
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

ORG HEX(0400)
Rc95LdrBiosAmd64IslandReturn:
    /* Preserve the IRET flags, then keep IRQs masked during snapshot. */
    pushfd
    cli
    pop DWORD PTR cs:[IslandOutputEflags]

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

ORG HEX(0600)
IslandWorkspaceSegment DW 0
IslandPacketOffset DW 0
IslandVectorOffset DW 0
IslandVectorSegment DW 0
IslandInputDs DW 0
IslandInputEs DW 0
IslandInputFs DW 0
IslandInputGs DW 0
IslandInputEflags DD 0
IslandInputEax DD 0
IslandInputEbx DD 0
IslandInputEcx DD 0
IslandInputEdx DD 0
IslandInputEsi DD 0
IslandInputEdi DD 0
IslandInputEbp DD 0
IslandOutputEax DD 0
IslandOutputEbx DD 0
IslandOutputEcx DD 0
IslandOutputEdx DD 0
IslandOutputEsi DD 0
IslandOutputEdi DD 0
IslandOutputEbp DD 0
IslandOutputEflags DD 0
IslandOutputDs DW 0
IslandOutputEs DW 0
IslandOutputFs DW 0
IslandOutputGs DW 0
ORG RC95LDR_BIOS_AMD64_FAULT_HANDLER_OFFSET
Rc95LdrBiosAmd64IslandFaultHandler:
    cli
    cld
Rc95LdrBiosAmd64IslandFaultHalt:
    hlt
    jmp SHORT Rc95LdrBiosAmd64IslandFaultHalt

Rc95LdrBiosAmd64IslandImageEnd:

.ERRNZ ((OFFSET Rc95LdrBiosAmd64IslandFaultHandler - OFFSET Rc95LdrBiosAmd64IslandImageStart) - RC95LDR_BIOS_AMD64_FAULT_HANDLER_OFFSET)
.ERRNZ ((OFFSET Rc95LdrBiosAmd64IslandEntry - OFFSET Rc95LdrBiosAmd64IslandImageStart) - RC95LDR_BIOS_AMD64_ISLAND_ENTRY_OFFSET)
.ERRNZ ((OFFSET Rc95LdrBiosAmd64IslandReturn - OFFSET Rc95LdrBiosAmd64IslandImageStart) - RC95LDR_BIOS_AMD64_ISLAND_RETURN_OFFSET)
.ERRNZ ((OFFSET Rc95LdrBiosAmd64IslandImageEnd - OFFSET Rc95LdrBiosAmd64IslandImageStart) GT HEX(01000))

/* Close the use16 code segment opened by the shared .code16 macro. */
.endcode16
END
