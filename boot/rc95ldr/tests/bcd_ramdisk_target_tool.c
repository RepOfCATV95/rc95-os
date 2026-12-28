/*
 * PROJECT:    RC95-OS loader tests
 * LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:    Feeds a BCD loadoptions string to the real ramdisk-target parser
 * COPYRIGHT:  Copyright 1997-2028 Republic of CATV 95 <catv95republic@proton.me>
 */

/* Feeds one BCD loadoptions string to the loader's real ramdisk parser.
 *   bcd_ramdisk_target_tool "ramdisk=[boot]\sources\boot.wim,{guid}"
 * Prints "<path> <guid>" and exits 0, or prints the status and exits 1. */
#include "rc95ldruefiwinloadflow.h"
#include <stdio.h>
#include <string.h>
int main(int argc, char **argv)
{
    static RC95LDR_WINDOWS_INSTALLATION I;
    char Path[512], Guid[39];
    size_t N, K;
    RC95LDR_STATUS S;
    if (argc != 2) return 2;
    N = strlen(argv[1]);
    if (N >= RC95LDR_MAX_BCD_STRING_CHARS) return 2;
    for (K = 0; K < N; ++K) I.BootOptionsUtf16[K] = (uint16_t)(unsigned char)argv[1][K];
    I.BootOptionsCharacters = (uint32_t)N;
    S = Rc95LdrUefiParseBcdRamdiskTarget(&I, Path, sizeof(Path), Guid);
    if (S != Rc95LdrSuccess) { printf("status %d\n", (int)S); return 1; }
    printf("%s %s\n", Path, Guid);
    return 0;
}
