; RC95LDR AMD64 RT64 transition image (MASM/ML64).
; Fail-closed format/bootstrap artifact only; no CPU mode switch is present.
; asm.inc must come first: it defines HEX() for the MASM dialect, which the
; shared ABI header relies on for hexadecimal constants.
#include <asm.inc>
#include "../../include/rc95ldrbiosamd64abi.h"

IMAGE SEGMENT ALIGN(16) 'CODE'
PUBLIC Rc95LdrBiosAmd64TransitionImageStart
PUBLIC Rc95LdrBiosAmd64TransitionImageEntry
PUBLIC Rc95LdrBiosAmd64TransitionImageReturn
PUBLIC Rc95LdrBiosAmd64TransitionImageEnd

Rc95LdrBiosAmd64TransitionImageStart LABEL BYTE
    DB 'R','T','6','4'
    DD RC95LDR_BIOS_AMD64_TRANSITION_IMAGE_HEADER_SIZE
    DD RC95LDR_BIOS_AMD64_TRANSITION_IMAGE_VERSION
    DD Rc95LdrBiosAmd64TransitionImageEnd - Rc95LdrBiosAmd64TransitionImageStart
    DD RC95LDR_BIOS_AMD64_TRANSITION_ENTRY_OFFSET
    DD RC95LDR_BIOS_AMD64_TRANSITION_RETURN_OFFSET
    DD Rc95LdrBiosAmd64TransitionRelocations - Rc95LdrBiosAmd64TransitionImageStart
    DD 0

    ORG RC95LDR_BIOS_AMD64_TRANSITION_ENTRY_OFFSET
Rc95LdrBiosAmd64TransitionImageEntry LABEL BYTE
    cli
    cld
Rt64FailStop:
    hlt
    jmp SHORT Rt64FailStop

    ORG RC95LDR_BIOS_AMD64_TRANSITION_RETURN_OFFSET
Rc95LdrBiosAmd64TransitionImageReturn LABEL BYTE
    ret

    ALIGN 4
Rc95LdrBiosAmd64TransitionRelocations LABEL BYTE
Rc95LdrBiosAmd64TransitionImageEnd LABEL BYTE
IMAGE ENDS
END
