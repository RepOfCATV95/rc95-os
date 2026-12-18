/*
 * PROJECT:    RC95-OS Setup
 * LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:    Bounded parser for the RC95 unattended XML vocabulary
 * COPYRIGHT:  Copyright 1997-2028 Republic of CATV 95 <catv95republic@proton.me>
 */
#include <reactos/rc95unattend.h>
#include <string.h>

typedef struct { const unsigned char *P, *End; } XML_CURSOR;

static int Space(unsigned char C)
{
    return C == ' ' || C == '\t' || C == '\r' || C == '\n';
}

static int Take(XML_CURSOR *C, const char *Text)
{
    size_t N = strlen(Text);
    if ((size_t)(C->End - C->P) < N || memcmp(C->P, Text, N))
        return 0;
    C->P += N;
    return 1;
}

static int Skip(XML_CURSOR *C)
{
    for (;;)
    {
        while (C->P < C->End && Space(*C->P)) ++C->P;
        if (!Take(C, "<!--")) return 1;
        while (!Take(C, "-->"))
        {
            if (C->P == C->End || Take(C, "--")) return 0;
            ++C->P;
        }
    }
}

static int Hex(char C)
{
    if (C >= '0' && C <= '9') return C - '0';
    if (C >= 'a' && C <= 'f') return C - 'a' + 10;
    if (C >= 'A' && C <= 'F') return C - 'A' + 10;
    return -1;
}

static int Number(const char *S, unsigned Base, uint64_t Max, uint64_t *Value)
{
    uint64_t V = 0;
    if (!*S) return 0;
    for (; *S; ++S)
    {
        int D = Hex(*S);
        if (D < 0 || (unsigned)D >= Base || (uint64_t)D > Max ||
            V > (Max - (unsigned)D) / Base) return 0;
        V = V * Base + (unsigned)D;
    }
    *Value = V;
    return 1;
}

static int Guid(const char *S, uint8_t *Value)
{
    unsigned I, J = 0, Nonzero = 0;
    if (strlen(S) != 36) return 0;
    for (I = 0; I < 36;)
    {
        int A, B;
        if (I == 8 || I == 13 || I == 18 || I == 23)
        {
            if (S[I++] != '-') return 0;
            continue;
        }
        A = Hex(S[I++]); B = Hex(S[I++]);
        if (A < 0 || B < 0) return 0;
        Value[J] = (uint8_t)(A * 16 + B);
        Nonzero |= Value[J++];
    }
    return J == 16 && Nonzero;
}

/* No processing instructions, DTD, external entities, CDATA, attributes on
 * leaves, mixed content or duplicate keys. The namespace/version is exact.
 * Values currently use printable ASCII; the UTF-8 declaration and BOM are
 * supported. Decode predefined XML entities, never expand arbitrary entities. */
static int Value(XML_CURSOR *C, char *Text, size_t Capacity)
{
    size_t N = 0;
    while (C->P < C->End && *C->P != '<')
    {
        unsigned char B;
        if ((size_t)(C->End - C->P) >= 3 && !memcmp(C->P, "]]>", 3)) return 0;
        B = *C->P++;
        if (B == '&')
        {
            if (Take(C, "amp;")) B = '&';
            else if (Take(C, "lt;")) B = '<';
            else if (Take(C, "gt;")) B = '>';
            else if (Take(C, "quot;")) B = '"';
            else if (Take(C, "apos;")) B = '\'';
            else return 0;
        }
        if (B < 32 || B > 126 || N + 1 >= Capacity) return 0;
        Text[N++] = (char)B;
    }
    Text[N] = 0;
    return C->P < C->End;
}

static int Copy(char *Dest, size_t Size, const char *Src)
{
    size_t N = strlen(Src);
    if (N >= Size) return 0;
    memcpy(Dest, Src, N + 1);
    return 1;
}

static int Directory(const char *S)
{
    size_t N = strlen(S), I;
    if (!N || N > 8) return 0;
    for (I = 0; I < N; ++I)
        if (!((S[I] >= 'A' && S[I] <= 'Z') ||
              (S[I] >= 'a' && S[I] <= 'z') ||
              (S[I] >= '0' && S[I] <= '9') || S[I] == '_'))
            return 0;
    return 1;
}

enum { Enabled, Locale, Image, Style, Signature, DiskId, PartId, Offset,
       Length, Format, Fs, InstallDir, Owner, Org, Computer, Zone, Daylight,
       Rapps, InstallType, Bpp, Xres, Yres, Refresh, Theme, FieldCount };
static const char *const Fields[] = {
    "Enabled", "LocaleID", "ImageIndex", "DiskStyle", "MbrSignature",
    "DiskGuid", "PartitionGuid", "PartitionOffset", "PartitionLength",
    "FormatPartition", "FileSystem", "InstallationDirectory", "FullName",
    "OrgName", "ComputerName", "TimeZoneIndex", "DisableAutoDaylightTimeSet",
    "RappsDownload", "InstallationType", "BitsPerPel", "XResolution",
    "YResolution", "VRefresh", "ThemeFile"
};
#define BIT(F) ((uint32_t)1 << (F))
#define N32(Field, Base, Max) do { if (!Number(V, Base, Max, &N)) return 0; A.Field = (uint32_t)N; } while (0)
#define STR(Field) do { if (!Copy(A.Field, sizeof(A.Field), V)) return 0; } while (0)

int Rc95ParseAnswer(const void *Data, size_t Size, RC95_ANSWER *Answer)
{
    XML_CURSOR C;
    RC95_ANSWER A;
    uint32_t Seen = 0;
    if (!Data || !Answer || !Size || Size > RC95_ANSWER_MAX_BYTES) return 0;
    memset(&A, 0, sizeof(A));
    A.LocaleID = 0x409;
    A.ImageIndex = 1;
    memcpy(A.InstallationDirectory, "WINNT", 6);
    C.P = (const unsigned char *)Data; C.End = C.P + Size;
    Take(&C, "\xef\xbb\xbf");
    Take(&C, "<?xml version=\"1.0\" encoding=\"utf-8\"?>");
    if (!Skip(&C) || !Take(&C, "<unattend xmlns=\"" RC95_ANSWER_NAMESPACE "\">"))
        return 0;

    for (;;)
    {
        char V[1024], Name[64];
        size_t I = 0;
        unsigned F;
        uint64_t N;
        if (!Skip(&C)) return 0;
        if (Take(&C, "</unattend>")) break;
        if (!Take(&C, "<")) return 0;
        while (C.P < C.End && ((*C.P >= 'A' && *C.P <= 'Z') ||
                              (*C.P >= 'a' && *C.P <= 'z')))
        {
            if (I + 1 >= sizeof(Name)) return 0;
            Name[I++] = (char)*C.P++;
        }
        Name[I] = 0;
        for (F = 0; F < FieldCount && strcmp(Name, Fields[F]); ++F) {}
        if (F == FieldCount || (Seen & BIT(F)) || !Take(&C, ">") ||
            !Value(&C, V, sizeof(V)) || !Take(&C, "</") ||
            !Take(&C, Name) || !Take(&C, ">")) return 0;
        Seen |= BIT(F);
        switch (F)
        {
            case Enabled: N32(Enabled, 10, 1); break;
            case Locale:
                if (strlen(V) != 8) return 0;
                N32(LocaleID, 16, 0xfffff); if (!A.LocaleID) return 0; break;
            case Image: N32(ImageIndex, 10, UINT32_MAX); if (!A.ImageIndex) return 0; break;
            case Style:
                if (!strcmp(V, "MBR")) A.DiskStyle = 1;
                else if (!strcmp(V, "GPT")) A.DiskStyle = 2;
                else return 0;
                break;
            case Signature:
                if (strlen(V) != 8) return 0;
                N32(MbrSignature, 16, UINT32_MAX); if (!A.MbrSignature) return 0; break;
            case DiskId: if (!Guid(V, A.DiskGuid)) return 0; break;
            case PartId: if (!Guid(V, A.PartitionGuid)) return 0; break;
            case Offset: if (!Number(V, 10, INT64_MAX, &A.PartitionOffset) || !A.PartitionOffset) return 0; break;
            case Length: if (!Number(V, 10, INT64_MAX, &A.PartitionLength) || !A.PartitionLength) return 0; break;
            case Format: N32(FormatPartition, 10, 1); break;
            case Fs:
                A.HasFileSystem = 1;
                if (!strcmp(V, "FAT")) A.FileSystem = 0;
                else if (!strcmp(V, "BTRFS")) A.FileSystem = 1;
                else if (!strcmp(V, "NTFS")) A.FileSystem = 2;
                else return 0;
                break;
            case InstallDir: if (!Directory(V)) return 0; STR(InstallationDirectory); break;
            case Owner: STR(FullName); break;
            case Org: STR(OrgName); break;
            case Computer:
                if (!*V || V[0] == '-' || V[strlen(V) - 1] == '-') return 0;
                for (I = 0; V[I]; ++I)
                    if (!((V[I] >= 'A' && V[I] <= 'Z') ||
                          (V[I] >= 'a' && V[I] <= 'z') ||
                          (V[I] >= '0' && V[I] <= '9') || V[I] == '-')) return 0;
                STR(ComputerName); break;
            case Zone: N32(TimeZoneIndex, 10, UINT32_MAX); A.HasTimeZone = 1; break;
            case Daylight: N32(DisableAutoDaylightTimeSet, 10, 1); break;
            case Rapps: N32(RappsDownload, 10, 1); break;
            case InstallType: N32(InstallationType, 10, 2); A.HasInstallationType = 1; break;
            case Bpp: N32(BitsPerPel, 10, 64); break;
            case Xres: N32(XResolution, 10, 16384); break;
            case Yres: N32(YResolution, 10, 16384); break;
            case Refresh: N32(VRefresh, 10, 1000); break;
            case Theme:
                if (!*V || strstr(V, "..") || V[0] == '\\') return 0;
                for (I = 0; V[I]; ++I)
                    if (!((V[I] >= 'A' && V[I] <= 'Z') ||
                          (V[I] >= 'a' && V[I] <= 'z') ||
                          (V[I] >= '0' && V[I] <= '9') || V[I] == '_' ||
                          V[I] == '-' || V[I] == ' ' || V[I] == '.' || V[I] == '\\'))
                        return 0;
                if (I < 9 || strcmp(V + I - 9, ".msstyles")) return 0;
                STR(ThemeFile); break;
        }
    }
    if (!Skip(&C) || C.P != C.End || !(Seen & BIT(Enabled))) return 0;
    if (A.Enabled)
    {
        uint32_t Required = BIT(Style) | BIT(Offset) | BIT(Length);
        if ((Seen & Required) != Required || A.PartitionOffset > INT64_MAX - A.PartitionLength)
            return 0;
        if (A.DiskStyle == 1)
        {
            if (!(Seen & BIT(Signature)) || (Seen & (BIT(DiskId) | BIT(PartId)))) return 0;
        }
        else if ((Seen & (BIT(DiskId) | BIT(PartId))) != (BIT(DiskId) | BIT(PartId)) ||
                 (Seen & BIT(Signature))) return 0;
        if (A.FormatPartition && !(Seen & BIT(Fs))) return 0;
    }
    *Answer = A;
    return 1;
}
