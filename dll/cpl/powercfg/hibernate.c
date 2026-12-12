/*
 * PROJECT:     ReactOS Power Configuration Applet
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Hibernate tab
 * COPYRIGHT:   Copyright 2006 Alexander Wurzinger <lohnegrim@gmx.net>
 *              Copyright 2006 Johannes Anderwald <johannes.anderwald@reactos.org>
 *              Copyright 2006 Martin Rottensteiner <2005only@pianonote.at>
 */

#include "powercfg.h"

static VOID
Hib_InitDialog(HWND hwndDlg)
{
    SYSTEM_POWER_CAPABILITIES PowerCaps;
    MEMORYSTATUSEX MemoryStatus;
    TCHAR szTemp[MAX_PATH];
    ULARGE_INTEGER FreeBytesAvailable, TotalNumberOfBytes, TotalNumberOfFreeBytes;
    BOOL bDiskSpaceKnown = FALSE;

    if (!GetPwrCapabilities(&PowerCaps))
    {
        EnableWindow(GetDlgItem(hwndDlg, IDC_HIBERNATEFILE), FALSE);
        return;
    }

    CheckDlgButton(hwndDlg,
                   IDC_HIBERNATEFILE,
                   PowerCaps.HiberFilePresent ? BST_CHECKED : BST_UNCHECKED);

    /* The hibernation file is only configurable when the system supports S4. */
    if (!PowerCaps.SystemS4)
    {
        EnableWindow(GetDlgItem(hwndDlg, IDC_HIBERNATEFILE), FALSE);
        ShowWindow(GetDlgItem(hwndDlg, IDC_TOLESSFREESPACE), SW_HIDE);
        return;
    }

    MemoryStatus.dwLength = sizeof(MemoryStatus);
    if (!GlobalMemoryStatusEx(&MemoryStatus))
    {
        EnableWindow(GetDlgItem(hwndDlg, IDC_HIBERNATEFILE), FALSE);
        return;
    }

    /* Query free space on the volume that contains the Windows directory. */
    if (GetWindowsDirectory(szTemp, _countof(szTemp)) &&
        GetDiskFreeSpaceEx(szTemp,
                           &FreeBytesAvailable,
                           &TotalNumberOfBytes,
                           &TotalNumberOfFreeBytes))
    {
        bDiskSpaceKnown = TRUE;
        StrFormatByteSize(FreeBytesAvailable.QuadPart, szTemp, _countof(szTemp));
        SetDlgItemText(hwndDlg, IDC_FREESPACE, szTemp);
    }
    else
    {
        SetDlgItemText(hwndDlg, IDC_FREESPACE, TEXT(""));
    }

    StrFormatByteSize(MemoryStatus.ullTotalPhys, szTemp, _countof(szTemp));
    SetDlgItemText(hwndDlg, IDC_SPACEFORHIBERNATEFILE, szTemp);

    /*
     * Do not block disabling an existing hibernation file. Only prevent
     * enabling one when the available disk space is known to be insufficient.
     */
    if (!PowerCaps.HiberFilePresent &&
        bDiskSpaceKnown &&
        FreeBytesAvailable.QuadPart < MemoryStatus.ullTotalPhys)
    {
        EnableWindow(GetDlgItem(hwndDlg, IDC_HIBERNATEFILE), FALSE);
        ShowWindow(GetDlgItem(hwndDlg, IDC_TOLESSFREESPACE), SW_SHOW);
    }
    else
    {
        EnableWindow(GetDlgItem(hwndDlg, IDC_HIBERNATEFILE), TRUE);
        ShowWindow(GetDlgItem(hwndDlg, IDC_TOLESSFREESPACE), SW_HIDE);
    }

    /*
     * SystemReserveHiberFile changes system state; it must only be called
     * when the user applies a changed setting, never while displaying the page.
     */
}

static INT_PTR
Hib_SaveData(HWND hwndDlg)
{
    SYSTEM_POWER_CAPABILITIES PowerCaps;
    BOOLEAN bHibernate;

    if (!GetPwrCapabilities(&PowerCaps))
        return FALSE;

    bHibernate = (IsDlgButtonChecked(hwndDlg, IDC_HIBERNATEFILE) == BST_CHECKED);

    /* Avoid an unnecessary Power Manager operation when nothing changed. */
    if (!!bHibernate == !!PowerCaps.HiberFilePresent)
        return TRUE;

    if (CallNtPowerInformation(SystemReserveHiberFile,
                               &bHibernate,
                               sizeof(bHibernate),
                               NULL,
                               0) != STATUS_SUCCESS)
    {
        /* Keep the page open so the user can correct the setting. */
        Hib_InitDialog(hwndDlg);
        return FALSE;
    }

    /* Re-query capabilities after the Power Manager has handled the request. */
    Hib_InitDialog(hwndDlg);
    return TRUE;
}

/* Property page dialog callback */
INT_PTR CALLBACK
HibernateDlgProc(HWND hwndDlg,
                 UINT uMsg,
                 WPARAM wParam,
                 LPARAM lParam)
{
    switch (uMsg)
    {
        case WM_INITDIALOG:
            Hib_InitDialog(hwndDlg);
            return TRUE;

        case WM_COMMAND:
            switch (LOWORD(wParam))
            {
                case IDC_HIBERNATEFILE:
                    if (HIWORD(wParam) == BN_CLICKED)
                        PropSheet_Changed(GetParent(hwndDlg), hwndDlg);
                    break;
            }
            break;

        case WM_NOTIFY:
            if (((LPNMHDR)lParam)->code == (UINT)PSN_APPLY)
                return Hib_SaveData(hwndDlg);
            break;
    }

    return FALSE;
}
