/*
 * PROJECT:    Republic of CATV 95 Boot Configuration Data Editor tests
 * LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:    Validate the mounted-hive identity policy without Windows
 * COPYRIGHT:  Copyright 1997-2028 Republic of CATV 95 <catv95republic@proton.me>
 */

#include <assert.h>
#include <stdio.h>
#include "../bcdlive_policy.h"

int main(void)
{
    const wchar_t *Volume = L"\\Device\\HarddiskVolume1";
    assert(BcdIsCanonicalLivePath(Volume, L"\\Device\\HarddiskVolume1\\Boot\\BCD"));
    assert(BcdIsCanonicalLivePath(Volume, L"\\device\\harddiskvolume1\\efi\\CATV95\\boot\\bcd"));
    assert(BcdIsCanonicalLivePath(L"\\Device\\Harddisk0\\Partition2",
                                  L"\\Device\\Harddisk0\\Partition2\\EFI\\catv95\\Boot\\BCD"));
    assert(!BcdIsCanonicalLivePath(Volume, L"\\Device\\HarddiskVolume10\\Boot\\BCD"));
    assert(!BcdIsCanonicalLivePath(Volume, L"\\Device\\HarddiskVolume2\\Boot\\BCD"));
    assert(!BcdIsCanonicalLivePath(Volume, L"\\Device\\HarddiskVolume1\\EFI\\Microsoft\\Boot\\BCD"));
    assert(!BcdIsCanonicalLivePath(Volume, L"\\Device\\HarddiskVolume1\\Boot\\BCD-Template"));
    assert(!BcdIsCanonicalLivePath(Volume, L"\\Device\\HarddiskVolume1\\WINNT\\Boot\\PCAT\\BCD-Template"));
    assert(!BcdIsCanonicalLivePath(Volume, L"\\Device\\HarddiskVolume1\\Boot\\BCD\\extra"));
    assert(!BcdIsCanonicalLivePath(L"\\Device\\HarddiskVolume1\\Other", L"\\Device\\HarddiskVolume1\\Other\\Boot\\BCD"));
    assert(!BcdIsCanonicalLivePath(L"\\Device\\CdRom0", L"\\Device\\CdRom0\\Boot\\BCD"));
    assert(!BcdIsCanonicalLivePath(NULL, L"\\Device\\HarddiskVolume1\\Boot\\BCD"));
    assert(!BcdIsCanonicalLivePath(Volume, NULL));
    puts("bcdlive: mounted-store identity tests passed");
    return 0;
}
