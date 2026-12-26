/*
 * PROJECT:    RC95-OS BCDEDIT tests
 * LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:    Validate the selected BCD object handoff independently of NT
 * COPYRIGHT:  Copyright 1997-2028 Republic of CATV 95 <catv95republic@proton.me>
 */

#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <reactos/rc95bcdcurrent.h>

#define SELECTED "{7619dcc9-fafe-11d9-b411-000476eba25f}"
#define DEFAULT_ENTRY "{12345678-1234-1234-1234-123456789abc}"
#define TOKEN "RC95BCDENTRY=" SELECTED

int main(void)
{
    static const uint8_t Tail[8] = {0xb4,0x11,0x00,0x04,0x76,0xeb,0xa2,0x5f};
    static const uint8_t Zero[8] = {0};
    char Guid[39], Current[39], Options[128], Short[10] = "unchanged";

    assert(Rc95BcdCurrentFormat(0x7619dcc9, 0xfafe, 0x11d9, Tail, Guid));
    assert(!strcmp(Guid, SELECTED));
    assert(strcmp(Guid, DEFAULT_ENTRY));
    assert(!Rc95BcdCurrentFormat(0, 0, 0, Zero, Current));
    assert(!Rc95BcdCurrentGuid("{00000000-0000-0000-0000-000000000000}", 38, Current));
    assert(!Rc95BcdCurrentGuid("{7619dcc9-fafe-11d9-b411-000476eba25z}", 38, Current));
    assert(Rc95BcdCurrentScan("/FASTDETECT", 11, Current) == 0);
    assert(Rc95BcdCurrentAppend("/FASTDETECT /SOS", Options, sizeof(Options), Guid));
    assert(!strcmp(Options, "/FASTDETECT /SOS " TOKEN));
    assert(Rc95BcdCurrentScan(Options, strlen(Options), Current) == 1);
    assert(!strcmp(Current, SELECTED));
    assert(!Rc95BcdCurrentAppend(Options, Options, sizeof(Options), Guid));
    strcpy(Options, "/FASTDETECT");
    assert(Rc95BcdCurrentAppend(Options, Options, sizeof(Options), Guid));
    assert(!strcmp(Options, "/FASTDETECT " TOKEN));
    assert(!Rc95BcdCurrentAppend("", Short, sizeof(Short), Guid));
    assert(!strcmp(Short, "unchanged"));
    assert(Rc95BcdCurrentScan("/rc95bcdentry={7619DCC9-FAFE-11D9-B411-000476EBA25F}",
        strlen("/rc95bcdentry={7619DCC9-FAFE-11D9-B411-000476EBA25F}"), Current) == 1);
    assert(!strcmp(Current, SELECTED));
    assert(Rc95BcdCurrentScan(TOKEN " " TOKEN, strlen(TOKEN " " TOKEN), Current) == -1);
    assert(Rc95BcdCurrentScan(TOKEN " RC95BCDENTRY=" DEFAULT_ENTRY,
        strlen(TOKEN " RC95BCDENTRY=" DEFAULT_ENTRY), Current) == -1);
    assert(Rc95BcdCurrentScan("RC95BCDENTRY=bad", strlen("RC95BCDENTRY=bad"), Current) == -1);
    assert(Rc95BcdCurrentScan("RC95BCDENTRY", strlen("RC95BCDENTRY"), Current) == -1);
    assert(Rc95BcdCurrentScan("RC95BCDENTRY:bad", strlen("RC95BCDENTRY:bad"), Current) == -1);
    assert(Rc95BcdCurrentScan("OTHER" TOKEN, strlen("OTHER" TOKEN), Current) == 0);
    assert(Rc95BcdCurrentScan(TOKEN "x", strlen(TOKEN "x"), Current) == -1);
    puts("bcdcurrent: selected-entry handoff regression tests passed");
    return 0;
}
