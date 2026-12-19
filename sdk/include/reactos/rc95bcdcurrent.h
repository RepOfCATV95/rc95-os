/*
 * PROJECT:    RC95-OS RC95LDR/kernel BCD selection handoff
 * LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:    Bounded private load-option transport for the selected BCD GUID
 * COPYRIGHT:  Copyright 1997-2028 Republic of CATV 95 <catv95republic@proton.me>
 */

#pragma once
#include <stddef.h>
#include <stdint.h>

#define RC95_BCD_CURRENT_KEY "RC95BCDENTRY"
#define RC95_BCD_CURRENT_GUID_CHARS 38u
#define RC95_BCD_CURRENT_EXTRA 64u
#define RC95_BCD_CURRENT_OPTIONS_LIMIT 8192u
#define RC95_BCD_CURRENT_REGISTRY_PATH L"HARDWARE\\RC95LDR"
#define RC95_BCD_CURRENT_REGISTRY_VALUE L"CurrentBcdEntry"

#ifdef _MSC_VER
#define RC95_BCD_INLINE static __inline
#else
#define RC95_BCD_INLINE static inline
#endif

RC95_BCD_INLINE char
Rc95BcdCurrentFold(char Ch)
{
    return Ch >= 'A' && Ch <= 'Z' ? (char)(Ch + ('a' - 'A')) : Ch;
}

RC95_BCD_INLINE int
Rc95BcdCurrentSeparator(char Ch)
{
    return Ch == ' ' || Ch == '\t' || Ch == ',' || Ch == '\r' || Ch == '\n';
}

/* Validate and normalize a counted GUID, rejecting the nil identifier. */
RC95_BCD_INLINE int
Rc95BcdCurrentGuid(const char *Text, size_t Length, char Output[39])
{
    size_t I;
    int Nonzero = 0;
    if (!Text || Length != RC95_BCD_CURRENT_GUID_CHARS ||
        Text[0] != '{' || Text[37] != '}')
        return 0;
    for (I = 1; I < 37; ++I)
    {
        char Ch = Rc95BcdCurrentFold(Text[I]);
        if (I == 9 || I == 14 || I == 19 || I == 24)
        {
            if (Ch != '-') return 0;
        }
        else
        {
            if (!((Ch >= '0' && Ch <= '9') || (Ch >= 'a' && Ch <= 'f')))
                return 0;
            if (Ch != '0') Nonzero = 1;
        }
    }
    if (!Nonzero) return 0;
    if (Output)
    {
        for (I = 0; I < Length; ++I)
            Output[I] = Rc95BcdCurrentFold(Text[I]);
        Output[Length] = 0;
    }
    return 1;
}

RC95_BCD_INLINE int
Rc95BcdCurrentFormat(uint32_t Data1, uint16_t Data2, uint16_t Data3,
                     const uint8_t Data4[8], char Output[39])
{
    const char Hex[] = "0123456789abcdef";
    uint8_t Bytes[16];
    unsigned I, Pos = 0;
    Bytes[0] = (uint8_t)(Data1 >> 24);
    Bytes[1] = (uint8_t)(Data1 >> 16);
    Bytes[2] = (uint8_t)(Data1 >> 8);
    Bytes[3] = (uint8_t)Data1;
    Bytes[4] = (uint8_t)(Data2 >> 8);
    Bytes[5] = (uint8_t)Data2;
    Bytes[6] = (uint8_t)(Data3 >> 8);
    Bytes[7] = (uint8_t)Data3;
    for (I = 0; I < 8; ++I) Bytes[8 + I] = Data4[I];
    Output[Pos++] = '{';
    for (I = 0; I < 16; ++I)
    {
        if (I == 4 || I == 6 || I == 8 || I == 10) Output[Pos++] = '-';
        Output[Pos++] = Hex[Bytes[I] >> 4];
        Output[Pos++] = Hex[Bytes[I] & 15];
    }
    Output[Pos++] = '}';
    Output[Pos] = 0;
    return Rc95BcdCurrentGuid(Output, Pos, NULL);
}

/* Return 1 for exactly one valid token, 0 for no token, -1 for malformed
 * or duplicate reserved tokens. The caller supplies the bounded length.
 * Never interpret an ordinary option containing the key as a substring. */
RC95_BCD_INLINE int
Rc95BcdCurrentScan(const char *Options, size_t Length, char Output[39])
{
    const char Key[] = RC95_BCD_CURRENT_KEY;
    const size_t KeyLength = sizeof(Key) - 1;
    size_t I = 0, Start, End, J;
    char Guid[39];
    int Found = 0;

    if (!Options) return Length ? -1 : 0;
    while (I < Length)
    {
        if (!Options[I]) return -1;
        while (I < Length && Rc95BcdCurrentSeparator(Options[I])) ++I;
        Start = I;
        while (I < Length && !Rc95BcdCurrentSeparator(Options[I]))
        {
            if (!Options[I]) return -1;
            ++I;
        }
        End = I;
        while (Start < End && (Options[Start] == '/' || Options[Start] == '-')) ++Start;
        if (End - Start < KeyLength) continue;
        for (J = 0; J < KeyLength; ++J)
            if (Rc95BcdCurrentFold(Options[Start + J]) != Rc95BcdCurrentFold(Key[J]))
                break;
        if (J != KeyLength) continue;
        if (Start + KeyLength < End &&
            Options[Start + KeyLength] != '=' && Options[Start + KeyLength] != ':')
            continue;
        if (Found || End - Start != KeyLength + 1 + RC95_BCD_CURRENT_GUID_CHARS ||
            Options[Start + KeyLength] != '=' ||
            !Rc95BcdCurrentGuid(Options + Start + KeyLength + 1,
                                RC95_BCD_CURRENT_GUID_CHARS, Guid))
            return -1;
        Found = 1;
    }
    if (Found && Output)
        for (J = 0; J < sizeof(Guid); ++J) Output[J] = Guid[J];
    return Found;
}

/* Append the actual loader-selected GUID. Refuse pre-existing reserved
 * tokens so user-supplied loadoptions cannot substitute another object.
 * Source may equal Destination (the normal BCD option-merging case). */
RC95_BCD_INLINE int
Rc95BcdCurrentAppend(const char *Source, char *Destination, size_t Capacity,
                     const char Guid[39])
{
    const char Key[] = RC95_BCD_CURRENT_KEY;
    size_t N = 0, I;
    if (!Destination || !Capacity || !Guid ||
        !Rc95BcdCurrentGuid(Guid, RC95_BCD_CURRENT_GUID_CHARS, NULL) || Guid[38])
        return 0;
    if (Source)
    {
        while (N < Capacity && Source[N]) ++N;
        if (N == Capacity || Rc95BcdCurrentScan(Source, N, NULL) != 0) return 0;
    }
    if (Capacity - N < (N ? 1u : 0u) + sizeof(Key) + 39u) return 0;
    for (I = 0; I < N; ++I) Destination[I] = Source[I];
    if (N) Destination[N++] = ' ';
    for (I = 0; I < sizeof(Key) - 1; ++I) Destination[N++] = Key[I];
    Destination[N++] = '=';
    for (I = 0; I < 39; ++I) Destination[N++] = Guid[I];
    return 1;
}

#undef RC95_BCD_INLINE
