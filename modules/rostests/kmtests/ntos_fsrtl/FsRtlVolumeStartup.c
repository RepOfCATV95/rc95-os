/*
 * PROJECT:    RC95-OS kernel-mode tests
 * LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:    Test the Vista volume startup completion query
 * COPYRIGHT:  Copyright 1997-2028 Republic of CATV 95 <catv95republic@proton.me>
 */

#include <kmt_test.h>

typedef BOOLEAN (NTAPI *PFSRTL_VOLUME_STARTUP_COMPLETE)(VOID);

START_TEST(FsRtlVolumeStartup)
{
    UNICODE_STRING Name = RTL_CONSTANT_STRING(L"FsRtlAreVolumeStartupApplicationsComplete");
    PFSRTL_VOLUME_STARTUP_COMPLETE Query;
    ULONG MajorVersion;
    KIRQL OldIrql;
    BOOLEAN CompleteAtApc;

    PsGetVersion(&MajorVersion, NULL, NULL, NULL);
    Query = (PFSRTL_VOLUME_STARTUP_COMPLETE)MmGetSystemRoutineAddress(&Name);

    if (MajorVersion < 6)
    {
        skip(TRUE, "Volume startup completion query requires Windows Vista or later\n");
        return;
    }

    ok(Query != NULL, "Vista FSRTL volume startup export is missing\n");
    if (!Query)
        return;

    /* This driver is invoked by kmtest after Session Manager startup. */
    ok(Query(), "Volume startup applications have not been marked complete\n");

    /* The published API is callable at APC_LEVEL and the state is monotonic. */
    KeRaiseIrql(APC_LEVEL, &OldIrql);
    CompleteAtApc = Query();
    KeLowerIrql(OldIrql);

    ok(CompleteAtApc, "Startup completion query returned FALSE at APC_LEVEL\n");
    ok(Query(), "Startup completion state changed unexpectedly\n");
}
