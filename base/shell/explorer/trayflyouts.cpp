/*
 * PROJECT:    RC95-OS Explorer
 * LICENSE:    LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:    Win32 tray clock flyout
 * COPYRIGHT:  Copyright 1997-2028 ReactOS Team
 */

#include "precomp.h"

#include <clock_core.h>
#include <wchar.h>

#define TCFM_SHOW (WM_USER + 0x200)
#define TCFM_HIDE (WM_USER + 0x201)
#define TCFM_TIMER 1

#define TRAY_CLOCK_FLYOUT_DISMISS_DELAY 300

static const WCHAR szTrayClockFlyoutClass[] = L"TrayClockFlyout";
static const INT CLOCK_FLYOUT_WIDTH = 470;
static const INT CLOCK_FLYOUT_HEIGHT = 300;
static const INT ADDITIONAL_CLOCKS_HEIGHT = 148;
static const INT ADDITIONAL_CLOCK_RADIUS = 35;

static const WCHAR szDefaultSettingsLink[] = L"Change date and time settings...";

static INT ScaleForDpi(INT Value, INT Dpi)
{
    return MulDiv(Value, Dpi, 96);
}

static BOOL IsLeapYear(WORD Year)
{
    return (Year % 4 == 0) && ((Year % 100 != 0) || (Year % 400 == 0));
}

static WORD DaysInMonth(WORD Year, WORD Month)
{
    static const WORD Days[12] = { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };

    if (Month < 1 || Month > 12)
        return 30;
    if (Month == 2 && IsLeapYear(Year))
        return 29;
    return Days[Month - 1];
}


/* Storage contract shared with timedate_new's Additional Clocks page. */
struct TRAY_CLOCK_REG_TZI
{
    LONG Bias;
    LONG StandardBias;
    LONG DaylightBias;
    SYSTEMTIME StandardDate;
    SYSTEMTIME DaylightDate;
};

struct TRAY_ADDITIONAL_CLOCK
{
    WCHAR Name[256];
    TIME_ZONE_INFORMATION Zone;
};

static BOOL ReadClockString(HKEY Key, LPCWSTR Value, LPWSTR Buffer, DWORD Characters)
{
    DWORD Type = 0, Size = Characters * sizeof(WCHAR);
    Buffer[0] = 0;
    if (RegQueryValueExW(Key, Value, NULL, &Type, (BYTE *)Buffer, &Size) != ERROR_SUCCESS ||
        Type != REG_SZ || Size < sizeof(WCHAR) || Size > Characters * sizeof(WCHAR) ||
        Size % sizeof(WCHAR) || Buffer[Size / sizeof(WCHAR) - 1] != 0)
    {
        Buffer[0] = 0;
        return FALSE;
    }
    return TRUE;
}

static BOOL ReadClockRule(HKEY Key, LPCWSTR Value, TRAY_CLOCK_REG_TZI *Rule)
{
    DWORD Type = 0, Size = sizeof(*Rule);
    return RegQueryValueExW(Key, Value, NULL, &Type, (BYTE *)Rule, &Size) == ERROR_SUCCESS &&
           Type == REG_BINARY && Size == sizeof(*Rule);
}

static BOOL ReadAdditionalClock(UINT Slot, WORD Year, TRAY_ADDITIONAL_CLOCK *Clock)
{
    WCHAR Path[384], KeyName[128];
    HKEY Key, DynamicKey;
    DWORD Enabled = 0, Type = 0, Size = sizeof(Enabled);
    TRAY_CLOCK_REG_TZI Rule;
    ZeroMemory(Clock, sizeof(*Clock));
    StringCchPrintfW(Path, _countof(Path), L"Control Panel\\TimeDate\\AdditionalClocks\\%u", Slot);
    if (RegOpenKeyExW(HKEY_CURRENT_USER, Path, 0, KEY_QUERY_VALUE, &Key) != ERROR_SUCCESS)
        return FALSE;

    BOOL Valid = RegQueryValueExW(Key, L"Enable", NULL, &Type, (BYTE *)&Enabled, &Size) == ERROR_SUCCESS &&
                 Type == REG_DWORD && Size == sizeof(Enabled) && Enabled &&
                 ReadClockString(Key, L"TzRegKeyName", KeyName, _countof(KeyName)) && KeyName[0];
    ReadClockString(Key, L"DisplayName", Clock->Name, _countof(Clock->Name));
    RegCloseKey(Key);
    if (!Valid || wcschr(KeyName, L'\\') || wcschr(KeyName, L'/'))
        return FALSE;

    if (FAILED(StringCchPrintfW(Path, _countof(Path),
                               L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\Time Zones\\%s", KeyName)) ||
        RegOpenKeyExW(HKEY_LOCAL_MACHINE, Path, 0, KEY_READ, &Key) != ERROR_SUCCESS)
        return FALSE;

    Valid = ReadClockRule(Key, L"TZI", &Rule);
    if (Valid && RegOpenKeyExW(Key, L"Dynamic DST", 0, KEY_QUERY_VALUE, &DynamicKey) == ERROR_SUCCESS)
    {
        DWORD First = 0, Last = 0, FirstType = 0, LastType = 0;
        DWORD FirstSize = sizeof(First), LastSize = sizeof(Last);
        if (RegQueryValueExW(DynamicKey, L"FirstEntry", NULL, &FirstType, (BYTE *)&First, &FirstSize) == ERROR_SUCCESS &&
            RegQueryValueExW(DynamicKey, L"LastEntry", NULL, &LastType, (BYTE *)&Last, &LastSize) == ERROR_SUCCESS &&
            FirstType == REG_DWORD && LastType == REG_DWORD &&
            FirstSize == sizeof(First) && LastSize == sizeof(Last) &&
            First > 0 && First <= Last && Last <= 65535)
        {
            WCHAR YearName[16];
            TRAY_CLOCK_REG_TZI YearRule;
            DWORD RuleYear = min(max((DWORD)Year, First), Last);
            StringCchPrintfW(YearName, _countof(YearName), L"%lu", RuleYear);
            if (ReadClockRule(DynamicKey, YearName, &YearRule))
                Rule = YearRule;
        }
        RegCloseKey(DynamicKey);
    }
    if (!Clock->Name[0])
        ReadClockString(Key, L"Display", Clock->Name, _countof(Clock->Name));
    RegCloseKey(Key);
    if (!Valid)
        return FALSE;
    if (!Clock->Name[0])
        StringCchCopyW(Clock->Name, _countof(Clock->Name), KeyName);

    Clock->Zone.Bias = Rule.Bias;
    Clock->Zone.StandardBias = Rule.StandardBias;
    Clock->Zone.DaylightBias = Rule.DaylightBias;
    Clock->Zone.StandardDate = Rule.StandardDate;
    Clock->Zone.DaylightDate = Rule.DaylightDate;
    return TRUE;
}

class CTrayClockFlyout :
    public CComCoClass<CTrayClockFlyout>,
    public CComObjectRootEx<CComMultiThreadModelNoCS>,
    public CWindowImpl<CTrayClockFlyout, CWindow, CControlWinTraits>,
    public IOleWindow
{
    HWND m_hwndOwner;
    RECT m_rcControlPanelLink;
    WCHAR m_szSettingsLink[128];

    HFONT m_hFont;
    HFONT m_hFontBold;
    HFONT m_hFontTime;
    HFONT m_hFontLink;

    INT m_dpi;
    SIZE m_sizeWindow;
    TRAY_ADDITIONAL_CLOCK m_AdditionalClocks[2];
    UINT m_AdditionalCount;
    DWORD m_dwLastDismissTime;
    BOOL m_bLinkHover;
    BOOL m_bMouseTracking;
    BOOL m_bHiding;

    VOID DeleteFonts()
    {
        if (m_hFont)
        {
            DeleteObject(m_hFont);
            m_hFont = NULL;
        }
        if (m_hFontBold)
        {
            DeleteObject(m_hFontBold);
            m_hFontBold = NULL;
        }
        if (m_hFontTime)
        {
            DeleteObject(m_hFontTime);
            m_hFontTime = NULL;
        }
        if (m_hFontLink)
        {
            DeleteObject(m_hFontLink);
            m_hFontLink = NULL;
        }
    }

    VOID RecreateFonts()
    {
        NONCLIENTMETRICSW ncm;
        LOGFONTW lf;

        ZeroMemory(&ncm, sizeof(ncm));
        ncm.cbSize = sizeof(ncm);
        if (!SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, sizeof(ncm), &ncm, 0))
        {
            ZeroMemory(&lf, sizeof(lf));
            GetObjectW(GetStockObject(DEFAULT_GUI_FONT), sizeof(lf), &lf);
        }
        else
        {
            lf = ncm.lfMessageFont;
        }

        DeleteFonts();

        m_hFont = CreateFontIndirectW(&lf);

        lf.lfWeight = FW_BOLD;
        m_hFontBold = CreateFontIndirectW(&lf);

        lf = ncm.lfMessageFont;
        if (lf.lfFaceName[0] == L'\0')
            GetObjectW(GetStockObject(DEFAULT_GUI_FONT), sizeof(lf), &lf);
        lf.lfHeight = MulDiv(lf.lfHeight, 14, 9);
        lf.lfWeight = FW_BOLD;
        m_hFontTime = CreateFontIndirectW(&lf);

        lf = ncm.lfMessageFont;
        if (lf.lfFaceName[0] == L'\0')
            GetObjectW(GetStockObject(DEFAULT_GUI_FONT), sizeof(lf), &lf);
        lf.lfUnderline = TRUE;
        m_hFontLink = CreateFontIndirectW(&lf);
    }

    HFONT NormalFont() const
    {
        return m_hFont ? m_hFont : (HFONT)GetStockObject(DEFAULT_GUI_FONT);
    }

    HFONT BoldFont() const
    {
        return m_hFontBold ? m_hFontBold : NormalFont();
    }

    HFONT TimeFont() const
    {
        return m_hFontTime ? m_hFontTime : BoldFont();
    }

    HFONT LinkFont() const
    {
        return m_hFontLink ? m_hFontLink : NormalFont();
    }

    VOID GetDesiredWindowSize(PSIZE pSize) const
    {
        RECT rc = { 0, 0,
                    ScaleForDpi(CLOCK_FLYOUT_WIDTH, m_dpi),
                    ScaleForDpi(CLOCK_FLYOUT_HEIGHT + (m_AdditionalCount ? ADDITIONAL_CLOCKS_HEIGHT : 0), m_dpi) };
        DWORD dwStyle = WS_POPUP | WS_BORDER | WS_CLIPSIBLINGS | WS_CLIPCHILDREN;
        DWORD dwExStyle = WS_EX_TOOLWINDOW | WS_EX_TOPMOST;

        AdjustWindowRectEx(&rc, dwStyle, FALSE, dwExStyle);
        pSize->cx = rc.right - rc.left;
        pSize->cy = rc.bottom - rc.top;
    }

    VOID UpdateLayout()
    {
        RECT rcClient;

        GetClientRect(&rcClient);
        m_rcControlPanelLink.left = ScaleForDpi(16, m_dpi);
        m_rcControlPanelLink.right = rcClient.right - ScaleForDpi(16, m_dpi);
        m_rcControlPanelLink.top = rcClient.bottom - ScaleForDpi(42, m_dpi);
        m_rcControlPanelLink.bottom = rcClient.bottom - ScaleForDpi(12, m_dpi);
    }

    VOID DrawAnalogClock(HDC hDC, const SYSTEMTIME& st, INT centerX, INT centerY, INT radius)
    {
        RECT bounds = {centerX - radius, centerY - radius,
                       centerX + radius + 1, centerY + radius + 1};
        ClockCoreDraw(hDC, &bounds, &st, CLOCK_RENDER_SECONDS, m_dpi);
    }

    VOID DrawCalendar(HDC hDC, const SYSTEMTIME& st, const RECT& rcCalendar)
    {
        SYSTEMTIME firstDay = st;
        WCHAR szFirstDay[8] = { 0 };
        WCHAR szMonthFormat[64] = { 0 };
        WCHAR szMonth[64] = { 0 };
        INT firstDaySetting = 0;

        firstDay.wDay = 1;
        FILETIME firstDayFileTime;
        if (!SystemTimeToFileTime(&firstDay, &firstDayFileTime) ||
            !FileTimeToSystemTime(&firstDayFileTime, &firstDay))
        {
            firstDay.wDayOfWeek = 0;
        }

        if (GetLocaleInfoW(LOCALE_USER_DEFAULT, LOCALE_IFIRSTDAYOFWEEK,
                           szFirstDay, _countof(szFirstDay)))
        {
            firstDaySetting = StrToIntW(szFirstDay);
        }
        const INT firstDayOfWeek = (firstDaySetting + 1) % 7;

        if (!GetLocaleInfoW(LOCALE_USER_DEFAULT, LOCALE_SYEARMONTH,
                            szMonthFormat, _countof(szMonthFormat)))
        {
            StringCchCopyW(szMonthFormat, _countof(szMonthFormat), L"MMMM yyyy");
        }
        if (GetDateFormatW(LOCALE_USER_DEFAULT, 0, &st, szMonthFormat,
                           szMonth, _countof(szMonth)) == 0)
        {
            GetDateFormatW(LOCALE_USER_DEFAULT, 0, &st, L"MMMM yyyy",
                           szMonth, _countof(szMonth));
        }

        const INT titleHeight = ScaleForDpi(26, m_dpi);
        const INT weekdayHeight = ScaleForDpi(22, m_dpi);
        const INT rowHeight = (rcCalendar.bottom - rcCalendar.top - titleHeight - weekdayHeight) / 6;
        const INT cellWidth = (rcCalendar.right - rcCalendar.left) / 7;

        RECT rcTitle = rcCalendar;
        rcTitle.bottom = rcTitle.top + titleHeight;

        HFONT hOldFont = (HFONT)SelectObject(hDC, BoldFont());
        SetTextColor(hDC, GetSysColor(COLOR_WINDOWTEXT));
        DrawTextW(hDC, szMonth, -1, &rcTitle,
                  DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);

        for (INT column = 0; column < 7; ++column)
        {
            const INT dayOfWeek = (firstDayOfWeek + column) % 7;
            WCHAR szWeekday[24] = { 0 };
            RECT rcCell = {
                rcCalendar.left + column * cellWidth,
                rcTitle.bottom,
                rcCalendar.left + (column + 1) * cellWidth,
                rcTitle.bottom + weekdayHeight
            };

            GetLocaleInfoW(LOCALE_USER_DEFAULT,
                           LOCALE_SABBREVDAYNAME1 + ((dayOfWeek + 6) % 7),
                           szWeekday, _countof(szWeekday));
            DrawTextW(hDC, szWeekday, -1, &rcCell,
                      DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
        }

        const INT leadingDays = (firstDay.wDayOfWeek - firstDayOfWeek + 7) % 7;
        const WORD currentDays = DaysInMonth(st.wYear, st.wMonth);
        const WORD previousMonth = (st.wMonth == 1) ? 12 : st.wMonth - 1;
        const WORD previousYear = (st.wMonth == 1) ? st.wYear - 1 : st.wYear;
        const WORD nextMonth = (st.wMonth == 12) ? 1 : st.wMonth + 1;
        const WORD nextYear = (st.wMonth == 12) ? st.wYear + 1 : st.wYear;
        const WORD previousDays = DaysInMonth(previousYear, previousMonth);

        const COLORREF clrHighlight = GetSysColor(COLOR_HIGHLIGHT);
        HPEN hHighlightPen = CreatePen(PS_SOLID, 1, clrHighlight);

        SelectObject(hDC, NormalFont());

        for (INT cell = 0; cell < 42; ++cell)
        {
            WORD year, month, day;
            BOOL bInMonth = TRUE;

            if (cell < leadingDays)
            {
                year = previousYear;
                month = previousMonth;
                day = (WORD)(previousDays - leadingDays + cell + 1);
                bInMonth = FALSE;
            }
            else if (cell < leadingDays + currentDays)
            {
                year = st.wYear;
                month = st.wMonth;
                day = (WORD)(cell - leadingDays + 1);
            }
            else
            {
                year = nextYear;
                month = nextMonth;
                day = (WORD)(cell - leadingDays - currentDays + 1);
                bInMonth = FALSE;
            }

            const INT row = cell / 7;
            const INT column = cell % 7;
            RECT rcCell = {
                rcCalendar.left + column * cellWidth,
                rcTitle.bottom + weekdayHeight + row * rowHeight,
                rcCalendar.left + (column + 1) * cellWidth,
                rcTitle.bottom + weekdayHeight + (row + 1) * rowHeight
            };

            const BOOL bToday = (year == st.wYear && month == st.wMonth && day == st.wDay);
            if (bToday)
            {
                RECT rcHighlight = rcCell;
                InflateRect(&rcHighlight, -ScaleForDpi(3, m_dpi), -ScaleForDpi(2, m_dpi));
                HBRUSH hOldBrush = (HBRUSH)SelectObject(hDC, GetSysColorBrush(COLOR_HIGHLIGHT));
                HPEN hOldPen = (HPEN)SelectObject(hDC, hHighlightPen);
                RoundRect(hDC, rcHighlight.left, rcHighlight.top,
                          rcHighlight.right, rcHighlight.bottom,
                          ScaleForDpi(6, m_dpi), ScaleForDpi(6, m_dpi));
                SelectObject(hDC, hOldPen);
                SelectObject(hDC, hOldBrush);
                SetTextColor(hDC, GetSysColor(COLOR_HIGHLIGHTTEXT));
            }
            else
            {
                SetTextColor(hDC, GetSysColor(bInMonth ? COLOR_WINDOWTEXT : COLOR_GRAYTEXT));
            }

            WCHAR szDay[8];
            wsprintfW(szDay, L"%u", day);
            DrawTextW(hDC, szDay, -1, &rcCell,
                      DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
        }

        DeleteObject(hHighlightPen);
        SelectObject(hDC, hOldFont);
    }

    VOID DrawSeparator(HDC hDC, const RECT& rc, BOOL bVertical)
    {
        RECT rcShadow = rc;
        RECT rcHighlight = rc;

        if (bVertical)
        {
            rcShadow.right = rcShadow.left + 1;
            rcHighlight.left++;
            rcHighlight.right++;
        }
        else
        {
            rcShadow.bottom = rcShadow.top + 1;
            rcHighlight.top++;
            rcHighlight.bottom++;
        }

        FillRect(hDC, &rcShadow, GetSysColorBrush(COLOR_3DSHADOW));
        FillRect(hDC, &rcHighlight, GetSysColorBrush(COLOR_3DHILIGHT));
    }

    VOID ReloadAdditionalClocks()
    {
        SYSTEMTIME utc, local;
        GetSystemTime(&utc);
        m_AdditionalCount = 0;
        for (UINT slot = 1; slot <= _countof(m_AdditionalClocks); ++slot)
        {
            TRAY_ADDITIONAL_CLOCK clock;
            if (ReadAdditionalClock(slot, utc.wYear, &clock) &&
                SystemTimeToTzSpecificLocalTime(&clock.Zone, &utc, &local))
            {
                /* A UTC New Year's Eve may already be January in the remote zone. */
                if (local.wYear != utc.wYear)
                {
                    TRAY_ADDITIONAL_CLOCK yearClock;
                    if (ReadAdditionalClock(slot, local.wYear, &yearClock))
                        clock = yearClock;
                }
                m_AdditionalClocks[m_AdditionalCount++] = clock;
            }
        }
    }

    VOID DrawAdditionalClocks(HDC dc, const RECT& client, const SYSTEMTIME& utc)
    {
        if (!m_AdditionalCount)
            return;

        const INT margin = ScaleForDpi(20, m_dpi);
        const INT top = ScaleForDpi(252, m_dpi);
        const INT width = (client.right - 2 * margin) / (INT)m_AdditionalCount;
        RECT separator = { margin, top, client.right - margin, top + 2 };
        DrawSeparator(dc, separator, FALSE);
        HFONT oldFont = (HFONT)SelectObject(dc, BoldFont());
        SetTextColor(dc, GetSysColor(COLOR_WINDOWTEXT));
        for (UINT i = 0; i < m_AdditionalCount; ++i)
        {
            const TRAY_ADDITIONAL_CLOCK& clock = m_AdditionalClocks[i];
            SYSTEMTIME local;
            WCHAR time[128] = L"", date[128] = L"";
            RECT text = { margin + (INT)i * width + 4, top + ScaleForDpi(4, m_dpi),
                          margin + ((INT)i + 1) * width - 4, top + ScaleForDpi(24, m_dpi) };
            SelectObject(dc, BoldFont());
            DrawTextW(dc, clock.Name, -1, &text,
                      DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
            if (!SystemTimeToTzSpecificLocalTime(&clock.Zone, &utc, &local))
                continue;
            DrawAnalogClock(dc, local, (text.left + text.right) / 2,
                            top + ScaleForDpi(62, m_dpi),
                            ScaleForDpi(ADDITIONAL_CLOCK_RADIUS, m_dpi));
            if (!GetTimeFormatW(LOCALE_USER_DEFAULT, g_TaskbarSettings.bShowSeconds ? 0 : TIME_NOSECONDS,
                                &local, NULL, time, _countof(time)))
                StringCchPrintfW(time, _countof(time), L"%02u:%02u", local.wHour, local.wMinute);
            if (!GetDateFormatW(LOCALE_USER_DEFAULT, DATE_SHORTDATE, &local, NULL, date, _countof(date)))
                StringCchPrintfW(date, _countof(date), L"%04u-%02u-%02u", local.wYear, local.wMonth, local.wDay);
            SelectObject(dc, TimeFont());
            text.top = top + ScaleForDpi(100, m_dpi);
            text.bottom = top + ScaleForDpi(123, m_dpi);
            DrawTextW(dc, time, -1, &text,
                      DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
            SelectObject(dc, NormalFont());
            text.top = top + ScaleForDpi(123, m_dpi);
            text.bottom = top + ScaleForDpi(145, m_dpi);
            DrawTextW(dc, date, -1, &text,
                      DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
        }
        SelectObject(dc, oldFont);
    }

    VOID DrawFlyout(HDC hDC, const RECT& rcClient)
    {
        SYSTEMTIME st, utc;
        WCHAR szTime[128] = L"";
        WCHAR szWeekday[128] = L"";
        WCHAR szDate[128] = L"";
        RECT rcCalendar;
        RECT rcLeft;
        RECT rcText;
        RECT rcSeparator;
        const INT centerX = ScaleForDpi(95, m_dpi);
        const INT centerY = ScaleForDpi(78, m_dpi);
        const INT radius = ScaleForDpi(55, m_dpi);

        UpdateLayout();
        GetSystemTime(&utc);
        if (!SystemTimeToTzSpecificLocalTime(NULL, &utc, &st))
            GetLocalTime(&st);

        FillRect(hDC, &rcClient, GetSysColorBrush(COLOR_3DFACE));
        SetBkMode(hDC, TRANSPARENT);

        /* The flyout's main clock always shows seconds. */
        GetTimeFormatW(LOCALE_USER_DEFAULT, 0, &st, NULL,
                       szTime, _countof(szTime));
        GetDateFormatW(LOCALE_USER_DEFAULT, 0, &st, L"dddd",
                       szWeekday, _countof(szWeekday));
        GetDateFormatW(LOCALE_USER_DEFAULT, DATE_LONGDATE, &st, NULL,
                       szDate, _countof(szDate));

        DrawAnalogClock(hDC, st, centerX, centerY, radius);

        rcLeft.left = ScaleForDpi(12, m_dpi);
        rcLeft.right = ScaleForDpi(178, m_dpi);

        HFONT hOldFont = (HFONT)SelectObject(hDC, TimeFont());
        SetTextColor(hDC, GetSysColor(COLOR_WINDOWTEXT));
        rcText = rcLeft;
        rcText.top = ScaleForDpi(143, m_dpi);
        rcText.bottom = ScaleForDpi(173, m_dpi);
        DrawTextW(hDC, szTime, -1, &rcText,
                  DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);

        SelectObject(hDC, NormalFont());
        rcText.top = ScaleForDpi(175, m_dpi);
        rcText.bottom = ScaleForDpi(201, m_dpi);
        DrawTextW(hDC, szWeekday, -1, &rcText,
                  DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);

        rcCalendar.left = rcClient.right - ScaleForDpi(274, m_dpi);
        rcCalendar.top = ScaleForDpi(24, m_dpi);
        rcCalendar.right = rcClient.right - ScaleForDpi(20, m_dpi);
        rcCalendar.bottom = ScaleForDpi(216, m_dpi);
        DrawCalendar(hDC, st, rcCalendar);

        SelectObject(hDC, NormalFont());
        SetTextColor(hDC, GetSysColor(COLOR_WINDOWTEXT));
        rcText = rcCalendar;
        rcText.top = ScaleForDpi(221, m_dpi);
        rcText.bottom = ScaleForDpi(245, m_dpi);
        DrawTextW(hDC, szDate, -1, &rcText,
                  DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);

        rcSeparator.left = ScaleForDpi(180, m_dpi);
        rcSeparator.top = ScaleForDpi(24, m_dpi);
        rcSeparator.right = rcSeparator.left + 2;
        rcSeparator.bottom = ScaleForDpi(246, m_dpi);
        DrawSeparator(hDC, rcSeparator, TRUE);

        DrawAdditionalClocks(hDC, rcClient, utc);

        rcSeparator.left = ScaleForDpi(20, m_dpi);
        rcSeparator.right = rcClient.right - ScaleForDpi(20, m_dpi);
        rcSeparator.top = rcClient.bottom - ScaleForDpi(48, m_dpi);
        rcSeparator.bottom = rcSeparator.top + 2;
        DrawSeparator(hDC, rcSeparator, FALSE);

        COLORREF clrLink = GetSysColor(COLOR_HOTLIGHT);
        if (m_bLinkHover)
            clrLink = RGB(GetRValue(clrLink) * 3 / 4,
                          GetGValue(clrLink) * 3 / 4,
                          GetBValue(clrLink) * 3 / 4);
        SetTextColor(hDC, clrLink);
        SelectObject(hDC, LinkFont());
        DrawTextW(hDC, m_szSettingsLink, -1, &m_rcControlPanelLink,
                  DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);

        SelectObject(hDC, hOldFont);
    }

    BOOL PositionFlyout()
    {
        RECT rcOwner, rcWork;
        MONITORINFO mi = { sizeof(mi) };
        GetDesiredWindowSize(&m_sizeWindow);

        if (!m_hwndOwner || !::GetWindowRect(m_hwndOwner, &rcOwner))
            return FALSE;

        HMONITOR hMonitor = MonitorFromRect(&rcOwner, MONITOR_DEFAULTTONEAREST);
        if (hMonitor && GetMonitorInfoW(hMonitor, &mi))
            rcWork = mi.rcWork;
        else
        {
            if (!SystemParametersInfoW(SPI_GETWORKAREA, 0, &rcWork, 0))
                return FALSE;
        }

        const INT width = m_sizeWindow.cx;
        const INT height = m_sizeWindow.cy;
        INT x = rcOwner.right - width;
        INT y = rcOwner.top - height - ScaleForDpi(4, m_dpi);
        if (y < rcWork.top)
            y = rcOwner.bottom + ScaleForDpi(4, m_dpi);

        if (width >= rcWork.right - rcWork.left || x < rcWork.left)
            x = rcWork.left;
        else if (x + width > rcWork.right)
            x = rcWork.right - width;
        if (height >= rcWork.bottom - rcWork.top || y < rcWork.top)
            y = rcWork.top;
        else if (y + height > rcWork.bottom)
            y = rcWork.bottom - height;

        return SetWindowPos(HWND_TOPMOST, x, y, width, height, SWP_NOACTIVATE);
    }

    VOID Show()
    {
        if (IsWindowVisible())
        {
            Hide();
            return;
        }

        const DWORD dwNow = GetTickCount();
        if (m_dwLastDismissTime != 0 &&
            dwNow - m_dwLastDismissTime < TRAY_CLOCK_FLYOUT_DISMISS_DELAY)
        {
            return;
        }

        ReloadAdditionalClocks();
        if (!PositionFlyout())
            return;
        SetTimer(TCFM_TIMER, 1000, NULL);
        Invalidate(FALSE);
        ShowWindow(SW_SHOWNOACTIVATE);
        SetForegroundWindow(m_hWnd);
        ::SetFocus(m_hWnd);
    }

    VOID Hide()
    {
        if (!m_hWnd || m_bHiding)
            return;

        m_bHiding = TRUE;
        KillTimer(TCFM_TIMER);
        if (IsWindowVisible())
            ShowWindow(SW_HIDE);
        m_bLinkHover = FALSE;
        m_bHiding = FALSE;
    }

    VOID Dismiss()
    {
        if (IsWindowVisible() && !m_bHiding)
        {
            m_dwLastDismissTime = GetTickCount();
            Hide();
        }
    }

    VOID OpenDateTimeSettings()
    {
        Hide();
        HINSTANCE hResult = ShellExecuteW(m_hWnd, L"open", L"control.exe",
                                          L"timedate.cpl", NULL, SW_SHOWNORMAL);
        if ((INT_PTR)hResult <= 32)
            WARN("Failed to open date and time settings (ShellExecute=%p)\n", hResult);
    }

public:
    CTrayClockFlyout() :
        m_hwndOwner(NULL),
        m_hFont(NULL),
        m_hFontBold(NULL),
        m_hFontTime(NULL),
        m_hFontLink(NULL),
        m_dpi(96),
        m_AdditionalCount(0),
        m_dwLastDismissTime(0),
        m_bLinkHover(FALSE),
        m_bMouseTracking(FALSE),
        m_bHiding(FALSE)
    {
        ZeroMemory(&m_rcControlPanelLink, sizeof(m_rcControlPanelLink));
        ZeroMemory(&m_sizeWindow, sizeof(m_sizeWindow));
        ZeroMemory(m_AdditionalClocks, sizeof(m_AdditionalClocks));
        StringCchCopyW(m_szSettingsLink, _countof(m_szSettingsLink), szDefaultSettingsLink);
    }

    ~CTrayClockFlyout()
    {
        DeleteFonts();
    }

    HRESULT Initialize(IN HWND hwndOwner)
    {
        m_hwndOwner = hwndOwner;

        HDC hScreenDC = ::GetDC(NULL);
        if (hScreenDC)
        {
            m_dpi = GetDeviceCaps(hScreenDC, LOGPIXELSX);
            ::ReleaseDC(NULL, hScreenDC);
        }
        if (m_dpi <= 0)
            m_dpi = 96;

        GetDesiredWindowSize(&m_sizeWindow);

        if (!LoadStringW(hExplorerInstance, IDS_TRAYCLOCK_FLYOUT_SETTINGS,
                         m_szSettingsLink, _countof(m_szSettingsLink)))
        {
            StringCchCopyW(m_szSettingsLink, _countof(m_szSettingsLink),
                           szDefaultSettingsLink);
        }

        DWORD dwStyle = WS_POPUP | WS_BORDER | WS_CLIPSIBLINGS | WS_CLIPCHILDREN;
        DWORD dwExStyle = WS_EX_TOOLWINDOW | WS_EX_TOPMOST;
        RECT rcWindow = { 0, 0, m_sizeWindow.cx, m_sizeWindow.cy };

        Create(hwndOwner, rcWindow, L"", dwStyle, dwExStyle);
        if (!m_hWnd)
            return E_FAIL;

        RecreateFonts();
        UpdateLayout();
        return S_OK;
    }

    LRESULT OnEraseBackground(UINT uMsg, WPARAM wParam, LPARAM lParam, BOOL& bHandled)
    {
        return TRUE;
    }

    LRESULT OnPaint(UINT uMsg, WPARAM wParam, LPARAM lParam, BOOL& bHandled)
    {
        PAINTSTRUCT ps;
        HDC hDC = (HDC)wParam;
        BOOL bBeginPaint = FALSE;

        if (wParam == 0)
        {
            hDC = BeginPaint(&ps);
            bBeginPaint = TRUE;
        }
        if (!hDC)
            return 0;

        RECT rcClient;
        GetClientRect(&rcClient);

        if (rcClient.right > 0 && rcClient.bottom > 0)
        {
            HDC hMemDC = CreateCompatibleDC(hDC);
            HBITMAP hBitmap = hMemDC ? CreateCompatibleBitmap(hDC, rcClient.right, rcClient.bottom) : NULL;

            if (hMemDC && hBitmap)
            {
                HBITMAP hOldBitmap = (HBITMAP)SelectObject(hMemDC, hBitmap);
                DrawFlyout(hMemDC, rcClient);
                BitBlt(hDC, 0, 0, rcClient.right, rcClient.bottom, hMemDC, 0, 0, SRCCOPY);
                SelectObject(hMemDC, hOldBitmap);
            }
            else
            {
                DrawFlyout(hDC, rcClient);
            }

            if (hBitmap)
                DeleteObject(hBitmap);
            if (hMemDC)
                DeleteDC(hMemDC);
        }

        if (bBeginPaint)
            EndPaint(&ps);
        return 0;
    }

    LRESULT OnSize(UINT uMsg, WPARAM wParam, LPARAM lParam, BOOL& bHandled)
    {
        UpdateLayout();
        Invalidate(FALSE);
        return 0;
    }

    LRESULT OnDestroy(UINT uMsg, WPARAM wParam, LPARAM lParam, BOOL& bHandled)
    {
        KillTimer(TCFM_TIMER);
        DeleteFonts();
        return 0;
    }

    LRESULT OnThemeChanged(UINT uMsg, WPARAM wParam, LPARAM lParam, BOOL& bHandled)
    {
        Invalidate(FALSE);
        return 0;
    }

    LRESULT OnSettingChange(UINT uMsg, WPARAM wParam, LPARAM lParam, BOOL& bHandled)
    {
        if (wParam == SPI_SETNONCLIENTMETRICS)
        {
            RecreateFonts();
            Invalidate(FALSE);
        }
        bHandled = FALSE;
        return 0;
    }

    LRESULT OnShowFlyout(UINT uMsg, WPARAM wParam, LPARAM lParam, BOOL& bHandled)
    {
        Show();
        return TRUE;
    }

    LRESULT OnHideFlyout(UINT uMsg, WPARAM wParam, LPARAM lParam, BOOL& bHandled)
    {
        Hide();
        return TRUE;
    }

    LRESULT OnKillFocus(UINT uMsg, WPARAM wParam, LPARAM lParam, BOOL& bHandled)
    {
        Dismiss();
        bHandled = FALSE;
        return 0;
    }

    LRESULT OnActivate(UINT uMsg, WPARAM wParam, LPARAM lParam, BOOL& bHandled)
    {
        if (LOWORD(wParam) == WA_INACTIVE)
            Dismiss();
        bHandled = FALSE;
        return 0;
    }

    LRESULT OnActivateApp(UINT uMsg, WPARAM wParam, LPARAM lParam, BOOL& bHandled)
    {
        if (!wParam)
            Dismiss();
        bHandled = FALSE;
        return 0;
    }

    LRESULT OnKeyDown(UINT uMsg, WPARAM wParam, LPARAM lParam, BOOL& bHandled)
    {
        if (wParam == VK_ESCAPE)
        {
            Hide();
            if (m_hwndOwner)
            {
                SetForegroundWindow(m_hwndOwner);
                ::SetFocus(m_hwndOwner);
            }
            return 0;
        }
        if (wParam == VK_RETURN || wParam == VK_SPACE)
        {
            OpenDateTimeSettings();
            return 0;
        }
        bHandled = FALSE;
        return 0;
    }

    LRESULT OnTimer(UINT uMsg, WPARAM wParam, LPARAM lParam, BOOL& bHandled)
    {
        if (wParam != TCFM_TIMER || !IsWindowVisible())
            return 0;
        UINT oldCount = m_AdditionalCount;
        ReloadAdditionalClocks();
        if (!!oldCount != !!m_AdditionalCount)
        {
            if (!PositionFlyout())
            {
                Hide();
                return 0;
            }
            m_bLinkHover = FALSE;
        }
        Invalidate(FALSE);
        return 0;
    }

    LRESULT OnMouseMove(UINT uMsg, WPARAM wParam, LPARAM lParam, BOOL& bHandled)
    {
        POINT pt = { (SHORT)LOWORD(lParam), (SHORT)HIWORD(lParam) };
        const BOOL bHover = PtInRect(&m_rcControlPanelLink, pt) != FALSE;

        if (bHover != m_bLinkHover)
        {
            m_bLinkHover = bHover;
            InvalidateRect(&m_rcControlPanelLink, FALSE);
        }

        if (!m_bMouseTracking)
        {
            TRACKMOUSEEVENT tme = { sizeof(tme), TME_LEAVE, m_hWnd, 0 };
            if (TrackMouseEvent(&tme))
                m_bMouseTracking = TRUE;
        }
        return 0;
    }

    LRESULT OnMouseLeave(UINT uMsg, WPARAM wParam, LPARAM lParam, BOOL& bHandled)
    {
        m_bMouseTracking = FALSE;
        if (m_bLinkHover)
        {
            m_bLinkHover = FALSE;
            InvalidateRect(&m_rcControlPanelLink, FALSE);
        }
        return 0;
    }

    LRESULT OnSetCursor(UINT uMsg, WPARAM wParam, LPARAM lParam, BOOL& bHandled)
    {
        if (LOWORD(lParam) == HTCLIENT)
        {
            POINT pt;
            GetCursorPos(&pt);
            ScreenToClient(&pt);
            if (PtInRect(&m_rcControlPanelLink, pt))
            {
                SetCursor(LoadCursorW(NULL, IDC_HAND));
                return TRUE;
            }
        }
        bHandled = FALSE;
        return 0;
    }

    LRESULT OnLButtonUp(UINT uMsg, WPARAM wParam, LPARAM lParam, BOOL& bHandled)
    {
        POINT pt = { (SHORT)LOWORD(lParam), (SHORT)HIWORD(lParam) };
        if (PtInRect(&m_rcControlPanelLink, pt))
            OpenDateTimeSettings();
        return 0;
    }

    DECLARE_NOT_AGGREGATABLE(CTrayClockFlyout)
    DECLARE_PROTECT_FINAL_CONSTRUCT()

    BEGIN_COM_MAP(CTrayClockFlyout)
        COM_INTERFACE_ENTRY_IID(IID_IOleWindow, IOleWindow)
    END_COM_MAP()

    DECLARE_WND_CLASS_EX(szTrayClockFlyoutClass, CS_DBLCLKS, COLOR_3DFACE)

    BEGIN_MSG_MAP(CTrayClockFlyout)
        MESSAGE_HANDLER(WM_DESTROY, OnDestroy)
        MESSAGE_HANDLER(WM_SIZE, OnSize)
        MESSAGE_HANDLER(WM_ERASEBKGND, OnEraseBackground)
        MESSAGE_HANDLER(WM_PAINT, OnPaint)
        MESSAGE_HANDLER(WM_PRINTCLIENT, OnPaint)
        MESSAGE_HANDLER(WM_THEMECHANGED, OnThemeChanged)
        MESSAGE_HANDLER(WM_SETTINGCHANGE, OnSettingChange)
        MESSAGE_HANDLER(WM_KILLFOCUS, OnKillFocus)
        MESSAGE_HANDLER(WM_ACTIVATE, OnActivate)
        MESSAGE_HANDLER(WM_ACTIVATEAPP, OnActivateApp)
        MESSAGE_HANDLER(WM_KEYDOWN, OnKeyDown)
        MESSAGE_HANDLER(WM_TIMER, OnTimer)
        MESSAGE_HANDLER(WM_MOUSEMOVE, OnMouseMove)
        MESSAGE_HANDLER(WM_MOUSELEAVE, OnMouseLeave)
        MESSAGE_HANDLER(WM_SETCURSOR, OnSetCursor)
        MESSAGE_HANDLER(WM_LBUTTONUP, OnLButtonUp)
        MESSAGE_HANDLER(TCFM_SHOW, OnShowFlyout)
        MESSAGE_HANDLER(TCFM_HIDE, OnHideFlyout)
    END_MSG_MAP()

    STDMETHODIMP GetWindow(HWND* phwnd) override
    {
        if (!phwnd)
            return E_INVALIDARG;
        *phwnd = m_hWnd;
        return S_OK;
    }

    STDMETHODIMP ContextSensitiveHelp(BOOL fEnterMode) override
    {
        return E_NOTIMPL;
    }
};

VOID CTrayClockFlyout_Show(IN HWND hwndFlyout)
{
    if (hwndFlyout)
        SendMessageW(hwndFlyout, TCFM_SHOW, 0, 0);
}

VOID CTrayClockFlyout_Hide(IN HWND hwndFlyout)
{
    if (hwndFlyout)
        SendMessageW(hwndFlyout, TCFM_HIDE, 0, 0);
}

HRESULT CTrayClockFlyout_CreateInstance(HWND hwndOwner, REFIID riid, void **ppv)
{
    return ShellObjectCreatorInit<CTrayClockFlyout>(hwndOwner, riid, ppv);
}
