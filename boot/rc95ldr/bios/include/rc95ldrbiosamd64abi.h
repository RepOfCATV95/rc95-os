/*
 * RC95LDR AMD64 BIOS transition ABI offsets.
 *
 * Intentionally contains only preprocessor definitions: it is included by
 * C, GNU as (.S), and the MASM-preprocessed assembly sources. Hexadecimal
 * values use HEX() so each dialect receives a token it accepts: asm.inc
 * defines HEX() as 0##x##h for MASM and 0x##x for GNU as, while C falls back
 * to the standard 0x##x form below.
 */
#ifndef _RC95LDR_BIOS_AMD64_ABI_H_
#define _RC95LDR_BIOS_AMD64_ABI_H_

#ifndef HEX
#define HEX(x) 0x##x
#endif

#define RC95LDR_BIOS_AMD64_PACKET_OFF_SIGNATURE       0
#define RC95LDR_BIOS_AMD64_PACKET_OFF_STRUCTURE_SIZE  4
#define RC95LDR_BIOS_AMD64_PACKET_OFF_VERSION         8
#define RC95LDR_BIOS_AMD64_PACKET_OFF_FLAGS           12
#define RC95LDR_BIOS_AMD64_PACKET_OFF_WORKSPACE       16
#define RC95LDR_BIOS_AMD64_PACKET_OFF_ISLAND           24
#define RC95LDR_BIOS_AMD64_PACKET_OFF_STACK_TOP        32
#define RC95LDR_BIOS_AMD64_PACKET_OFF_DESCRIPTOR       40
#define RC95LDR_BIOS_AMD64_PACKET_OFF_CPU_STATE        48
#define RC95LDR_BIOS_AMD64_PACKET_OFF_REGISTERS        56
#define RC95LDR_BIOS_AMD64_PACKET_OFF_ENTRY_OFFSET     64
#define RC95LDR_BIOS_AMD64_PACKET_OFF_RETURN_OFFSET    68
#define RC95LDR_BIOS_AMD64_PACKET_OFF_INTERRUPT        72
#define RC95LDR_BIOS_AMD64_PACKET_OFF_RESERVED         73
#define RC95LDR_BIOS_AMD64_PACKET_REGISTERS_OFFSET     80
#define RC95LDR_BIOS_AMD64_PACKET_SIZE                 120
#define RC95LDR_BIOS_AMD64_PACKET_FLAG_BUSY            HEX(00000001)
#define RC95LDR_BIOS_AMD64_PACKET_FLAG_NMI_MASKED      HEX(00000002)

#define RC95LDR_BIOS_AMD64_TRANSITION_IMAGE_OFFSET HEX(0000)
#define RC95LDR_BIOS_AMD64_TRANSITION_IMAGE_LENGTH HEX(1000)
#define RC95LDR_BIOS_AMD64_ISLAND_OFFSET           HEX(1000)
#define RC95LDR_BIOS_AMD64_ISLAND_LENGTH           HEX(1000)
#define RC95LDR_BIOS_AMD64_STACK_OFFSET            HEX(2000)
#define RC95LDR_BIOS_AMD64_STACK_LENGTH            HEX(1000)
#define RC95LDR_BIOS_AMD64_DESCRIPTOR_OFFSET       HEX(3000)
#define RC95LDR_BIOS_AMD64_DESCRIPTOR_LENGTH       HEX(1000)
#define RC95LDR_BIOS_AMD64_PACKET_OFFSET           HEX(4000)
#define RC95LDR_BIOS_AMD64_PACKET_LENGTH           HEX(1000)
#define RC95LDR_BIOS_AMD64_STATE_OFFSET            HEX(5000)
#define RC95LDR_BIOS_AMD64_STATE_LENGTH            HEX(1000)
#define RC95LDR_BIOS_AMD64_WORKSPACE_LENGTH        HEX(8000)


/* Flat real-mode island image layout, relative to the workspace base. */

/* Relocatable long-mode transition image header and relocation records. */
#define RC95LDR_BIOS_AMD64_TRANSITION_IMAGE_SIGNATURE       HEX(34365452)
#define RC95LDR_BIOS_AMD64_TRANSITION_IMAGE_VERSION         1
#define RC95LDR_BIOS_AMD64_TRANSITION_IMAGE_HEADER_SIZE     32
#define RC95LDR_BIOS_AMD64_TRANSITION_IMAGE_OFF_SIGNATURE   0
#define RC95LDR_BIOS_AMD64_TRANSITION_IMAGE_OFF_HEADER_SIZE 4
#define RC95LDR_BIOS_AMD64_TRANSITION_IMAGE_OFF_VERSION     8
#define RC95LDR_BIOS_AMD64_TRANSITION_IMAGE_OFF_IMAGE_SIZE  12
#define RC95LDR_BIOS_AMD64_TRANSITION_IMAGE_OFF_ENTRY       16
#define RC95LDR_BIOS_AMD64_TRANSITION_IMAGE_OFF_RETURN      20
#define RC95LDR_BIOS_AMD64_TRANSITION_IMAGE_OFF_RELOC_OFF   24
#define RC95LDR_BIOS_AMD64_TRANSITION_IMAGE_OFF_RELOC_COUNT 28
#define RC95LDR_BIOS_AMD64_TRANSITION_RELOC_SIZE            8
#define RC95LDR_BIOS_AMD64_TRANSITION_RELOC_OFF_OFFSET      0
#define RC95LDR_BIOS_AMD64_TRANSITION_RELOC_OFF_TYPE        4
#define RC95LDR_BIOS_AMD64_TRANSITION_RELOC_ABS64_BASE      1
#define RC95LDR_BIOS_AMD64_TRANSITION_ENTRY_OFFSET          32
#define RC95LDR_BIOS_AMD64_TRANSITION_RETURN_OFFSET         256

/* Adapter save-frame layout. The low 176 bytes preserve Windows x64
 * nonvolatile XMM6-XMM15 plus MXCSR and the x87 control word. Above that are
 * PUSHFQ and fifteen GPR pushes. Entry RSP is frame_base + 304.
 */
#define RC95LDR_BIOS_AMD64_ADAPTER_XMM_SAVE_SIZE       176
#define RC95LDR_BIOS_AMD64_ADAPTER_XMM_OFF_XMM6        0
#define RC95LDR_BIOS_AMD64_ADAPTER_XMM_OFF_XMM7        16
#define RC95LDR_BIOS_AMD64_ADAPTER_XMM_OFF_XMM8        32
#define RC95LDR_BIOS_AMD64_ADAPTER_XMM_OFF_XMM9        48
#define RC95LDR_BIOS_AMD64_ADAPTER_XMM_OFF_XMM10       64
#define RC95LDR_BIOS_AMD64_ADAPTER_XMM_OFF_XMM11       80
#define RC95LDR_BIOS_AMD64_ADAPTER_XMM_OFF_XMM12       96
#define RC95LDR_BIOS_AMD64_ADAPTER_XMM_OFF_XMM13       112
#define RC95LDR_BIOS_AMD64_ADAPTER_XMM_OFF_XMM14       128
#define RC95LDR_BIOS_AMD64_ADAPTER_XMM_OFF_XMM15       144
#define RC95LDR_BIOS_AMD64_ADAPTER_XMM_OFF_MXCSR       160
#define RC95LDR_BIOS_AMD64_ADAPTER_XMM_OFF_X87CW       164
#define RC95LDR_BIOS_AMD64_ADAPTER_FRAME_OFF_R15       176
#define RC95LDR_BIOS_AMD64_ADAPTER_FRAME_OFF_R14       184
#define RC95LDR_BIOS_AMD64_ADAPTER_FRAME_OFF_R13       192
#define RC95LDR_BIOS_AMD64_ADAPTER_FRAME_OFF_R12       200
#define RC95LDR_BIOS_AMD64_ADAPTER_FRAME_OFF_R11       208
#define RC95LDR_BIOS_AMD64_ADAPTER_FRAME_OFF_R10       216
#define RC95LDR_BIOS_AMD64_ADAPTER_FRAME_OFF_R9        224
#define RC95LDR_BIOS_AMD64_ADAPTER_FRAME_OFF_R8        232
#define RC95LDR_BIOS_AMD64_ADAPTER_FRAME_OFF_RDI       240
#define RC95LDR_BIOS_AMD64_ADAPTER_FRAME_OFF_RSI       248
#define RC95LDR_BIOS_AMD64_ADAPTER_FRAME_OFF_RBP       256
#define RC95LDR_BIOS_AMD64_ADAPTER_FRAME_OFF_RBX       264
#define RC95LDR_BIOS_AMD64_ADAPTER_FRAME_OFF_RDX       272
#define RC95LDR_BIOS_AMD64_ADAPTER_FRAME_OFF_RCX       280
#define RC95LDR_BIOS_AMD64_ADAPTER_FRAME_OFF_RAX       288
#define RC95LDR_BIOS_AMD64_ADAPTER_FRAME_OFF_RFLAGS    296
#define RC95LDR_BIOS_AMD64_ADAPTER_FRAME_SIZE          304
#define RC95LDR_BIOS_AMD64_ADAPTER_BASIC_FRAME_SIZE    128
#define RC95LDR_BIOS_AMD64_ADAPTER_BASIC_OFF_RDI        64
#define RC95LDR_BIOS_AMD64_ADAPTER_BASIC_OFF_RSI        72
#define RC95LDR_BIOS_AMD64_ADAPTER_BASIC_OFF_RDX        96
#define RC95LDR_BIOS_AMD64_ADAPTER_BASIC_OFF_RCX        104
#define RC95LDR_BIOS_AMD64_ADAPTER_BASIC_RAX_OFFSET    112
#define RC95LDR_BIOS_AMD64_ADAPTER_SYSV_CALL_RESERVE   8
#define RC95LDR_BIOS_AMD64_ADAPTER_WIN64_CALL_RESERVE  40

/* Long-mode entry registers after the ABI-specific C-call adapter. */
#define RC95LDR_BIOS_AMD64_TRANSITION_ENTRY_IMAGE_GPR        2 /* RCX */
#define RC95LDR_BIOS_AMD64_TRANSITION_ENTRY_PACKET_GPR       3 /* RDX */
#define RC95LDR_BIOS_AMD64_TRANSITION_CALLSITE_STACK_ALIGNMENT 16

#define RC95LDR_BIOS_AMD64_ISLAND_ENTRY_OFFSET          0
#define RC95LDR_BIOS_AMD64_ISLAND_RETURN_OFFSET          1024
#define RC95LDR_BIOS_AMD64_FAULT_HANDLER_OFFSET           1792

/* Existing BIOS register image, embedded at packet offset 80. */
#define RC95LDR_BIOS_AMD64_REG_OFF_EAX                  0
#define RC95LDR_BIOS_AMD64_REG_OFF_EBX                  4
#define RC95LDR_BIOS_AMD64_REG_OFF_ECX                  8
#define RC95LDR_BIOS_AMD64_REG_OFF_EDX                  12
#define RC95LDR_BIOS_AMD64_REG_OFF_ESI                  16
#define RC95LDR_BIOS_AMD64_REG_OFF_EDI                  20
#define RC95LDR_BIOS_AMD64_REG_OFF_EBP                  24
#define RC95LDR_BIOS_AMD64_REG_OFF_EFLAGS               28
#define RC95LDR_BIOS_AMD64_REG_OFF_DS                   32
#define RC95LDR_BIOS_AMD64_REG_OFF_ES                   34
#define RC95LDR_BIOS_AMD64_REG_OFF_FS                   36
#define RC95LDR_BIOS_AMD64_REG_OFF_GS                   38
#define RC95LDR_BIOS_AMD64_REG_SIZE                     40

/* Gpr[] uses architectural encoding order, not push/pop order. */
#define RC95LDR_BIOS_AMD64_GPR_RAX                         0
#define RC95LDR_BIOS_AMD64_GPR_RCX                         1
#define RC95LDR_BIOS_AMD64_GPR_RDX                         2
#define RC95LDR_BIOS_AMD64_GPR_RBX                         3
#define RC95LDR_BIOS_AMD64_GPR_RSP                         4
#define RC95LDR_BIOS_AMD64_GPR_RBP                         5
#define RC95LDR_BIOS_AMD64_GPR_RSI                         6
#define RC95LDR_BIOS_AMD64_GPR_RDI                         7
#define RC95LDR_BIOS_AMD64_GPR_R8                          8
#define RC95LDR_BIOS_AMD64_GPR_R9                          9
#define RC95LDR_BIOS_AMD64_GPR_R10                         10
#define RC95LDR_BIOS_AMD64_GPR_R11                         11
#define RC95LDR_BIOS_AMD64_GPR_R12                         12
#define RC95LDR_BIOS_AMD64_GPR_R13                         13
#define RC95LDR_BIOS_AMD64_GPR_R14                         14
#define RC95LDR_BIOS_AMD64_GPR_R15                         15

/* CPU_STATE.Flags capture-completion bitmap; zeroed state is never restorable. */
#define RC95LDR_BIOS_AMD64_STATE_CAPTURE_GPRS              HEX(00000001)
#define RC95LDR_BIOS_AMD64_STATE_CAPTURE_CONTROL           HEX(00000002)
#define RC95LDR_BIOS_AMD64_STATE_CAPTURE_MSR               HEX(00000004)
#define RC95LDR_BIOS_AMD64_STATE_CAPTURE_SEGMENTS          HEX(00000008)
#define RC95LDR_BIOS_AMD64_STATE_CAPTURE_TABLES            HEX(00000010)
#define RC95LDR_BIOS_AMD64_STATE_CAPTURE_PLATFORM          HEX(00000020)
#define RC95LDR_BIOS_AMD64_STATE_CAPTURE_REQUIRED          HEX(0000003F)

/* Monotonic transition milestones; FAILED is terminal and non-returning. */
#define RC95LDR_BIOS_AMD64_PHASE_PREPARED                   0
#define RC95LDR_BIOS_AMD64_PHASE_STATE_SAVED                1
#define RC95LDR_BIOS_AMD64_PHASE_COMPATIBILITY              2
#define RC95LDR_BIOS_AMD64_PHASE_REAL_MODE                  3
#define RC95LDR_BIOS_AMD64_PHASE_RETURN_PROTECTED           4
#define RC95LDR_BIOS_AMD64_PHASE_RETURN_LONG_MODE           5
#define RC95LDR_BIOS_AMD64_PHASE_RESTORED                   6
#define RC95LDR_BIOS_AMD64_PHASE_FAILED                     HEX(FFFFFFFF)

#define RC95LDR_BIOS_AMD64_STATE_OFF_GPR               0
#define RC95LDR_BIOS_AMD64_STATE_OFF_RIP               128
#define RC95LDR_BIOS_AMD64_STATE_OFF_RFLAGS            136
#define RC95LDR_BIOS_AMD64_STATE_OFF_CR0               144
#define RC95LDR_BIOS_AMD64_STATE_OFF_CR2               152
#define RC95LDR_BIOS_AMD64_STATE_OFF_CR3               160
#define RC95LDR_BIOS_AMD64_STATE_OFF_CR4               168
#define RC95LDR_BIOS_AMD64_STATE_OFF_EFER              176
#define RC95LDR_BIOS_AMD64_STATE_OFF_FS_BASE           184
#define RC95LDR_BIOS_AMD64_STATE_OFF_GS_BASE           192
#define RC95LDR_BIOS_AMD64_STATE_OFF_KERNEL_GS_BASE    200
#define RC95LDR_BIOS_AMD64_STATE_OFF_CS                208
#define RC95LDR_BIOS_AMD64_STATE_OFF_SS                210
#define RC95LDR_BIOS_AMD64_STATE_OFF_DS                212
#define RC95LDR_BIOS_AMD64_STATE_OFF_ES                214
#define RC95LDR_BIOS_AMD64_STATE_OFF_FS                216
#define RC95LDR_BIOS_AMD64_STATE_OFF_GS                218
#define RC95LDR_BIOS_AMD64_STATE_OFF_TR                220
#define RC95LDR_BIOS_AMD64_STATE_OFF_LDTR              222
#define RC95LDR_BIOS_AMD64_STATE_OFF_GDTR              224
#define RC95LDR_BIOS_AMD64_STATE_OFF_IDTR              234
#define RC95LDR_BIOS_AMD64_STATE_OFF_CMOS_INDEX        244
#define RC95LDR_BIOS_AMD64_STATE_OFF_RESERVED0         245
#define RC95LDR_BIOS_AMD64_STATE_OFF_RESERVED1         246
#define RC95LDR_BIOS_AMD64_STATE_OFF_FLAGS             248
#define RC95LDR_BIOS_AMD64_STATE_OFF_RESERVED2         252
#define RC95LDR_BIOS_AMD64_STATE_SIZE                  256

/* Temporary protected-mode descriptor image in the low workspace page. */
#define RC95LDR_BIOS_AMD64_DESC_GDT_OFFSET                0
#define RC95LDR_BIOS_AMD64_DESC_GDT_ENTRIES               16
#define RC95LDR_BIOS_AMD64_DESC_GDT_SIZE                  128
#define RC95LDR_BIOS_AMD64_DESC_IDT_OFFSET                256
#define RC95LDR_BIOS_AMD64_DESC_IDT_ENTRIES               256
#define RC95LDR_BIOS_AMD64_DESC_IDT_ENTRY_SIZE            8
#define RC95LDR_BIOS_AMD64_DESC_IDT_SIZE                  2048
#define RC95LDR_BIOS_AMD64_DESC_GDTR_OFFSET               2304
#define RC95LDR_BIOS_AMD64_DESC_IDTR_OFFSET               2314
#define RC95LDR_BIOS_AMD64_DESC_IMAGE_SIZE                4096

#define RC95LDR_BIOS_AMD64_SEL_CODE32                     8
#define RC95LDR_BIOS_AMD64_SEL_DATA32                     16
#define RC95LDR_BIOS_AMD64_SEL_CODE64                     24
#define RC95LDR_BIOS_AMD64_SEL_DATA64                     32
#define RC95LDR_BIOS_AMD64_SEL_CODE16                     40
#define RC95LDR_BIOS_AMD64_SEL_DATA16                     48
#define RC95LDR_BIOS_AMD64_IDT_GATE_INTERRUPT32           142

/*
 * Transition metadata page (workspace offset 0x6000, two pages, writable and
 * NX through both aliases). The C wrapper clears it before every call. The
 * RT64 image publishes the diagnostic phase and, only after the caller's
 * long-mode context has been completely restored, the completion token.
 *
 * A successful round trip returns the caller's ORIGINAL RAX (the adapter
 * restores every GPR), so RAX can never carry status. The sole success
 * criterion is PHASE == PHASE_RESTORED and COMPLETION == COMPLETION_TOKEN.
 * Any normal return without both means the image rejected the call before
 * the first mode-changing write and CPU mode was never altered.
 */
#define RC95LDR_BIOS_AMD64_META_OFFSET                 HEX(6000)
#define RC95LDR_BIOS_AMD64_META_LENGTH                 HEX(2000)
#define RC95LDR_BIOS_AMD64_META_OFF_PHASE              0
#define RC95LDR_BIOS_AMD64_META_OFF_COMPLETION         4
#define RC95LDR_BIOS_AMD64_META_OFF_ERROR              8
#define RC95LDR_BIOS_AMD64_META_COMPLETION_TOKEN       HEX(454E4F44) /* "DONE" */

/* RT64 pre-transition rejection codes (returned in RAX and META_OFF_ERROR). */
#define RC95LDR_BIOS_AMD64_RT64_ERR_NONE               0
#define RC95LDR_BIOS_AMD64_RT64_ERR_BASE               1 /* image not at packet workspace */
#define RC95LDR_BIOS_AMD64_RT64_ERR_PACKET             2 /* packet identity/flags */
#define RC95LDR_BIOS_AMD64_RT64_ERR_STATE              3 /* CPU save image incomplete */
#define RC95LDR_BIOS_AMD64_RT64_ERR_MODE               4 /* unsupported CR0/CR3/CR4/EFER */

/* Architectural control bits the transition policy depends on. */
#define RC95LDR_BIOS_AMD64_CR0_PE                      HEX(00000001)
#define RC95LDR_BIOS_AMD64_CR0_PG                      HEX(80000000)
#define RC95LDR_BIOS_AMD64_CR4_PAE                     HEX(00000020)
#define RC95LDR_BIOS_AMD64_CR4_VMXE                    HEX(00002000)
#define RC95LDR_BIOS_AMD64_CR4_PCIDE                   HEX(00020000)
#define RC95LDR_BIOS_AMD64_CR4_CET                     HEX(00800000)
#define RC95LDR_BIOS_AMD64_EFER_LME                    HEX(00000100)
#define RC95LDR_BIOS_AMD64_EFER_LMA                    HEX(00000400)
#define RC95LDR_BIOS_AMD64_CMOS_NMI_MASK               HEX(80)
#define RC95LDR_BIOS_AMD64_CMOS_INDEX_PORT             HEX(70)

#endif /* _RC95LDR_BIOS_AMD64_ABI_H_ */
