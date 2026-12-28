/*
 * PROJECT:    RC95-OS libwim
 * LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:    XPRESS-Huffman one-shot encoder and decoder.
 * COPYRIGHT:  Copyright 1997-2028 Republic of CATV 95
 *
 * Written from the MS-XCA format description. See xpress_huff.h for the
 * stream layout. The decoder models the format's bit reader exactly: it keeps
 * a 32-bit window, refills one 16-bit word whenever fewer than 16 bits remain
 * after a Skip, and reads match-length extension bytes from the byte position
 * that follows the words loaded so far. The encoder reproduces that word and
 * byte placement by reserving each 16-bit word's slot when the decoder would
 * load it and filling the slot's bits afterwards.
 */
#include <string.h>
#include <libwim/xpress_huff.h>

#define XH_FAST_BITS 10u

/* ------------------------------------------------------------------ */
/* Canonical code table (decoder)                                      */
/* ------------------------------------------------------------------ */

typedef struct _XH_DECODE_TABLE {
    uint32_t FirstCode[XPRESS_HUFF_MAX_CODE_BITS + 1];
    uint16_t FirstIndex[XPRESS_HUFF_MAX_CODE_BITS + 1];
    uint16_t Count[XPRESS_HUFF_MAX_CODE_BITS + 1];
    uint16_t Sorted[XPRESS_HUFF_SYMBOL_COUNT];
    uint16_t Fast[1u << XH_FAST_BITS]; /* (symbol << 4) | length, 0 = miss */
} XH_DECODE_TABLE;

/*
 * Lengths holds one 4-bit length per symbol (512 entries). Returns 0 unless
 * the lengths describe a complete, non-oversubscribed canonical code.
 */
static int
XhBuildDecodeTable(XH_DECODE_TABLE *T, const uint8_t *Lengths)
{
    uint16_t Counts[XPRESS_HUFF_MAX_CODE_BITS + 1];
    uint16_t Next[XPRESS_HUFF_MAX_CODE_BITS + 1];
    uint32_t Code = 0;
    uint16_t Offset = 0;
    unsigned S, L;

    memset(T, 0, sizeof(*T));
    memset(Counts, 0, sizeof(Counts));
    for (S = 0; S < XPRESS_HUFF_SYMBOL_COUNT; ++S)
        ++Counts[Lengths[S]];
    Counts[0] = 0;

    for (L = 1; L <= XPRESS_HUFF_MAX_CODE_BITS; ++L) {
        T->FirstCode[L] = Code;
        T->FirstIndex[L] = Offset;
        T->Count[L] = Counts[L];
        if (Code + Counts[L] > (1u << L))
            return 0;                       /* oversubscribed */
        Code = (Code + Counts[L]) << 1;
        Offset = (uint16_t)(Offset + Counts[L]);
    }
    if (Code != (1u << (XPRESS_HUFF_MAX_CODE_BITS + 1)))
        return 0;                           /* incomplete */

    memcpy(Next, T->FirstIndex, sizeof(Next));
    for (S = 0; S < XPRESS_HUFF_SYMBOL_COUNT; ++S) {
        L = Lengths[S];
        if (L == 0)
            continue;
        {
            unsigned Rank = Next[L]++ - T->FirstIndex[L];
            T->Sorted[T->FirstIndex[L] + Rank] = (uint16_t)S;
            if (L <= XH_FAST_BITS) {
                uint32_t C = T->FirstCode[L] + Rank;
                uint32_t Base = C << (XH_FAST_BITS - L);
                uint32_t N = 1u << (XH_FAST_BITS - L), K;
                for (K = 0; K < N; ++K)
                    T->Fast[Base + K] = (uint16_t)((S << 4) | L);
            }
        }
    }
    return 1;
}

static void
XhExpandLengths(const uint8_t *Packed, uint8_t *Lengths)
{
    unsigned I;
    for (I = 0; I < XPRESS_HUFF_TABLE_SIZE; ++I) {
        Lengths[2 * I] = Packed[I] & 0x0f;
        Lengths[2 * I + 1] = Packed[I] >> 4;
    }
}

/* ------------------------------------------------------------------ */
/* Decoder                                                             */
/* ------------------------------------------------------------------ */

typedef struct _XH_READER {
    const uint8_t *In;
    size_t Size;
    size_t Pos;       /* next unread byte: words and extension bytes */
    uint32_t Buf;     /* MSB-aligned bit window */
    unsigned Cnt;     /* valid bits in Buf, >= 16 between operations */
    uint64_t Consumed;/* bits consumed since the block's first word */
    uint64_t PhysBits;/* bits really present in loaded words */
} XH_READER;

static int
XhInitReader(XH_READER *R, const uint8_t *In, size_t Size, size_t Pos)
{
    if (Pos > Size || Size - Pos < 2)
        return 0;
    R->In = In;
    R->Size = Size;
    R->Buf = (uint32_t)(In[Pos] | (In[Pos + 1] << 8)) << 16;
    R->Cnt = 32;
    R->Pos = Pos + 2;
    R->Consumed = 0;
    R->PhysBits = 16;
    if (Size - R->Pos >= 2) {
        R->Buf |= (uint32_t)(In[R->Pos] | (In[R->Pos + 1] << 8));
        R->Pos += 2;
        R->PhysBits += 16;
    }
    return 1;
}

/*
 * Drop N (<= 15) bits and refill one word if fewer than 16 remain. A missing
 * trailing prefetch word is tolerated (some encoders omit it); the shortfall
 * is checked against the bits actually consumed when the block finishes, and
 * any extension-byte read at the exhausted position fails by itself.
 */
static void
XhSkip(XH_READER *R, unsigned N)
{
    R->Buf <<= N;
    R->Cnt -= N;
    R->Consumed += N;
    if (R->Cnt < 16) {
        if (R->Size - R->Pos >= 2) {
            uint32_t W = (uint32_t)(R->In[R->Pos] | (R->In[R->Pos + 1] << 8));
            R->Buf |= W << (16 - R->Cnt);
            R->Pos += 2;
            R->PhysBits += 16;
        }
        R->Cnt += 16;
    }
}

static int
XhDecodeSymbol(const XH_DECODE_TABLE *T, XH_READER *R, unsigned *Symbol)
{
    uint32_t Look = R->Buf >> 17;               /* top 15 bits */
    uint16_t E = T->Fast[Look >> (15 - XH_FAST_BITS)];
    unsigned L;

    if (E) {
        *Symbol = E >> 4;
        XhSkip(R, E & 15);
        return 1;
    }
    for (L = XH_FAST_BITS + 1; L <= XPRESS_HUFF_MAX_CODE_BITS; ++L) {
        uint32_t Code = Look >> (15 - L);
        uint32_t First = T->FirstCode[L];
        if (Code >= First && Code - First < T->Count[L]) {
            *Symbol = T->Sorted[T->FirstIndex[L] + (Code - First)];
            XhSkip(R, L);
            return 1;
        }
    }
    return 0;
}

static int
XhReadExtension(XH_READER *R, uint64_t *Value)
{
    uint64_t V;
    if (R->Pos >= R->Size)
        return 0;
    V = R->In[R->Pos++];
    if (V == 255) {
        if (R->Size - R->Pos < 2)
            return 0;
        V = (uint64_t)(R->In[R->Pos] | (R->In[R->Pos + 1] << 8));
        R->Pos += 2;
        if (V == 0) {
            if (R->Size - R->Pos < 4)
                return 0;
            V = (uint64_t)R->In[R->Pos] | ((uint64_t)R->In[R->Pos + 1] << 8) |
                ((uint64_t)R->In[R->Pos + 2] << 16) |
                ((uint64_t)R->In[R->Pos + 3] << 24);
            R->Pos += 4;
        }
        if (V < 15)
            return 0;
        *Value = V;           /* absolute (length - 3) */
    } else {
        *Value = V + 15;
    }
    return 1;
}

static XPRESS_HUFF_STATUS
XhDecompress(const uint8_t *Input, size_t InputSize, size_t *InputUsed,
             uint8_t *Output, size_t OutputSize, int SingleTable)
{
    XH_DECODE_TABLE Table;
    uint8_t Lengths[XPRESS_HUFF_SYMBOL_COUNT];
    size_t InPos = 0, OutPos = 0;

    if (InputUsed == NULL)
        return XPRESS_HUFF_INVALID_ARGUMENT;
    *InputUsed = 0;
    if ((InputSize != 0 && Input == NULL) ||
        (OutputSize != 0 && Output == NULL))
        return XPRESS_HUFF_INVALID_ARGUMENT;
    if (OutputSize == 0)
        return XPRESS_HUFF_OK;

    while (OutPos < OutputSize) {
        XH_READER R;
        size_t BlockEnd = OutPos + (!SingleTable && (OutputSize - OutPos) > XPRESS_HUFF_BLOCK_SIZE
                                    ? XPRESS_HUFF_BLOCK_SIZE
                                    : (OutputSize - OutPos));

        if (InputSize - InPos < XPRESS_HUFF_TABLE_SIZE)
            return XPRESS_HUFF_CORRUPT_DATA;
        XhExpandLengths(Input + InPos, Lengths);
        if (!XhBuildDecodeTable(&Table, Lengths))
            return XPRESS_HUFF_CORRUPT_DATA;
        if (!XhInitReader(&R, Input, InputSize, InPos + XPRESS_HUFF_TABLE_SIZE))
            return XPRESS_HUFF_CORRUPT_DATA;

        while (OutPos < BlockEnd) {
            unsigned Sym, OffBits;
            uint64_t Len;
            size_t Off;

            if (!XhDecodeSymbol(&Table, &R, &Sym))
                return XPRESS_HUFF_CORRUPT_DATA;
            if (Sym < 256) {
                Output[OutPos++] = (uint8_t)Sym;
                continue;
            }
            Sym -= 256;
            OffBits = Sym >> 4;
            Len = Sym & 15;
            if (Len == 15 && !XhReadExtension(&R, &Len))
                return XPRESS_HUFF_CORRUPT_DATA;
            Len += XPRESS_HUFF_MIN_MATCH;

            if (OffBits) {
                Off = (size_t)(R.Buf >> (32 - OffBits)) + ((size_t)1 << OffBits);
                XhSkip(&R, OffBits);
            } else {
                Off = 1;
            }
            if (Off > OutPos || Len > (uint64_t)(BlockEnd - OutPos))
                return XPRESS_HUFF_CORRUPT_DATA;
            {
                size_t N = (size_t)Len;
                uint8_t *Dst = Output + OutPos;
                const uint8_t *Src = Dst - Off;
                while (N--)
                    *Dst++ = *Src++;
                OutPos += (size_t)Len;
            }
        }
        if (R.Consumed > R.PhysBits)
            return XPRESS_HUFF_CORRUPT_DATA;   /* read bits that never existed */
        InPos = R.Pos;
    }
    *InputUsed = InPos;
    return XPRESS_HUFF_OK;
}

XPRESS_HUFF_STATUS
XpressHuffDecompress(const uint8_t *Input, size_t InputSize, size_t *InputUsed,
                     uint8_t *Output, size_t OutputSize)
{
    return XhDecompress(Input, InputSize, InputUsed, Output, OutputSize, 0);
}

XPRESS_HUFF_STATUS
XpressHuffDecompressWimChunk(const uint8_t *Input, size_t InputSize,
                             size_t *InputUsed, uint8_t *Output,
                             size_t OutputSize)
{
    return XhDecompress(Input, InputSize, InputUsed, Output, OutputSize, 1);
}

/* ------------------------------------------------------------------ */
/* Huffman code construction (encoder)                                 */
/* ------------------------------------------------------------------ */

typedef struct _XH_SYMKEY {
    uint32_t Freq;
    uint16_t Sym;
} XH_SYMKEY;

static void
XhSortKeys(XH_SYMKEY *K, unsigned N)
{
    /* Shell sort ascending by (Freq, Sym); N <= 512. */
    unsigned Gap, I, J;
    for (Gap = N / 2; Gap > 0; Gap /= 2) {
        for (I = Gap; I < N; ++I) {
            XH_SYMKEY T = K[I];
            for (J = I; J >= Gap &&
                 (K[J - Gap].Freq > T.Freq ||
                  (K[J - Gap].Freq == T.Freq && K[J - Gap].Sym > T.Sym));
                 J -= Gap)
                K[J] = K[J - Gap];
            K[J] = T;
        }
    }
}

/*
 * Produce a complete length-limited (<= 15) prefix code for the symbols with
 * nonzero frequency, padding with unused symbols when fewer than two are
 * present so the decoder's completeness requirement always holds.
 */
static void
XhBuildLengths(const uint32_t *FreqIn, uint8_t *Lens)
{
    uint32_t Freq[XPRESS_HUFF_SYMBOL_COUNT];
    XH_SYMKEY Keys[XPRESS_HUFF_SYMBOL_COUNT];
    uint32_t Weight[2 * XPRESS_HUFF_SYMBOL_COUNT];
    uint16_t Parent[2 * XPRESS_HUFF_SYMBOL_COUNT];
    uint8_t Depth[2 * XPRESS_HUFF_SYMBOL_COUNT];
    unsigned N = 0, S, I, Leaf = 0, Node, Root, MaxDepth = 0;

    memcpy(Freq, FreqIn, sizeof(Freq));
    for (S = 0; S < XPRESS_HUFF_SYMBOL_COUNT; ++S)
        if (Freq[S])
            ++N;
    for (S = 0; N < 2 && S < XPRESS_HUFF_SYMBOL_COUNT; ++S)
        if (!Freq[S]) {
            Freq[S] = 1;
            ++N;
        }

    N = 0;
    for (S = 0; S < XPRESS_HUFF_SYMBOL_COUNT; ++S)
        if (Freq[S]) {
            Keys[N].Freq = Freq[S];
            Keys[N].Sym = (uint16_t)S;
            ++N;
        }
    XhSortKeys(Keys, N);

    /* Two-queue Huffman: leaves 0..N-1, internal nodes N..2N-2. */
    for (I = 0; I < N; ++I)
        Weight[I] = Keys[I].Freq;
    {
        unsigned Internal = N, Head = N;   /* Head: next unconsumed internal */
        unsigned Made = 0;
        while (Made < N - 1) {
            unsigned Pick[2], P;
            for (P = 0; P < 2; ++P) {
                if (Leaf < N && (Head >= Internal ||
                                 Weight[Leaf] <= Weight[Head]))
                    Pick[P] = Leaf++;
                else
                    Pick[P] = Head++;
            }
            Node = N + Made;
            Weight[Node] = Weight[Pick[0]] + Weight[Pick[1]];
            Parent[Pick[0]] = (uint16_t)Node;
            Parent[Pick[1]] = (uint16_t)Node;
            ++Made;
            Internal = N + Made;
        }
        Root = N + Made - 1;
    }
    Depth[Root] = 0;
    for (I = Root; I-- > 0;)
        Depth[I] = (uint8_t)(Depth[Parent[I]] + 1);
    for (I = 0; I < N; ++I)
        if (Depth[I] > MaxDepth)
            MaxDepth = Depth[I];

    memset(Lens, 0, XPRESS_HUFF_SYMBOL_COUNT);
    if (MaxDepth <= XPRESS_HUFF_MAX_CODE_BITS) {
        for (I = 0; I < N; ++I)
            Lens[Keys[I].Sym] = Depth[I];
        return;
    }

    /* Length-limit: clamp, then repair the Kraft sum to exactly 2^15. */
    {
        uint8_t L[XPRESS_HUFF_SYMBOL_COUNT];   /* indexed like Keys */
        const uint32_t Full = 1u << XPRESS_HUFF_MAX_CODE_BITS;
        uint32_t Kraft = 0;

        for (I = 0; I < N; ++I) {
            L[I] = Depth[I] > XPRESS_HUFF_MAX_CODE_BITS
                   ? XPRESS_HUFF_MAX_CODE_BITS : Depth[I];
            Kraft += 1u << (XPRESS_HUFF_MAX_CODE_BITS - L[I]);
        }
        while (Kraft > Full) {
            int Best = -1;
            for (I = 0; I < N; ++I)      /* longest code < 15, lowest freq */
                if (L[I] < XPRESS_HUFF_MAX_CODE_BITS &&
                    (Best < 0 || L[I] > L[Best]))
                    Best = (int)I;
            ++L[Best];
            Kraft -= 1u << (XPRESS_HUFF_MAX_CODE_BITS - L[Best]);
        }
        while (Kraft < Full) {
            int Progress = 0;
            for (I = N; I-- > 0;) {       /* most frequent first */
                uint32_t Delta;
                if (L[I] <= 1)
                    continue;
                Delta = 1u << (XPRESS_HUFF_MAX_CODE_BITS - L[I]);
                if (Kraft + Delta <= Full) {
                    --L[I];
                    Kraft += Delta;
                    Progress = 1;
                    if (Kraft == Full)
                        break;
                }
            }
            if (!Progress)
                break;
        }
        for (I = 0; I < N; ++I)
            Lens[Keys[I].Sym] = L[I];
    }
}

static void
XhAssignCodes(const uint8_t *Lens, uint16_t *Codes)
{
    uint16_t Counts[XPRESS_HUFF_MAX_CODE_BITS + 1];
    uint32_t Next[XPRESS_HUFF_MAX_CODE_BITS + 1];
    uint32_t Code = 0;
    unsigned S, L;

    memset(Counts, 0, sizeof(Counts));
    for (S = 0; S < XPRESS_HUFF_SYMBOL_COUNT; ++S)
        ++Counts[Lens[S]];
    Counts[0] = 0;
    for (L = 1; L <= XPRESS_HUFF_MAX_CODE_BITS; ++L) {
        Next[L] = Code;
        Code = (Code + Counts[L]) << 1;
    }
    for (S = 0; S < XPRESS_HUFF_SYMBOL_COUNT; ++S)
        Codes[S] = Lens[S] ? (uint16_t)Next[Lens[S]]++ : 0;
}

/* ------------------------------------------------------------------ */
/* Bit/byte writer reproducing the decoder's word placement            */
/* ------------------------------------------------------------------ */

typedef struct _XH_WRITER {
    uint8_t *Out;
    size_t Cap;
    size_t Pos;
    size_t WordPos[4];  /* ring of the most recent word slots */
    uint64_t Words;     /* words reserved so far in this block */
    uint64_t Bits;      /* bits written so far in this block */
    int Overflow;
} XH_WRITER;

static void
XhWriterStart(XH_WRITER *W, uint8_t *Out, size_t Cap, size_t Pos)
{
    memset(W, 0, sizeof(*W));
    W->Out = Out;
    W->Cap = Cap;
    W->Pos = Pos;
}

/* Reserve slots until the decoder's word count for TotalBits is reached. */
static void
XhReserveWords(XH_WRITER *W, uint64_t TotalBits)
{
    uint64_t Need = (TotalBits + 15) / 16 + 1;
    if (Need < 2)
        Need = 2;
    while (W->Words < Need) {
        if (W->Cap - W->Pos < 2) {
            W->Overflow = 1;
            return;
        }
        W->Out[W->Pos] = 0;
        W->Out[W->Pos + 1] = 0;
        W->WordPos[W->Words & 3] = W->Pos;
        W->Pos += 2;
        ++W->Words;
    }
}

static void
XhPutBits(XH_WRITER *W, uint32_t Value, unsigned N)
{
    if (W->Overflow)
        return;
    XhReserveWords(W, W->Bits + N);
    if (W->Overflow)
        return;
    while (N) {
        uint64_t Wd = W->Bits / 16;
        unsigned Off = (unsigned)(W->Bits % 16);
        unsigned Room = 16 - Off;
        unsigned Take = N < Room ? N : Room;
        uint32_t Piece = (Value >> (N - Take)) & ((1u << Take) - 1u);
        uint32_t Shifted = Piece << (Room - Take);
        size_t P = W->WordPos[Wd & 3];
        W->Out[P] |= (uint8_t)(Shifted & 0xff);
        W->Out[P + 1] |= (uint8_t)(Shifted >> 8);
        W->Bits += Take;
        N -= Take;
    }
}

static void
XhPutByte(XH_WRITER *W, uint8_t B)
{
    if (W->Overflow)
        return;
    if (W->Cap - W->Pos < 1) {
        W->Overflow = 1;
        return;
    }
    W->Out[W->Pos++] = B;
}

/* ------------------------------------------------------------------ */
/* Match finder                                                        */
/* ------------------------------------------------------------------ */

#define XH_HASH_BITS 15u
#define XH_WINDOW    65536u

typedef struct _XH_ITEM {
    uint32_t Len;    /* 0 for a literal */
    uint32_t Value;  /* literal byte, or match offset */
} XH_ITEM;

typedef struct _XH_MATCHER {
    const uint8_t *In;
    size_t Size;
    uint32_t *Head;       /* hash -> position + 1 */
    uint32_t *Prev;       /* position & (WINDOW-1) -> previous position + 1 */
    size_t Inserted;
    unsigned Chain;
    unsigned Nice;
    int Lazy;
} XH_MATCHER;

static uint32_t
XhHash3(const uint8_t *P)
{
    uint32_t V = (uint32_t)P[0] | ((uint32_t)P[1] << 8) | ((uint32_t)P[2] << 16);
    return (V * 2654435761u) >> (32 - XH_HASH_BITS);
}

static void
XhInsertUpTo(XH_MATCHER *M, size_t Pos)
{
    while (M->Inserted < Pos) {
        size_t P = M->Inserted++;
        if (P + 3 <= M->Size) {
            uint32_t H = XhHash3(M->In + P);
            M->Prev[P & (XH_WINDOW - 1)] = M->Head[H];
            M->Head[H] = (uint32_t)(P + 1);
        }
    }
}

/* Longest match at Pos (all earlier positions already inserted). */
static unsigned
XhFindMatch(XH_MATCHER *M, size_t Pos, size_t MaxLen, uint32_t *OffOut)
{
    unsigned Best = 0, Tries = M->Chain;
    uint32_t Cand;

    if (MaxLen < XPRESS_HUFF_MIN_MATCH || Pos + 3 > M->Size)
        return 0;
    Cand = M->Head[XhHash3(M->In + Pos)];
    while (Cand && Tries--) {
        size_t CP = Cand - 1, Dist = Pos - CP, L;
        if (Dist > XPRESS_HUFF_MAX_OFFSET)
            break;
        if (M->In[CP + Best] == M->In[Pos + Best] || Best == 0) {
            L = 0;
            while (L < MaxLen && M->In[CP + L] == M->In[Pos + L])
                ++L;
            if (L > Best) {
                Best = (unsigned)L;
                *OffOut = (uint32_t)Dist;
                if (L >= MaxLen || L >= M->Nice)
                    break;
            }
        }
        Cand = M->Prev[CP & (XH_WINDOW - 1)];
        if (Cand && (size_t)(Cand - 1) >= CP)
            break;               /* stale slot overwritten by a newer position */
    }
    if (Best < XPRESS_HUFF_MIN_MATCH ||
        (Best == XPRESS_HUFF_MIN_MATCH && *OffOut > 4096))
        return 0;
    return Best;
}

/* ------------------------------------------------------------------ */
/* Encoder                                                             */
/* ------------------------------------------------------------------ */

static unsigned
XhLog2(uint32_t V)
{
    unsigned R = 0;
    while (V >>= 1)
        ++R;
    return R;
}

size_t
XpressHuffMaximumCompressedSize(size_t InputSize)
{
    size_t Blocks = (InputSize + XPRESS_HUFF_BLOCK_SIZE - 1) / XPRESS_HUFF_BLOCK_SIZE;
    return InputSize * 2 + Blocks * (XPRESS_HUFF_TABLE_SIZE + 8) + 16;
}

XPRESS_HUFF_STATUS
XpressHuffCompress(const WIM_CODEC_ALLOCATOR *Allocator, unsigned Level,
                   const uint8_t *Input, size_t InputSize,
                   uint8_t *Output, size_t OutputCapacity, size_t *OutputUsed)
{
    XH_MATCHER M;
    XH_ITEM *Items = NULL;
    size_t ItemCap, OutPos = 0, Pos = 0;
    XPRESS_HUFF_STATUS Status = XPRESS_HUFF_OK;

    if (OutputUsed != NULL)
        *OutputUsed = 0;
    if (Allocator == NULL || Allocator->Allocate == NULL ||
        Allocator->Free == NULL || Input == NULL || Output == NULL ||
        OutputUsed == NULL || InputSize == 0)
        return XPRESS_HUFF_INVALID_ARGUMENT;

    memset(&M, 0, sizeof(M));
    M.In = Input;
    M.Size = InputSize;
    if (Level == 0) Level = 5;
    if (Level > 9) Level = 9;
    M.Chain = 1u << Level;                 /* 2 .. 512 */
    M.Nice = 16 + 24 * Level;
    M.Lazy = Level >= 3;

    ItemCap = InputSize < XPRESS_HUFF_BLOCK_SIZE ? InputSize : XPRESS_HUFF_BLOCK_SIZE;
    M.Head = (uint32_t *)Allocator->Allocate(Allocator->Context,
                                             sizeof(uint32_t) << XH_HASH_BITS);
    M.Prev = (uint32_t *)Allocator->Allocate(Allocator->Context,
                                             sizeof(uint32_t) * XH_WINDOW);
    Items = (XH_ITEM *)Allocator->Allocate(Allocator->Context,
                                           sizeof(XH_ITEM) * ItemCap);
    if (!M.Head || !M.Prev || !Items) {
        Status = XPRESS_HUFF_OUT_OF_MEMORY;
        goto Done;
    }
    memset(M.Head, 0, sizeof(uint32_t) << XH_HASH_BITS);
    memset(M.Prev, 0, sizeof(uint32_t) * XH_WINDOW);

    while (Pos < InputSize) {
        size_t BlockEnd = Pos + (InputSize - Pos > XPRESS_HUFF_BLOCK_SIZE
                                 ? XPRESS_HUFF_BLOCK_SIZE : InputSize - Pos);
        size_t ItemCount = 0, I;
        uint32_t Freq[XPRESS_HUFF_SYMBOL_COUNT];
        uint8_t Lens[XPRESS_HUFF_SYMBOL_COUNT];
        uint16_t Codes[XPRESS_HUFF_SYMBOL_COUNT];
        XH_WRITER W;

        memset(Freq, 0, sizeof(Freq));
        while (Pos < BlockEnd) {
            uint32_t Off = 0, Off2 = 0;
            unsigned Len;

            XhInsertUpTo(&M, Pos);
            Len = XhFindMatch(&M, Pos, BlockEnd - Pos, &Off);
            if (Len && M.Lazy && Len < M.Nice && Pos + 1 < BlockEnd) {
                unsigned Len2;
                XhInsertUpTo(&M, Pos + 1);
                Len2 = XhFindMatch(&M, Pos + 1, BlockEnd - Pos - 1, &Off2);
                if (Len2 > Len)
                    Len = 0;               /* defer: emit a literal now */
            }
            if (Len) {
                uint32_t L = Len - XPRESS_HUFF_MIN_MATCH;
                unsigned Sym = 256 + (XhLog2(Off) << 4) + (L < 15 ? L : 15);
                Items[ItemCount].Len = Len;
                Items[ItemCount].Value = Off;
                ++Freq[Sym];
                Pos += Len;
            } else {
                Items[ItemCount].Len = 0;
                Items[ItemCount].Value = Input[Pos];
                ++Freq[Input[Pos]];
                ++Pos;
            }
            ++ItemCount;
        }

        XhBuildLengths(Freq, Lens);
        XhAssignCodes(Lens, Codes);

        if (OutputCapacity - OutPos < XPRESS_HUFF_TABLE_SIZE) {
            Status = XPRESS_HUFF_BUFFER_TOO_SMALL;
            goto Done;
        }
        for (I = 0; I < XPRESS_HUFF_TABLE_SIZE; ++I)
            Output[OutPos + I] = (uint8_t)(Lens[2 * I] | (Lens[2 * I + 1] << 4));

        XhWriterStart(&W, Output, OutputCapacity, OutPos + XPRESS_HUFF_TABLE_SIZE);
        for (I = 0; I < ItemCount; ++I) {
            if (Items[I].Len == 0) {
                XhPutBits(&W, Codes[Items[I].Value], Lens[Items[I].Value]);
            } else {
                uint32_t L = Items[I].Len - XPRESS_HUFF_MIN_MATCH;
                uint32_t Off = Items[I].Value;
                unsigned Slot = XhLog2(Off);
                unsigned Sym = 256 + (Slot << 4) + (L < 15 ? L : 15);

                XhPutBits(&W, Codes[Sym], Lens[Sym]);
                if (L >= 15) {
                    if (L - 15 < 255) {
                        XhPutByte(&W, (uint8_t)(L - 15));
                    } else {
                        XhPutByte(&W, 255);
                        if (L < 65536) {
                            XhPutByte(&W, (uint8_t)L);
                            XhPutByte(&W, (uint8_t)(L >> 8));
                        } else {
                            XhPutByte(&W, 0);
                            XhPutByte(&W, 0);
                            XhPutByte(&W, (uint8_t)L);
                            XhPutByte(&W, (uint8_t)(L >> 8));
                            XhPutByte(&W, (uint8_t)(L >> 16));
                            XhPutByte(&W, (uint8_t)(L >> 24));
                        }
                    }
                }
                if (Slot)
                    XhPutBits(&W, Off - (1u << Slot), Slot);
            }
        }
        XhReserveWords(&W, W.Bits);
        if (W.Overflow) {
            Status = XPRESS_HUFF_BUFFER_TOO_SMALL;
            goto Done;
        }
        OutPos = W.Pos;
    }
    *OutputUsed = OutPos;

Done:
    if (M.Head) Allocator->Free(Allocator->Context, M.Head);
    if (M.Prev) Allocator->Free(Allocator->Context, M.Prev);
    if (Items) Allocator->Free(Allocator->Context, Items);
    return Status;
}
