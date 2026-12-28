/*
 * PROJECT:    RC95-OS loader tests
 * LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:    Freestanding C runtime for the EFI smoke build only
 * COPYRIGHT:  Copyright 1997-2028 Republic of CATV 95 <catv95republic@proton.me>
 */

/*
 * The real images get these from libcntpr/cportlib in a ReactOS build. The
 * smoke build links outside that tree, so it supplies the minimal set the
 * loader sources reference. It is never part of a shipped image.
 */
#include <stddef.h>
#include <stdint.h>

void *memset(void *D, int C, size_t N)
{ uint8_t *P = D; while (N--) *P++ = (uint8_t)C; return D; }
void *memcpy(void *D, const void *S, size_t N)
{ uint8_t *P = D; const uint8_t *Q = S; while (N--) *P++ = *Q++; return D; }
void *memmove(void *D, const void *S, size_t N)
{
    uint8_t *P = D; const uint8_t *Q = S;
    if (P == Q || !N) return D;
    if (P < Q) while (N--) *P++ = *Q++;
    else { P += N; Q += N; while (N--) *--P = *--Q; }
    return D;
}
int memcmp(const void *A, const void *B, size_t N)
{
    const uint8_t *P = A, *Q = B;
    while (N--) { if (*P != *Q) return (int)*P - (int)*Q; ++P; ++Q; }
    return 0;
}
void *memchr(const void *S, int C, size_t N)
{ const uint8_t *P = S; while (N--) { if (*P == (uint8_t)C) return (void *)P; ++P; } return NULL; }
size_t strlen(const char *S) { size_t N = 0; while (S[N]) ++N; return N; }
int strcmp(const char *A, const char *B)
{ while (*A && *A == *B) { ++A; ++B; } return (int)(uint8_t)*A - (int)(uint8_t)*B; }
int strncmp(const char *A, const char *B, size_t N)
{
    while (N && *A && *A == *B) { ++A; ++B; --N; }
    return N ? (int)(uint8_t)*A - (int)(uint8_t)*B : 0;
}
char *strchr(const char *S, int C)
{ for (;; ++S) { if (*S == (char)C) return (char *)S; if (!*S) return NULL; } }
int tolower(int C) { return (C >= 'A' && C <= 'Z') ? C + 32 : C; }
int toupper(int C) { return (C >= 'a' && C <= 'z') ? C - 32 : C; }

/* The compiler emits stack probes for frames over a page; UEFI hands the
 * image a large stack, so the probe has nothing to do. */
__asm__(".globl ___chkstk_ms\n___chkstk_ms:\n\tret\n");

/* ---- minimal vsnprintf (the loader uses %s %.Ns %u %d %x %X with widths) -- */
#include <stdarg.h>

static size_t Put(char *B, size_t Cap, size_t N, char C)
{ if (N + 1 < Cap) B[N] = C; return N + 1; }

int __mingw_vsnprintf(char *B, size_t Cap, const char *F, va_list Ap)
{
    size_t N = 0;
    for (; *F; ++F) {
        int Zero = 0, Width = 0, Prec = -1, Long = 0, Upper = 0, Neg = 0;
        char Tmp[24]; unsigned Len = 0;
        unsigned long long V = 0; const char *S; size_t K;
        if (*F != '%') { N = Put(B, Cap, N, *F); continue; }
        ++F;
        if (*F == '0') { Zero = 1; ++F; }
        while (*F >= '0' && *F <= '9') Width = Width * 10 + (*F++ - '0');
        if (*F == '.') { ++F; Prec = 0; while (*F >= '0' && *F <= '9') Prec = Prec * 10 + (*F++ - '0'); }
        while (*F == 'l' || *F == 'h' || *F == 'z') { if (*F == 'l' || *F == 'z') ++Long; ++F; }
        switch (*F) {
        case '%': N = Put(B, Cap, N, '%'); break;
        case 'c': N = Put(B, Cap, N, (char)va_arg(Ap, int)); break;
        case 's':
            S = va_arg(Ap, const char *); if (!S) S = "(null)";
            for (K = 0; S[K] && (Prec < 0 || (int)K < Prec); ++K) ;
            for (; (int)K < Width; ++Width) N = Put(B, Cap, N, ' ');
            { size_t J; for (J = 0; J < K; ++J) N = Put(B, Cap, N, S[J]); }
            break;
        case 'd': case 'i': {
            long long X = Long >= 2 ? va_arg(Ap, long long) : Long ? va_arg(Ap, long) : va_arg(Ap, int);
            if (X < 0) { Neg = 1; V = (unsigned long long)(-(X + 1)) + 1u; } else V = (unsigned long long)X;
            goto Number10; }
        case 'u':
            V = Long >= 2 ? va_arg(Ap, unsigned long long) : Long ? va_arg(Ap, unsigned long) : va_arg(Ap, unsigned);
        Number10:
            do { Tmp[Len++] = (char)('0' + V % 10u); V /= 10u; } while (V);
            goto Emit;
        case 'X': Upper = 1; /* fall through */
        case 'x':
            V = Long >= 2 ? va_arg(Ap, unsigned long long) : Long ? va_arg(Ap, unsigned long) : va_arg(Ap, unsigned);
            do { unsigned D = (unsigned)(V & 15u); Tmp[Len++] = (char)(D < 10 ? '0' + D : (Upper ? 'A' : 'a') + D - 10); V >>= 4; } while (V);
        Emit:
            if (Neg) Tmp[Len++] = '-';
            for (K = Len; (int)K < Width; ++K) N = Put(B, Cap, N, Zero ? '0' : ' ');
            while (Len) N = Put(B, Cap, N, Tmp[--Len]);
            break;
        default: N = Put(B, Cap, N, *F); break;
        }
        if (!*F) break;
    }
    if (Cap) B[N < Cap ? N : Cap - 1u] = 0;
    return (int)N;
}

/* mingw headers declare tolower as a dllimport; there is no msvcrt here. */
#if defined(__i386__)
int (*_imp__tolower)(int) = tolower;    /* i386 mingw prepends an underscore to C symbols */
#else
int (*__imp_tolower)(int) = tolower;
#endif
