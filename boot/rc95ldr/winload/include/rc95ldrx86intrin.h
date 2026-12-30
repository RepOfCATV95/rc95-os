/*
 * PROJECT:    RC95-OS WINLOAD
 * LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:    Freestanding x86 CPU instructions for BIOS and UEFI
 * COPYRIGHT:  Copyright 1997-2028 RC95-OS contributors
 */
#ifndef _RC95LDR_X86_INTRIN_H_
#define _RC95LDR_X86_INTRIN_H_
#include <stdint.h>
#if defined(_MSC_VER) && (defined(_M_IX86) || defined(_M_X64))
#define RC95LDR_BUILD_X86 1
#include <intrin.h>
#include <immintrin.h>
#elif defined(__i386__) || defined(__x86_64__)
#define RC95LDR_BUILD_X86 1
#else
#define RC95LDR_BUILD_X86 0
#endif
#if defined(_MSC_VER) && defined(_M_IX86)
static __inline int Rc95LdrCpuidAvailable(void) {
    unsigned int Changed;
    __asm {
        pushfd
        pop eax
        mov ecx, eax
        xor eax, 0200000h
        push eax
        popfd
        pushfd
        pop eax
        push ecx
        popfd
        xor eax, ecx
        and eax, 0200000h
        mov Changed, eax
    }
    return Changed != 0;
}
#elif defined(_MSC_VER) && defined(_M_X64)
static __inline int Rc95LdrCpuidAvailable(void) { return 1; }
#elif defined(__i386__)
static __inline int Rc95LdrCpuidAvailable(void) {
    unsigned int Original, Changed;
    __asm__ volatile("pushfl; popl %0" : "=r"(Original));
    Changed = Original ^ 0x00200000u;
    __asm__ volatile("pushl %0; popfl" : : "r"(Changed) : "cc");
    __asm__ volatile("pushfl; popl %0" : "=r"(Changed));
    __asm__ volatile("pushl %0; popfl" : : "r"(Original) : "cc");
    return ((Original ^ Changed) & 0x00200000u) != 0;
}
#elif defined(__x86_64__)
static __inline int Rc95LdrCpuidAvailable(void) { return 1; }
#endif
#if defined(_MSC_VER) && (defined(_M_IX86) || defined(_M_X64))
static __inline void Rc95LdrCpuid(uint32_t Leaf, uint32_t Subleaf,
                         uint32_t *A, uint32_t *B, uint32_t *C, uint32_t *D) {
    int R[4];
    __cpuidex(R, (int)Leaf, (int)Subleaf);
    *A=(uint32_t)R[0]; *B=(uint32_t)R[1];
    *C=(uint32_t)R[2]; *D=(uint32_t)R[3];
}
#elif defined(__i386__) || defined(__x86_64__)
static __inline void Rc95LdrCpuid(uint32_t Leaf, uint32_t Subleaf,
                         uint32_t *A, uint32_t *B, uint32_t *C, uint32_t *D) {
#if defined(__i386__) && defined(__PIC__)
    /*
     * EBX is the GOT base in 32-bit PIC code. Exchange it with a compiler-
     * allocated register around CPUID so the instruction's EBX result is
     * captured without violating the platform register convention.
     */
    uint32_t Bx;
    __asm__ volatile(
        "xchgl %%ebx, %1; cpuid; xchgl %%ebx, %1"
        : "=a"(*A), "=&r"(Bx), "=c"(*C), "=d"(*D)
        : "0"(Leaf), "2"(Subleaf));
    *B = Bx;
#else
    __asm__ volatile(
        "cpuid"
        : "=a"(*A), "=b"(*B), "=c"(*C), "=d"(*D)
        : "0"(Leaf), "2"(Subleaf));
#endif
}
#endif

#if RC95LDR_BUILD_X86
static __inline int Rc95LdrCpuidQuery(uint32_t Leaf, uint32_t Subleaf,
    uint32_t *A, uint32_t *B, uint32_t *C, uint32_t *D)
{
    uint32_t Max, X, Y, Z;
    if (!Rc95LdrCpuidAvailable()) return 0;
    Rc95LdrCpuid(Leaf & 0x80000000u, 0, &Max, &X, &Y, &Z);
    if (Max < Leaf) return 0;
    Rc95LdrCpuid(Leaf, Subleaf, A, B, C, D);
    return 1;
}
static __inline uint64_t Rc95LdrReadTsc(void)
{
#if defined(_MSC_VER)
    return __rdtsc();
#else
    uint32_t Low, High;
    __asm__ volatile("rdtsc" : "=a"(Low), "=d"(High));
    return ((uint64_t)High << 32) | Low;
#endif
}
/* Bounded hardware-generated per-boot identifier; old CPUs return absent.
 * This value identifies the boot session and is not used as a security key. */
static __inline int Rc95LdrGenerateBootIdentifier(uint8_t Id[16])
{
    uint32_t A, B, C, D, Word, I, Attempt, J;
    uint8_t Bytes[16];
    if (!Id || !Rc95LdrCpuidQuery(1, 0, &A, &B, &C, &D) || !(C & (1u << 30)))
        return 0;
    for (I = 0; I < 4; ++I) {
        for (Attempt = 0; Attempt < 10; ++Attempt) {
            unsigned char Success;
#if defined(_MSC_VER)
            unsigned int NativeWord;
            Success = (unsigned char)_rdrand32_step(&NativeWord);
            Word = NativeWord;
#else
            __asm__ volatile("rdrand %0; setc %1" : "=r"(Word), "=qm"(Success) :: "cc");
#endif
            if (Success) break;
        }
        if (Attempt == 10) return 0;
        for (J = 0; J < 4; ++J) Bytes[I * 4 + J] = (uint8_t)(Word >> (J * 8));
    }
    Bytes[7] = (uint8_t)((Bytes[7] & 0x0fu) | 0x40u);
    Bytes[8] = (uint8_t)((Bytes[8] & 0x3fu) | 0x80u);
    for (I = 0; I < 16; ++I) Id[I] = Bytes[I];
    return 1;
}
#endif
#endif
