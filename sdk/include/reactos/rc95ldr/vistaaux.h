/*
 * PROJECT:    RC95-OS shared loader ABI
 * LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:    Validate native Vista optional boot data
 * COPYRIGHT:  Copyright 1997-2028 Republic of CATV 95 <catv95republic@proton.me>
 */
#ifndef _RC95LDR_VISTAAUX_H_
#define _RC95LDR_VISTAAUX_H_
#include <reactos/rc95ldr/loaderblock.h>
#include <string.h>

static inline int Rc95BootIdentifierValid(const uint8_t Id[16])
{
    uint32_t I;
    for (I = 0; I < 16 && !Id[I]; ++I) {}
    /* Native GUID byte order: Data3 high byte at index 7. */
    return I == 16 || ((Id[7] & 0xf0u) == 0x40u && (Id[8] & 0xc0u) == 0x80u);
}

static inline int Rc95PerformanceValid(const RC95LDR_NT6_PERFORMANCE *Data)
{
    return Data && Data->EndTime >= Data->StartTime;
}

static inline int Rc95HeadlessValid(const RC95LDR_NT6_HEADLESS *Data)
{
    RC95LDR_NT6_HEADLESS Expected;
    if (!Data || Data->PortNumber < 1 || Data->PortNumber > 4 ||
        (Data->PortAddress != 0x3f8 && Data->PortAddress != 0x2f8 &&
         Data->PortAddress != 0x3e8 && Data->PortAddress != 0x2e8) ||
        (Data->BaudRate != 9600 && Data->BaudRate != 19200 &&
         Data->BaudRate != 38400 && Data->BaudRate != 57600 &&
         Data->BaudRate != 115200))
        return 0;
    memset(&Expected, 0, sizeof(Expected));
    Expected.UsedBiosSettings = 1;
    Expected.DataBits = 8;
    Expected.BaudRate = Data->BaudRate;
    Expected.PortNumber = Data->PortNumber;
    Expected.PortAddress = Data->PortAddress;
    Expected.PciDeviceId = Expected.PciVendorId = 0xffffu;
    return !memcmp(&Expected, Data, sizeof(Expected));
}

static inline int Rc95AuxTokenEqual(const char *Token, size_t Length, const char *Value)
{
    size_t I;
    for (I = 0; I < Length && Value[I]; ++I) {
        char C = Token[I];
        if (C >= 'a' && C <= 'z') C -= 'a' - 'A';
        if (C != Value[I]) return 0;
    }
    return I == Length && !Value[I];
}

/* RC95 EMS policy: only the explicit REDIRECT=COMn switch enables it.
 * Read the actual BIOS serial base from the caller's validated BDA snapshot. */
static inline int Rc95BuildBiosHeadless(const char *Options, const uint8_t Ports[8],
    RC95LDR_NT6_HEADLESS *Data)
{
    uint32_t Port = 0, Baud = 115200, BaudSeen = 0;
    if (!Options || !Ports || !Data) return 0;
    while (*Options) {
        const char *Token;
        size_t Length, I;
        while (*Options == ' ' || *Options == '\t') ++Options;
        if (!*Options) break;
        if (*Options == '/' || *Options == '-') ++Options;
        Token = Options;
        while (*Options && *Options != ' ' && *Options != '\t') ++Options;
        Length = (size_t)(Options - Token);
        if (Length >= 9 && Rc95AuxTokenEqual(Token, 9, "REDIRECT=")) {
            if (Port || Length != 13 || !Rc95AuxTokenEqual(Token + 9, 3, "COM") ||
                Token[12] < '1' || Token[12] > '4') return 0;
            Port = (uint32_t)(Token[12] - '0');
        } else if (Length >= 17 && Rc95AuxTokenEqual(Token, 17, "REDIRECTBAUDRATE=")) {
            if (BaudSeen || Length == 17) return 0;
            BaudSeen = 1;
            Baud = 0;
            for (I = 17; I < Length; ++I) {
                if (Token[I] < '0' || Token[I] > '9' || Baud > 115200u / 10u) return 0;
                Baud = Baud * 10u + (uint32_t)(Token[I] - '0');
            }
        }
    }
    if (!Port) return 0;
    memset(Data, 0, sizeof(*Data));
    Data->UsedBiosSettings = 1;
    Data->DataBits = 8;
    Data->PortNumber = Port;
    Data->BaudRate = Baud;
    Data->PortAddress = Ports[(Port - 1u) * 2u] |
        ((uint32_t)Ports[(Port - 1u) * 2u + 1u] << 8);
    Data->PciDeviceId = Data->PciVendorId = 0xffffu;
    return Rc95HeadlessValid(Data);
}

/* RC95's own xml2sdb writer produces this 12-byte header followed by
 * length-delimited tags. Validate complete nesting and UTF-16 termination
 * before the kernel's SDB reader can interpret any string references.
 * The boot copy is deliberately bounded and is not an authenticity check. */
static inline uint16_t Rc95SdbU16(const uint8_t *P)
{
    return (uint16_t)(P[0] | ((uint16_t)P[1] << 8));
}
static inline uint32_t Rc95SdbU32(const uint8_t *P)
{
    return (uint32_t)P[0] | ((uint32_t)P[1] << 8) |
           ((uint32_t)P[2] << 16) | ((uint32_t)P[3] << 24);
}

static inline int Rc95SdbTag(const uint8_t *Bytes, uint32_t At,
    uint32_t Limit, uint16_t *Tag, uint32_t *Payload, uint32_t *Next)
{
    uint32_t Size, Type;
    static const uint8_t FixedSizes[] = {0, 1, 2, 4, 8, 4};
    if (At > Limit || Limit - At < 2) return 0;
    *Tag = Rc95SdbU16(Bytes + At);
    Type = *Tag >> 12;
    *Payload = At + 2;
    if (Type >= 1 && Type <= 6) Size = FixedSizes[Type - 1];
    else if (Type >= 7 && Type <= 9) {
        if (Limit - *Payload < 4) return 0;
        Size = Rc95SdbU32(Bytes + *Payload);
        *Payload += 4;
    } else return 0;
    if (Size > Limit - *Payload) return 0;
    *Next = *Payload + Size;
    if (Type == 8 && (Size < 2 || (Size & 1) ||
                      Rc95SdbU16(Bytes + *Next - 2))) return 0;
    return 1;
}

static inline int Rc95SdbStringRef(const uint8_t *Bytes, uint32_t Table,
    uint32_t TableEnd, uint32_t Ref)
{
    uint32_t At, Payload, Next, Target;
    uint16_t Tag;
    if (!Table || Ref < 6 || Ref >= TableEnd - Table) return 0;
    Target = Table + Ref;
    for (At = Table + 6; At < TableEnd; At = Next) {
        if (!Rc95SdbTag(Bytes, At, TableEnd, &Tag, &Payload, &Next) ||
            Tag != 0x8801u) return 0;
        if (At == Target) return 1;
        if (At > Target) return 0;
    }
    return 0;
}

static inline int Rc95DriverDatabaseValid(const void *Data, uint32_t Size)
{
    const uint8_t *Bytes = Data;
    uint32_t Limits[17], At, Next, Payload, Table = 0, TableEnd = 0;
    unsigned Pass, Depth;
    uint16_t Tag;
    int Root = 0;
    if (!Bytes || Size <= 12 || Size > RC95LDR_NT6_DRIVER_DB_MAX ||
        memcmp(Bytes + 8, "sdbf", 4) || !Rc95SdbU32(Bytes))
        return 0;
    for (Pass = 0; Pass < 2; ++Pass) {
        Depth = 0;
        Limits[0] = Size;
        At = 12;
        while (At < Size) {
            while (Depth && At == Limits[Depth]) --Depth;
            if (!Rc95SdbTag(Bytes, At, Limits[Depth], &Tag, &Payload, &Next))
                return 0;
            if (!Depth && !Pass) {
                if (Tag == 0x7001u) {
                    if (Root || Payload == Next) return 0;
                    Root = 1;
                } else if (Tag == 0x7801u) {
                    if (Table) return 0;
                    Table = At;
                    TableEnd = Next;
                }
            }
            if (Table && At > Table && At < TableEnd && Tag != 0x8801u)
                return 0;
            if (Pass && (Tag >> 12) == 6 &&
                !Rc95SdbStringRef(Bytes, Table, TableEnd,
                                  Rc95SdbU32(Bytes + Payload))) return 0;
            if ((Tag >> 12) == 7 && Payload != Next) {
                if (Depth == 16) return 0;
                Limits[++Depth] = Next;
                At = Payload;
            } else At = Next;
        }
        while (Depth && At == Limits[Depth]) --Depth;
        if (Depth || !Root) return 0;
    }
    return 1;
}
#endif
