/*
 * PROJECT:    RC95-OS RC95LDR BIOS boot sectors
 * LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:    Link only the raw boot-sector text into the PE intermediate
 * COPYRIGHT:  Copyright 1997-2028 RC95-OS contributors
 */

SECTIONS
{
    .text : { *(.text) }
}
