/* GNU as implementation of the AMD64 BIOS-provider entry bridge. */
.intel_syntax noprefix
#include "../../../include/rc95ldrbiosamd64abi.h"
#include "../../../include/rc95ldrbiosamd64stage1.h"

.if RC95LDR_BIOS_AMD64_PACKET_OFF_SIGNATURE != 0
.error "AMD64 BIOS ABI mismatch: RC95LDR_BIOS_AMD64_PACKET_OFF_SIGNATURE"
.endif
.if RC95LDR_BIOS_AMD64_PACKET_OFF_STRUCTURE_SIZE != 4
.error "AMD64 BIOS ABI mismatch: RC95LDR_BIOS_AMD64_PACKET_OFF_STRUCTURE_SIZE"
.endif
.if RC95LDR_BIOS_AMD64_PACKET_OFF_VERSION != 8
.error "AMD64 BIOS ABI mismatch: RC95LDR_BIOS_AMD64_PACKET_OFF_VERSION"
.endif
.if RC95LDR_BIOS_AMD64_PACKET_OFF_FLAGS != 12
.error "AMD64 BIOS ABI mismatch: RC95LDR_BIOS_AMD64_PACKET_OFF_FLAGS"
.endif
.if RC95LDR_BIOS_AMD64_PACKET_OFF_WORKSPACE != 16
.error "AMD64 BIOS ABI mismatch: RC95LDR_BIOS_AMD64_PACKET_OFF_WORKSPACE"
.endif
.if RC95LDR_BIOS_AMD64_PACKET_OFF_ISLAND != 24
.error "AMD64 BIOS ABI mismatch: RC95LDR_BIOS_AMD64_PACKET_OFF_ISLAND"
.endif
.if RC95LDR_BIOS_AMD64_PACKET_OFF_STACK_TOP != 32
.error "AMD64 BIOS ABI mismatch: RC95LDR_BIOS_AMD64_PACKET_OFF_STACK_TOP"
.endif
.if RC95LDR_BIOS_AMD64_PACKET_OFF_DESCRIPTOR != 40
.error "AMD64 BIOS ABI mismatch: RC95LDR_BIOS_AMD64_PACKET_OFF_DESCRIPTOR"
.endif
.if RC95LDR_BIOS_AMD64_PACKET_OFF_CPU_STATE != 48
.error "AMD64 BIOS ABI mismatch: RC95LDR_BIOS_AMD64_PACKET_OFF_CPU_STATE"
.endif
.if RC95LDR_BIOS_AMD64_PACKET_OFF_REGISTERS != 56
.error "AMD64 BIOS ABI mismatch: RC95LDR_BIOS_AMD64_PACKET_OFF_REGISTERS"
.endif
.if RC95LDR_BIOS_AMD64_PACKET_OFF_ENTRY_OFFSET != 64
.error "AMD64 BIOS ABI mismatch: RC95LDR_BIOS_AMD64_PACKET_OFF_ENTRY_OFFSET"
.endif
.if RC95LDR_BIOS_AMD64_PACKET_OFF_RETURN_OFFSET != 68
.error "AMD64 BIOS ABI mismatch: RC95LDR_BIOS_AMD64_PACKET_OFF_RETURN_OFFSET"
.endif
.if RC95LDR_BIOS_AMD64_PACKET_OFF_INTERRUPT != 72
.error "AMD64 BIOS ABI mismatch: RC95LDR_BIOS_AMD64_PACKET_OFF_INTERRUPT"
.endif
.if RC95LDR_BIOS_AMD64_PACKET_OFF_RESERVED != 73
.error "AMD64 BIOS ABI mismatch: RC95LDR_BIOS_AMD64_PACKET_OFF_RESERVED"
.endif
.if RC95LDR_BIOS_AMD64_PACKET_REGISTERS_OFFSET != 80
.error "AMD64 BIOS ABI mismatch: RC95LDR_BIOS_AMD64_PACKET_REGISTERS_OFFSET"
.endif
.if RC95LDR_BIOS_AMD64_PACKET_SIZE != 120
.error "AMD64 BIOS ABI mismatch: RC95LDR_BIOS_AMD64_PACKET_SIZE"
.endif
.if RC95LDR_BIOS_AMD64_REG_OFF_EAX != 0
.error "AMD64 BIOS ABI mismatch: RC95LDR_BIOS_AMD64_REG_OFF_EAX"
.endif
.if RC95LDR_BIOS_AMD64_REG_OFF_EFLAGS != 28
.error "AMD64 BIOS ABI mismatch: RC95LDR_BIOS_AMD64_REG_OFF_EFLAGS"
.endif
.if RC95LDR_BIOS_AMD64_REG_OFF_DS != 32
.error "AMD64 BIOS ABI mismatch: RC95LDR_BIOS_AMD64_REG_OFF_DS"
.endif
.if RC95LDR_BIOS_AMD64_REG_SIZE != 40
.error "AMD64 BIOS ABI mismatch: RC95LDR_BIOS_AMD64_REG_SIZE"
.endif
.if RC95LDR_BIOS_AMD64_STATE_OFF_GPR != 0
.error "AMD64 BIOS ABI mismatch: RC95LDR_BIOS_AMD64_STATE_OFF_GPR"
.endif
.if RC95LDR_BIOS_AMD64_STATE_OFF_RIP != 128
.error "AMD64 BIOS ABI mismatch: RC95LDR_BIOS_AMD64_STATE_OFF_RIP"
.endif
.if RC95LDR_BIOS_AMD64_STATE_OFF_RFLAGS != 136
.error "AMD64 BIOS ABI mismatch: RC95LDR_BIOS_AMD64_STATE_OFF_RFLAGS"
.endif
.if RC95LDR_BIOS_AMD64_STATE_OFF_CR0 != 144
.error "AMD64 BIOS ABI mismatch: RC95LDR_BIOS_AMD64_STATE_OFF_CR0"
.endif
.if RC95LDR_BIOS_AMD64_STATE_OFF_CR3 != 160
.error "AMD64 BIOS ABI mismatch: RC95LDR_BIOS_AMD64_STATE_OFF_CR3"
.endif
.if RC95LDR_BIOS_AMD64_STATE_OFF_EFER != 176
.error "AMD64 BIOS ABI mismatch: RC95LDR_BIOS_AMD64_STATE_OFF_EFER"
.endif
.if RC95LDR_BIOS_AMD64_STATE_OFF_CS != 208
.error "AMD64 BIOS ABI mismatch: RC95LDR_BIOS_AMD64_STATE_OFF_CS"
.endif
.if RC95LDR_BIOS_AMD64_STATE_OFF_GDTR != 224
.error "AMD64 BIOS ABI mismatch: RC95LDR_BIOS_AMD64_STATE_OFF_GDTR"
.endif
.if RC95LDR_BIOS_AMD64_STATE_OFF_IDTR != 234
.error "AMD64 BIOS ABI mismatch: RC95LDR_BIOS_AMD64_STATE_OFF_IDTR"
.endif
.if RC95LDR_BIOS_AMD64_STATE_OFF_CMOS_INDEX != 244
.error "AMD64 BIOS ABI mismatch: RC95LDR_BIOS_AMD64_STATE_OFF_CMOS_INDEX"
.endif
.if RC95LDR_BIOS_AMD64_STATE_OFF_FLAGS != 248
.error "AMD64 BIOS ABI mismatch: RC95LDR_BIOS_AMD64_STATE_OFF_FLAGS"
.endif
.if RC95LDR_BIOS_AMD64_STATE_OFF_RESERVED2 != 252
.error "AMD64 BIOS ABI mismatch: RC95LDR_BIOS_AMD64_STATE_OFF_RESERVED2"
.endif
.if RC95LDR_BIOS_AMD64_STATE_SIZE != 256
.error "AMD64 BIOS ABI mismatch: RC95LDR_BIOS_AMD64_STATE_SIZE"
.endif

.code64
.extern Rc95LdrBiosEntryMain
.global Rc95LdrBiosAmd64Entry

Rc95LdrBiosAmd64Entry:
    /* Preserve the caller's interrupt-enable and direction-flag state.
       C executes with IF=0 and DF=0; restore the exact saved RFLAGS on
       both the accepted and rejected protocol paths. */
    pushfq
    cli
    cld
    cmp edx, 0x52353942
    jne .Lbad_protocol
    push r12
    mov r12, rsp
    /* This second stack must match the native Stage-1 stack budget. */
    lea rsp, [rip + Rc95LdrBiosAmd64EntryStackTop]
    and rsp, -16
    sub rsp, 32
    call Rc95LdrBiosEntryMain
    mov rsp, r12
    pop r12
    popfq                       /* Restore caller RFLAGS before returning. */
    ret
.Lbad_protocol:
    mov eax, 1
    popfq                       /* Invalid entry must not leave IF/DF changed. */
    ret


.global Rc95LdrBiosInvokeNativeEntry

Rc95LdrBiosInvokeNativeEntry:
    mov edx, 0x52353942
    jmp Rc95LdrBiosAmd64Entry


.section .bss
.balign 16
Rc95LdrBiosAmd64EntryStack:
    .skip RC95LDR_BIOS_AMD64_S1_STACK_SIZE
Rc95LdrBiosAmd64EntryStackTop:
