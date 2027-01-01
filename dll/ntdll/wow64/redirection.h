/*
 * PROJECT:    RC95-OS WOW64 runtime
 * LICENSE:    GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:    Bounded component-based guest namespace redirection
 * COPYRIGHT:  Copyright 1997-2029 Republic of CATV 95 <catv95republic@proton.me>
 */
#ifndef RC95_WOW64_REDIRECTION_H
#define RC95_WOW64_REDIRECTION_H
#include <reactos/rc95wow64.h>

/* RC95 policy, not a complete Windows version-specific redirection table.
 * Paths are counted UTF-16 NT object names. Match whole ASCII components
 * case-insensitively, without interpreting the rest of the Unicode path. */
RC95_WOW64_INLINE unsigned WowFold(unsigned c)
{
    return c >= 'A' && c <= 'Z' ? c + ('a' - 'A') : c;
}
RC95_WOW64_INLINE size_t WowLiteralLength(const char *s)
{
    size_t n = 0;
    while (s[n]) ++n;
    return n;
}
RC95_WOW64_INLINE int WowPrefix(const uint16_t *p, size_t n, const char *s)
{
    size_t i, len = WowLiteralLength(s);
    if (n < len) return 0;
    for (i = 0; i < len; ++i)
        if (WowFold(p[i]) != WowFold((unsigned char)s[i])) return 0;
    return 1;
}
RC95_WOW64_INLINE int WowComponent(const uint16_t *p, size_t n, const char *s)
{
    size_t len = WowLiteralLength(s);
    return WowPrefix(p, n, s) && (n == len || p[len] == '\\');
}
RC95_WOW64_INLINE int WowCanonical(const uint16_t *p, size_t n)
{
    size_t i, start = 0;
    for (i = 0; i <= n; ++i)
    {
        if (i != n && (p[i] == '/' || !p[i])) return 0;
        if (i == n || p[i] == '\\')
        {
            if ((i - start == 1 && p[start] == '.') ||
                (i - start == 2 && p[start] == '.' && p[start + 1] == '.')) return 0;
            if (i != n && i == start && i != 0) return 0;
            start = i + 1;
        }
    }
    return 1;
}
/* Return 1 for a rewrite, 0 for unchanged, -1 for ambiguous/oversized.
 * Capacity is in UTF-16 units and includes the final terminator. */
RC95_WOW64_INLINE int WowRewrite(uint16_t *p, size_t *n, size_t cap,
                                 size_t pos, size_t old, const char *replacement)
{
    size_t len = WowLiteralLength(replacement), i, tail;
    if (pos > *n || old > *n - pos || *n - old >= cap ||
        len >= cap - (*n - old)) return -1;
    tail = *n - pos - old;
    if (len > old)
        for (i = tail; i; --i) p[pos + len + i - 1] = p[pos + old + i - 1];
    else
        for (i = 0; i < tail; ++i) p[pos + len + i] = p[pos + old + i];
    for (i = 0; i < len; ++i) p[pos + i] = (uint16_t)(unsigned char)replacement[i];
    *n = *n - old + len;
    p[*n] = 0;
    return 1;
}
/* SystemRoot alias and DOS-device spelling of the actual boot Windows
 * directory. Sysnative bypasses redirection; selected architecture-neutral
 * subdirectories stay in System32. Object-manager aliases/reparse points
 * and relative handles are not a security boundary. */
RC95_WOW64_INLINE int WowRedirectFile(uint16_t *p, size_t *n, size_t cap,
                                      const uint16_t *root, size_t rootlen, int enabled)
{
    size_t pos, i, tail, alias = 0;
    if (!WowCanonical(p, *n)) return -1;
    if (WowComponent(p, *n, "\\SystemRoot")) pos = 11;
    else
    {
        if (WowPrefix(p, *n, "\\??\\")) alias = 4;
        else if (WowPrefix(p, *n, "\\DosDevices\\")) alias = 12;
        else if (WowPrefix(p, *n, "\\GLOBAL??\\")) alias = 10;
        else return 0;
        if (!rootlen || *n <= alias + rootlen) return 0;
        for (i = 0; i < rootlen; ++i)
            if (WowFold(p[alias + i]) != WowFold(root[i])) return 0;
        pos = alias + rootlen;
    }
    if (*n <= pos || p[pos++] != '\\') return 0;
    if (WowComponent(p + pos, *n - pos, "Sysnative"))
        return WowRewrite(p, n, cap, pos, 9, "System32");
    if (!enabled || !WowComponent(p + pos, *n - pos, "System32")) return 0;
    tail = pos + 8;
    if (*n > tail && p[tail] == '\\')
    {
        ++tail;
        if (WowComponent(p + tail, *n - tail, "drivers\\etc") ||
            WowComponent(p + tail, *n - tail, "catroot") ||
            WowComponent(p + tail, *n - tail, "catroot2") ||
            WowComponent(p + tail, *n - tail, "logfiles") ||
            WowComponent(p + tail, *n - tail, "spool") ||
            WowComponent(p + tail, *n - tail, "DriverStore")) return 0;
    }
    return WowRewrite(p, n, cap, pos, 8, "SysWOW64");
}
/* Public identity spelling only; never guess a registry hive from
 * arbitrary per-user aliases. RC95 applies the same private COM
 * split to machine Classes and SID-scoped user Classes hives. */
RC95_WOW64_INLINE int WowClassesRedirect(uint16_t *p, size_t *n, size_t cap, size_t classes)
{
    size_t child = classes + 1;
    if (*n > classes &&
        (WowComponent(p + child, *n - child, "CLSID") ||
         WowComponent(p + child, *n - child, "Interface") ||
         WowComponent(p + child, *n - child, "TypeLib")))
        return WowRewrite(p, n, cap, classes, 0, "\\Wow6432Node");
    return 0;
}

RC95_WOW64_INLINE int WowRedirectKey(uint16_t *p, size_t *n, size_t cap, int view32)
{
    const char *prefix = "\\Registry\\Machine\\Software";
    const char *user = "\\Registry\\User\\";
    size_t pos = WowLiteralLength(prefix), tail = pos + 1;
    size_t start, end, sid, i;
    if (!WowCanonical(p, *n)) return -1;
    if (!view32) return 0;
    if (WowComponent(p, *n, prefix))
    {
        if (*n > pos && WowComponent(p + tail, *n - tail, "Wow6432Node")) return 0;
        if (*n > pos && WowComponent(p + tail, *n - tail, "Classes"))
            return WowClassesRedirect(p, n, cap, tail + WowLiteralLength("Classes"));
        return WowRewrite(p, n, cap, pos, 0, "\\Wow6432Node");
    }
    if (!WowPrefix(p, *n, user)) return 0;
    start = WowLiteralLength(user);
    end = start;
    while (end < *n && p[end] != '\\') ++end;
    sid = start + 4;
    if (end <= sid || !WowPrefix(p + start, end - start, "S-1-")) return 0;
    /* Only numeric hyphen-delimited SID spelling, optionally _Classes. */
    for (i = sid; i < end && p[i] != '_'; ++i)
        if (!((p[i] >= '0' && p[i] <= '9') ||
              (p[i] == '-' && i > sid && i + 1 < end && p[i-1] != '-')))
            return 0;
    if (i == sid || p[i-1] == '-') return 0;
    if (i < end)
    {
        if (end - i != WowLiteralLength("_Classes") ||
            !WowPrefix(p + i, end - i, "_Classes")) return 0;
        return WowClassesRedirect(p, n, cap, end);
    }
    if (*n > end && WowComponent(p + end + 1, *n - end - 1, "Software\\Classes"))
        return WowClassesRedirect(p, n, cap, end + 1 + WowLiteralLength("Software\\Classes"));
    return 0;
}
#endif
