/*
 * PROJECT:    RC95-OS WOW64 runtime
 * LICENSE:    GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:    Private AMD64 compatibility-mode gate encoder
 * COPYRIGHT:  Copyright 1997-2029 Republic of CATV 95 <catv95republic@proton.me>
 */
#ifndef RC95_WOW64_GATE_H
#define RC95_WOW64_GATE_H
#include <stdint.h>
#include <stddef.h>
#include <reactos/rc95wow64.h>

/* Architectural instruction encodings, not a Windows WOW64 binary ABI.
 * Requires the RC95 user GDT selectors and flat 32-bit data segments. */
#define WOW_GATE_RETURN32 128u
#define WOW_GATE_RETURN64 160u
#define WOW_GATE_SERVICE32 224u
#define WOW_GATE_SERVICE64 256u
#define WOW_GATE_RESUME32 384u
#define WOW_GATE_APC32 416u
#define WOW_GATE_SEH32 512u
#define WOW_GATE_ENTRY32 608u
#define WOW_GATE_FLS32 640u
#define WOW_GATE_SIZE 736u
#define WOW_GATE_CODE_SIZE 8192u /* two RX pages; state is separate RW storage */
#define WOW_GATE_HOST_SP 0u
#define WOW_GATE_GUEST_SP 8u
#define WOW_GATE_HOST_FX 16u
#define WOW_GATE_GUEST_FX 528u
#define WOW_GATE_SAVED_FS 1040u
#define WOW_GATE_ENTRY_TARGET 1044u

RC95_WOW64_INLINE void WowGateByte(uint8_t **p, unsigned v) { *(*p)++ = (uint8_t)v; }
RC95_WOW64_INLINE void WowGateU32(uint8_t **p, uint32_t v)
{
    unsigned i;
    for (i = 0; i != 4; ++i) WowGateByte(p, v >> (8 * i));
}
RC95_WOW64_INLINE void WowGateRip(uint8_t **p, uint8_t *code, uint32_t base, uint32_t target)
{
    uint32_t next = base + (uint32_t)(*p - code) + 4;
    WowGateU32(p, target - next);
}
RC95_WOW64_INLINE void WowGateFar32(uint8_t **p, uint32_t target)
{
    WowGateByte(p, 0xea); WowGateU32(p, target);
    WowGateByte(p, 0x33); WowGateByte(p, 0);
}
RC95_WOW64_INLINE void WowGateFar64(uint8_t **p, uint32_t target)
{
    WowGateByte(p, 0x6a); WowGateByte(p, 0x23);
    WowGateByte(p, 0x68); WowGateU32(p, target);
    WowGateByte(p, 0x48); WowGateByte(p, 0xcb);
}
RC95_WOW64_INLINE void WowGateFx(uint8_t **p, uint8_t *code, uint32_t base,
                            uint32_t address, int restore)
{
    WowGateByte(p, 0x48); WowGateByte(p, 0x0f); WowGateByte(p, 0xae);
    WowGateByte(p, restore ? 0x0d : 0x05);
    WowGateRip(p, code, base, address);
}
RC95_WOW64_INLINE void WowGateStack(uint8_t **p, uint8_t *code, uint32_t base,
                               uint32_t address, int host, int restore)
{
    if (host) WowGateByte(p, 0x48);
    WowGateByte(p, restore ? 0x8b : 0x89); WowGateByte(p, 0x25);
    WowGateRip(p, code, base, address);
}
/* Indirect x86 entry for repeated TLS callbacks and the executable entry.
 * RW target is written by the provider, while the gate itself stays RX. */
RC95_WOW64_INLINE void WowGateEntry32(uint8_t *code, uint32_t target_slot)
{
    uint8_t *p = code;
    WowGateByte(&p, 0xff); WowGateByte(&p, 0x25);
    WowGateU32(&p, target_slot);
}
RC95_WOW64_INLINE void WowGateBuild(uint8_t *code, uint32_t base, uint32_t state,
                               uint32_t stack, uint32_t entry, uint64_t dispatch,
                               int bind_fs)
{
    uint8_t *p = code;
    unsigned i;
    for (i = 0; i < WOW_GATE_SIZE; ++i) code[i] = 0xcc;
    /* Save Windows x64 nonvolatile GPRs and floating point state. */
    WowGateByte(&p, 0x53); WowGateByte(&p, 0x55);
    WowGateByte(&p, 0x56); WowGateByte(&p, 0x57);
    for (i = 0; i != 4; ++i) { WowGateByte(&p, 0x41); WowGateByte(&p, 0x54 + i); }
    WowGateStack(&p, code, base, state + WOW_GATE_HOST_SP, 1, 0);
    WowGateFx(&p, code, base, state + WOW_GATE_HOST_FX, 0);
    WowGateByte(&p, 0xb8); WowGateU32(&p, 0x2b);
    WowGateByte(&p, 0x8e); WowGateByte(&p, 0xd8); /* DS */
    WowGateByte(&p, 0x8e); WowGateByte(&p, 0xc0); /* ES */
    if (bind_fs)
    {
        /* Save the native FS selector, then load the RC95 guest TEB selector. */
        WowGateByte(&p, 0x8c); WowGateByte(&p, 0x25);
        WowGateRip(&p, code, base, state + WOW_GATE_SAVED_FS);
        WowGateByte(&p, 0xb8); WowGateU32(&p, 0x53);
        WowGateByte(&p, 0x8e); WowGateByte(&p, 0xe0);
    }
    WowGateByte(&p, 0xbc); WowGateU32(&p, stack);
    WowGateFar64(&p, entry);

    p = code + WOW_GATE_RETURN32;
    WowGateFar32(&p, base + WOW_GATE_RETURN64);
    p = code + WOW_GATE_RETURN64;
    WowGateStack(&p, code, base, state + WOW_GATE_HOST_SP, 1, 1);
    WowGateFx(&p, code, base, state + WOW_GATE_HOST_FX, 1);
    if (bind_fs)
    {
        WowGateByte(&p, 0x8e); WowGateByte(&p, 0x25);
        WowGateRip(&p, code, base, state + WOW_GATE_SAVED_FS);
    }
    for (i = 4; i != 0; --i) { WowGateByte(&p, 0x41); WowGateByte(&p, 0x5b + i); }
    WowGateByte(&p, 0x5f); WowGateByte(&p, 0x5e);
    WowGateByte(&p, 0x5d); WowGateByte(&p, 0x5b);
    WowGateByte(&p, 0xfc); WowGateByte(&p, 0xc3);

    p = code + WOW_GATE_SERVICE32;
    WowGateFar32(&p, base + WOW_GATE_SERVICE64);
    p = code + WOW_GATE_SERVICE64;
    WowGateStack(&p, code, base, state + WOW_GATE_GUEST_SP, 0, 0);
    WowGateFx(&p, code, base, state + WOW_GATE_GUEST_FX, 0);
    WowGateStack(&p, code, base, state + WOW_GATE_HOST_SP, 1, 1);
    WowGateFx(&p, code, base, state + WOW_GATE_HOST_FX, 1);
    WowGateByte(&p, 0xfc);
    /* cdecl guest arguments at ESP+4,+8,+12 -> Windows x64 RCX,RDX,R8. */
    WowGateByte(&p, 0x44); WowGateByte(&p, 0x8b); WowGateByte(&p, 0x15);
    WowGateRip(&p, code, base, state + WOW_GATE_GUEST_SP);
    WowGateByte(&p, 0x41); WowGateByte(&p, 0x8b); WowGateByte(&p, 0x4a); WowGateByte(&p, 4);
    WowGateByte(&p, 0x41); WowGateByte(&p, 0x8b); WowGateByte(&p, 0x52); WowGateByte(&p, 8);
    WowGateByte(&p, 0x45); WowGateByte(&p, 0x8b); WowGateByte(&p, 0x42); WowGateByte(&p, 12);
    WowGateByte(&p, 0x48); WowGateByte(&p, 0x83); WowGateByte(&p, 0xec); WowGateByte(&p, 40);
    WowGateByte(&p, 0x48); WowGateByte(&p, 0xb8);
    WowGateU32(&p, (uint32_t)dispatch); WowGateU32(&p, (uint32_t)(dispatch >> 32));
    WowGateByte(&p, 0xff); WowGateByte(&p, 0xd0);
    WowGateByte(&p, 0x48); WowGateByte(&p, 0x83); WowGateByte(&p, 0xc4); WowGateByte(&p, 40);
    WowGateFx(&p, code, base, state + WOW_GATE_GUEST_FX, 1);
    WowGateStack(&p, code, base, state + WOW_GATE_GUEST_SP, 0, 1);
    WowGateFar64(&p, base + WOW_GATE_RESUME32);
    p = code + WOW_GATE_RESUME32;
    WowGateByte(&p, 0xc3);
}
#endif
