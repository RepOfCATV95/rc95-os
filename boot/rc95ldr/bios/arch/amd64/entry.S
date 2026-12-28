#include <asm.inc>
#include "../../include/rc95ldrbiosamd64abi.h"
#include "../../include/rc95ldrbiosamd64stage1.h"

IF RC95LDR_BIOS_AMD64_PACKET_OFF_SIGNATURE NE 0
    .ERR
ENDIF
IF RC95LDR_BIOS_AMD64_PACKET_OFF_STRUCTURE_SIZE NE 4
    .ERR
ENDIF
IF RC95LDR_BIOS_AMD64_PACKET_OFF_VERSION NE 8
    .ERR
ENDIF
IF RC95LDR_BIOS_AMD64_PACKET_OFF_FLAGS NE 12
    .ERR
ENDIF
IF RC95LDR_BIOS_AMD64_PACKET_OFF_WORKSPACE NE 16
    .ERR
ENDIF
IF RC95LDR_BIOS_AMD64_PACKET_OFF_ISLAND NE 24
    .ERR
ENDIF
IF RC95LDR_BIOS_AMD64_PACKET_OFF_STACK_TOP NE 32
    .ERR
ENDIF
IF RC95LDR_BIOS_AMD64_PACKET_OFF_DESCRIPTOR NE 40
    .ERR
ENDIF
IF RC95LDR_BIOS_AMD64_PACKET_OFF_CPU_STATE NE 48
    .ERR
ENDIF
IF RC95LDR_BIOS_AMD64_PACKET_OFF_REGISTERS NE 56
    .ERR
ENDIF
IF RC95LDR_BIOS_AMD64_PACKET_OFF_ENTRY_OFFSET NE 64
    .ERR
ENDIF
IF RC95LDR_BIOS_AMD64_PACKET_OFF_RETURN_OFFSET NE 68
    .ERR
ENDIF
IF RC95LDR_BIOS_AMD64_PACKET_OFF_INTERRUPT NE 72
    .ERR
ENDIF
IF RC95LDR_BIOS_AMD64_PACKET_OFF_RESERVED NE 73
    .ERR
ENDIF
IF RC95LDR_BIOS_AMD64_PACKET_REGISTERS_OFFSET NE 80
    .ERR
ENDIF
IF RC95LDR_BIOS_AMD64_PACKET_SIZE NE 120
    .ERR
ENDIF
IF RC95LDR_BIOS_AMD64_REG_OFF_EAX NE 0
    .ERR
ENDIF
IF RC95LDR_BIOS_AMD64_REG_OFF_EFLAGS NE 28
    .ERR
ENDIF
IF RC95LDR_BIOS_AMD64_REG_OFF_DS NE 32
    .ERR
ENDIF
IF RC95LDR_BIOS_AMD64_REG_SIZE NE 40
    .ERR
ENDIF
IF RC95LDR_BIOS_AMD64_STATE_OFF_GPR NE 0
    .ERR
ENDIF
IF RC95LDR_BIOS_AMD64_STATE_OFF_RIP NE 128
    .ERR
ENDIF
IF RC95LDR_BIOS_AMD64_STATE_OFF_RFLAGS NE 136
    .ERR
ENDIF
IF RC95LDR_BIOS_AMD64_STATE_OFF_CR0 NE 144
    .ERR
ENDIF
IF RC95LDR_BIOS_AMD64_STATE_OFF_CR3 NE 160
    .ERR
ENDIF
IF RC95LDR_BIOS_AMD64_STATE_OFF_EFER NE 176
    .ERR
ENDIF
IF RC95LDR_BIOS_AMD64_STATE_OFF_CS NE 208
    .ERR
ENDIF
IF RC95LDR_BIOS_AMD64_STATE_OFF_GDTR NE 224
    .ERR
ENDIF
IF RC95LDR_BIOS_AMD64_STATE_OFF_IDTR NE 234
    .ERR
ENDIF
IF RC95LDR_BIOS_AMD64_STATE_OFF_CMOS_INDEX NE 244
    .ERR
ENDIF
IF RC95LDR_BIOS_AMD64_STATE_OFF_FLAGS NE 248
    .ERR
ENDIF
IF RC95LDR_BIOS_AMD64_STATE_OFF_RESERVED2 NE 252
    .ERR
ENDIF
IF RC95LDR_BIOS_AMD64_STATE_SIZE NE 256
    .ERR
ENDIF


/*
 * RC95LDR AMD64 BIOS-provider entry bridge.
 *
 * Windows x64 ABI:
 *   RCX = RC95LDR_BIOS_STARTUP *
 *   EDX = RC95LDR_BIOS_ENTRY_MAGIC
 *
 * Preconditions: IA-32e long mode active, paging enabled, executable image
 * and data reachable, and the caller's stack writable. The provider must
 * supply a BIOS interrupt transition thunk; this routine never executes
 * legacy BIOS interrupts from long mode.
 */

.code64
EXTERN Rc95LdrBiosEntryMain:PROC

PUBLIC Rc95LdrBiosAmd64Entry
Rc95LdrBiosAmd64Entry:
    /* Preserve the caller's interrupt-enable and direction-flag state.
       C executes with IF=0 and DF=0; restore the exact saved RFLAGS on
       both the accepted and rejected protocol paths. */
    pushfq
    cli
    cld
    cmp edx, HEX(52353942)
    jne BiosAmd64BadProtocol

    push r12
    mov r12, rsp

    /* This second stack must match the native Stage-1 stack budget. */
    lea rsp, [Rc95LdrBiosAmd64EntryStackTop]
    and rsp, -16
    sub rsp, 32                 /* Windows x64 shadow space. */
    call Rc95LdrBiosEntryMain

    mov rsp, r12
    pop r12
    popfq                       /* Restore caller RFLAGS before returning. */
    ret

BiosAmd64BadProtocol:
    mov eax, 1                  /* Rc95LdrInvalidParameter */
    popfq                       /* Invalid entry must not leave IF/DF changed. */
    ret

PUBLIC Rc95LdrBiosInvokeNativeEntry
Rc95LdrBiosInvokeNativeEntry:
    mov edx, HEX(52353942)
    jmp Rc95LdrBiosAmd64Entry

#ifdef _USE_ML
; MASM requires an uninitialized-data segment for DUP (?) storage.
.data?
ALIGN 16
Rc95LdrBiosAmd64EntryStack BYTE RC95LDR_BIOS_AMD64_S1_STACK_SIZE DUP (?)
Rc95LdrBiosAmd64EntryStackTop LABEL BYTE
#else
/* GAS keeps the stack in the uninitialized .bss section. */
.section .bss
.balign 16
Rc95LdrBiosAmd64EntryStack:
    .space RC95LDR_BIOS_AMD64_S1_STACK_SIZE
Rc95LdrBiosAmd64EntryStackTop:
#endif
END
