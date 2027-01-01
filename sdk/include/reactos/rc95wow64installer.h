/*
 * PROJECT:    RC95-OS WOW64 runtime
 * LICENSE:    GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:    Conservative 16-bit installer family selection
 * COPYRIGHT:  Copyright 1997-2029 Republic of CATV 95 <catv95republic@proton.me>
 */
#ifndef RC95_WOW64_INSTALLER_H
#define RC95_WOW64_INSTALLER_H
#include <reactos/rc95wow64.h>

enum { Rc95InstallerNone, Rc95InstallerInstallShield, Rc95InstallerAcme };
RC95_WOW64_INLINE unsigned Rc95InstallerFold(unsigned c)
{
    return c >= 'A' && c <= 'Z' ? c + ('a' - 'A') : c;
}
/* Require an explicit family and numeric product version in the first
 * length-prefixed NE name record with ordinal zero. A generic SETUP.EXE
 * name or the NE expected Windows version alone is not sufficient. */
RC95_WOW64_INLINE int Rc95InstallerMatch(const uint8_t *p, size_t n, const char *family, unsigned minimum)
{
    size_t i = 0;
    unsigned version = 0, digits = 0;
    while (family[i])
    {
        if (i >= n || Rc95InstallerFold(p[i]) != Rc95InstallerFold((unsigned char)family[i])) return 0;
        ++i;
    }
    if (i >= n || p[i] != ' ') return 0;
    while (i < n && p[i] == ' ') ++i;
    if (i < n && (p[i] == 'v' || p[i] == 'V')) ++i;
    while (i < n && p[i] >= '0' && p[i] <= '9')
    {
        if (++digits > 3) return 0;
        version = version * 10 + p[i++] - '0';
    }
    return digits && version >= minimum && (i == n || p[i] == '.' || p[i] == ' ');
}
RC95_WOW64_INLINE unsigned Rc95InstallerFamily(const uint8_t *table, size_t size)
{
    size_t n;
    if (!size) return Rc95InstallerNone;
    n = table[0];
    if (!n || size < n + 3 || table[n+1] || table[n+2]) return Rc95InstallerNone;
    if (Rc95InstallerMatch(table+1, n, "InstallShield", 5)) return Rc95InstallerInstallShield;
    if (Rc95InstallerMatch(table+1, n, "ACME Setup", 2) ||
        Rc95InstallerMatch(table+1, n, "Microsoft ACME Setup", 2)) return Rc95InstallerAcme;
    return Rc95InstallerNone;
}
#endif
