/*
 * PROJECT:    RC95-OS WOW64 runtime
 * LICENSE:    GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:    Fixed-capacity guest-owned process heap
 * COPYRIGHT:  Copyright 1997-2029 Republic of CATV 95 <catv95republic@proton.me>
 */
#ifndef RC95_WOW64_HEAP_H
#define RC95_WOW64_HEAP_H
#include <reactos/rc95wow64.h>
#include <string.h>

#define WOW_HEAP_MAGIC 0x48353952u
#define WOW_HEAP_ALIGN 16u
typedef struct { uint32_t Magic, Capacity, Reserved[2]; } WOW_HEAP;
typedef struct { uint32_t Size, Requested, Used, Reserved; } WOW_HEAP_BLOCK;

RC95_WOW64_INLINE WOW_HEAP_BLOCK *WowHeapBlock(void *heap, uint32_t offset)
{
    return (WOW_HEAP_BLOCK *)((uint8_t *)heap + offset);
}
RC95_WOW64_INLINE int WowHeapInit(void *heap, uint32_t capacity)
{
    WOW_HEAP *h = heap;
    WOW_HEAP_BLOCK *b;
    if (!heap || (capacity & 15) || capacity < sizeof(*h) + sizeof(*b) + 16) return 0;
    memset(heap, 0, capacity);
    h->Magic = WOW_HEAP_MAGIC;
    h->Capacity = capacity;
    b = WowHeapBlock(heap, sizeof(*h));
    b->Size = capacity - sizeof(*h);
    return 1;
}
RC95_WOW64_INLINE int WowHeapValidate(void *heap, uint32_t capacity)
{
    WOW_HEAP *h = heap;
    uint32_t offset = sizeof(*h);
    if (!heap || capacity < sizeof(*h) || h->Magic != WOW_HEAP_MAGIC ||
        h->Capacity != capacity || h->Reserved[0] || h->Reserved[1]) return 0;
    while (offset < capacity)
    {
        WOW_HEAP_BLOCK *b;
        if (capacity - offset < sizeof(*b)) return 0;
        b = WowHeapBlock(heap, offset);
        if (b->Size < sizeof(*b) + 16 || (b->Size & 15) || b->Size > capacity - offset ||
            b->Used > 1 || b->Reserved || b->Requested > b->Size - sizeof(*b) ||
            (!b->Used && b->Requested)) return 0;
        offset += b->Size;
    }
    return offset == capacity;
}
RC95_WOW64_INLINE uint32_t WowHeapFind(void *heap, uint32_t capacity, uint32_t pointer)
{
    uint32_t offset;
    if (!WowHeapValidate(heap, capacity)) return 0;
    for (offset = sizeof(WOW_HEAP); offset < capacity; offset += WowHeapBlock(heap, offset)->Size)
        if (offset + sizeof(WOW_HEAP_BLOCK) == pointer && WowHeapBlock(heap, offset)->Used)
            return offset;
    return 0;
}
RC95_WOW64_INLINE uint32_t WowHeapNeed(uint32_t requested)
{
    if (requested > UINT32_MAX - 31u) return 0;
    return (((requested ? requested : 1u) + 15u) & ~15u) + sizeof(WOW_HEAP_BLOCK);
}
RC95_WOW64_INLINE void WowHeapSplit(void *heap, uint32_t offset, uint32_t need)
{
    WOW_HEAP_BLOCK *b = WowHeapBlock(heap, offset);
    if (b->Size - need >= sizeof(*b) + 16)
    {
        WOW_HEAP_BLOCK *tail = WowHeapBlock(heap, offset + need);
        tail->Size = b->Size - need;
        tail->Used = tail->Requested = tail->Reserved = 0;
        b->Size = need;
    }
}
RC95_WOW64_INLINE void WowHeapCoalesce(void *heap, uint32_t capacity)
{
    uint32_t offset = sizeof(WOW_HEAP);
    while (offset < capacity)
    {
        WOW_HEAP_BLOCK *b = WowHeapBlock(heap, offset);
        if (!b->Used && offset + b->Size < capacity)
        {
            WOW_HEAP_BLOCK *next = WowHeapBlock(heap, offset + b->Size);
            if (!next->Used) { b->Size += next->Size; continue; }
        }
        offset += b->Size;
    }
}
RC95_WOW64_INLINE uint32_t WowHeapAlloc(void *heap, uint32_t capacity, uint32_t size, uint32_t flags)
{
    uint32_t offset, need = WowHeapNeed(size);
    if (!need || flags & ~RC95_WOW64_HEAP_ZERO_MEMORY || !WowHeapValidate(heap, capacity)) return 0;
    for (offset = sizeof(WOW_HEAP); offset < capacity; offset += WowHeapBlock(heap, offset)->Size)
    {
        WOW_HEAP_BLOCK *b = WowHeapBlock(heap, offset);
        if (!b->Used && b->Size >= need)
        {
            WowHeapSplit(heap, offset, need);
            b->Used = 1; b->Requested = size;
            if (flags & RC95_WOW64_HEAP_ZERO_MEMORY)
                memset((uint8_t *)heap + offset + sizeof(*b), 0, size);
            return offset + sizeof(*b);
        }
    }
    return 0;
}
RC95_WOW64_INLINE int WowHeapFree(void *heap, uint32_t capacity, uint32_t pointer)
{
    uint32_t offset = WowHeapFind(heap, capacity, pointer);
    WOW_HEAP_BLOCK *b;
    if (!offset) return 0;
    b = WowHeapBlock(heap, offset);
    b->Used = b->Requested = 0;
    WowHeapCoalesce(heap, capacity);
    return 1;
}
RC95_WOW64_INLINE uint32_t WowHeapRealloc(void *heap, uint32_t capacity, uint32_t pointer,
                                         uint32_t size, uint32_t flags)
{
    uint32_t offset = WowHeapFind(heap, capacity, pointer), need = WowHeapNeed(size), old, moved;
    WOW_HEAP_BLOCK *b;
    if (!offset || !need || flags & ~(RC95_WOW64_HEAP_ZERO_MEMORY | RC95_WOW64_HEAP_IN_PLACE_ONLY)) return 0;
    b = WowHeapBlock(heap, offset);
    old = b->Requested;
    if (b->Size < need && offset + b->Size < capacity)
    {
        WOW_HEAP_BLOCK *next = WowHeapBlock(heap, offset + b->Size);
        if (!next->Used && b->Size + next->Size >= need) b->Size += next->Size;
    }
    if (b->Size >= need)
    {
        WowHeapSplit(heap, offset, need);
        WowHeapCoalesce(heap, capacity);
        b->Requested = size;
        if (size > old && (flags & RC95_WOW64_HEAP_ZERO_MEMORY))
            memset((uint8_t *)heap + pointer + old, 0, size - old);
        return pointer;
    }
    if (flags & RC95_WOW64_HEAP_IN_PLACE_ONLY) return 0;
    moved = WowHeapAlloc(heap, capacity, size, flags);
    if (!moved) return 0;
    memcpy((uint8_t *)heap + moved, (uint8_t *)heap + pointer, old < size ? old : size);
    WowHeapFree(heap, capacity, pointer);
    return moved;
}
#endif
