/*
 * RC95LDR AMD64 RT64 transition image (GAS).
 *
 * This first image is deliberately fail-closed: it proves the serialized
 * image format and fixed entry/return layout, but does not switch CPU modes.
 * The entry must not be invoked by production code until the real transition
 * body and its round-trip tests replace the fail-stop body below.
 */
#include "../../../include/rc95ldrbiosamd64abi.h"

.section .text
.code64
/* The image is copied to a page-aligned base; do not raise section alignment. */
.balign 1
.global Rc95LdrBiosAmd64TransitionImageStart
.global Rc95LdrBiosAmd64TransitionImageEntry
.global Rc95LdrBiosAmd64TransitionImageReturn
.global Rc95LdrBiosAmd64TransitionImageEnd

Rc95LdrBiosAmd64TransitionImageStart:
    /* Serialized RT64 v1 header; all fields are little-endian. */
    .ascii "RT64"
    .long RC95LDR_BIOS_AMD64_TRANSITION_IMAGE_HEADER_SIZE
    .long RC95LDR_BIOS_AMD64_TRANSITION_IMAGE_VERSION
    .long Rc95LdrBiosAmd64TransitionImageEnd - Rc95LdrBiosAmd64TransitionImageStart
    .long RC95LDR_BIOS_AMD64_TRANSITION_ENTRY_OFFSET
    .long RC95LDR_BIOS_AMD64_TRANSITION_RETURN_OFFSET
    .long Rc95LdrBiosAmd64TransitionRelocations - Rc95LdrBiosAmd64TransitionImageStart
    .long 0                         /* relocation count */

    .org RC95LDR_BIOS_AMD64_TRANSITION_ENTRY_OFFSET
Rc95LdrBiosAmd64TransitionImageEntry:
    /* Temporary implementation: never return in an unknown CPU mode. */
    cli
    cld
.Lrt64_fail_stop:
    hlt
    jmp .Lrt64_fail_stop

    .org RC95LDR_BIOS_AMD64_TRANSITION_RETURN_OFFSET
Rc95LdrBiosAmd64TransitionImageReturn:
    /* Reserved return ABI slot; reached only after a future full restore. */
    ret

    .balign 4
Rc95LdrBiosAmd64TransitionRelocations:
Rc95LdrBiosAmd64TransitionImageEnd:
/* The post-link checker validates symbol-derived offsets and final size. */
