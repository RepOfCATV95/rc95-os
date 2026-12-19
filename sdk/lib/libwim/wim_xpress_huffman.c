/*
 * PROJECT:    RC95-OS libwim
 * LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:    XPRESS-Huffman codec provider (the WIM XPRESS chunk algorithm).
 * COPYRIGHT:  Copyright 1997-2028 Republic of CATV 95
 *
 * Thin WIM_CODEC_PROVIDER adapter over xpress_huff.c. The provider is
 * whole-chunk and one-shot: WIM chunk framing supplies the exact decoded size
 * (ExpectedOutputSize) and the exact stored size (InputSize).
 */
#include <string.h>
#include <libwim/wim_codec.h>
#include <libwim/xpress_huff.h>

/*
 * Other WIM producers sometimes append a spare 16-bit prefetch word after the
 * last symbol. Up to this many bytes beyond the format-defined end of the
 * stream are accepted as padding and reported as consumed; anything larger
 * means the chunk framing and the stream disagree and is rejected.
 */
#define WIM_XPRESS_HUFF_MAX_PADDING 8u

typedef struct _XPRESS_HUFF_STATE
{
    WIM_CODEC_ALLOCATOR Allocator;
    WIM_CODEC_DIRECTION Direction;
    unsigned Level;
    uint64_t ExpectedOutputSize;
    uint64_t MaximumOutputSize;
    int Completed;
} XPRESS_HUFF_STATE;

static WIM_CODEC_STATUS
WimXpressHuffmanCreate(
    const WIM_CODEC_OPTIONS *Options,
    WIM_CODEC_DIRECTION Direction,
    void **State)
{
    XPRESS_HUFF_STATE *NewState;

    if (State == NULL || Options == NULL ||
        (Direction != WIM_CODEC_DECODE && Direction != WIM_CODEC_ENCODE) ||
        (Direction == WIM_CODEC_DECODE &&
         (Options->ExpectedOutputSize == 0 ||
          Options->ExpectedOutputSize > (uint64_t)(size_t)-1)) ||
        (Options->MaximumOutputSize != 0 &&
         Options->ExpectedOutputSize > Options->MaximumOutputSize))
        return WIM_CODEC_STATUS_INVALID_ARGUMENT;

    NewState = (XPRESS_HUFF_STATE *)Options->Allocator.Allocate(
        Options->Allocator.Context, sizeof(*NewState));
    if (NewState == NULL)
        return WIM_CODEC_STATUS_OUT_OF_MEMORY;

    memset(NewState, 0, sizeof(*NewState));
    NewState->Allocator = Options->Allocator;
    NewState->Direction = Direction;
    NewState->Level = Options->CompressionLevel;
    NewState->ExpectedOutputSize = Options->ExpectedOutputSize;
    NewState->MaximumOutputSize = Options->MaximumOutputSize;
    *State = NewState;
    return WIM_CODEC_STATUS_OK;
}

static void
WimXpressHuffmanDestroy(void *State)
{
    XPRESS_HUFF_STATE *S = (XPRESS_HUFF_STATE *)State;
    WIM_CODEC_ALLOCATOR Allocator;

    if (S == NULL)
        return;
    Allocator = S->Allocator;
    memset(S, 0, sizeof(*S));
    Allocator.Free(Allocator.Context, S);
}

static WIM_CODEC_STATUS
WimXpressHuffmanReset(void *State)
{
    XPRESS_HUFF_STATE *S = (XPRESS_HUFF_STATE *)State;
    if (S == NULL)
        return WIM_CODEC_STATUS_INVALID_ARGUMENT;
    S->Completed = 0;
    return WIM_CODEC_STATUS_OK;
}

static size_t
WimXpressHuffmanMaximumCompressedSize(size_t InputSize, uint32_t ChunkSize)
{
    (void)ChunkSize;
    return XpressHuffMaximumCompressedSize(InputSize);
}

static WIM_CODEC_STATUS
WimXpressHuffmanProcess(
    void *State,
    const uint8_t *Input,
    size_t InputSize,
    size_t *InputUsed,
    uint8_t *Output,
    size_t OutputSize,
    size_t *OutputUsed,
    uint32_t ProcessFlags)
{
    XPRESS_HUFF_STATE *S = (XPRESS_HUFF_STATE *)State;
    XPRESS_HUFF_STATUS Status;
    size_t Consumed = 0, Produced = 0;

    if (InputUsed != NULL) *InputUsed = 0;
    if (OutputUsed != NULL) *OutputUsed = 0;
    if (S == NULL || InputUsed == NULL || OutputUsed == NULL ||
        (InputSize != 0 && Input == NULL) ||
        (OutputSize != 0 && Output == NULL) ||
        (ProcessFlags & ~WIM_CODEC_PROCESS_FINAL) != 0)
        return WIM_CODEC_STATUS_INVALID_ARGUMENT;
    if (S->Completed)
        return WIM_CODEC_STATUS_STREAM_END;
    /* One-shot codec: nothing can be produced until all input is present. */
    if ((ProcessFlags & WIM_CODEC_PROCESS_FINAL) == 0)
        return WIM_CODEC_STATUS_NEED_INPUT;

    if (S->Direction == WIM_CODEC_DECODE)
    {
        size_t Expected = (size_t)S->ExpectedOutputSize;

        if (OutputSize < Expected)
            return WIM_CODEC_STATUS_NEED_OUTPUT;
        if (S->MaximumOutputSize != 0 && S->ExpectedOutputSize > S->MaximumOutputSize)
            return WIM_CODEC_STATUS_BUFFER_ERROR;

        Status = XpressHuffDecompressWimChunk(Input, InputSize, &Consumed,
                                             Output, Expected);
        /* Preserve readability of older RC95 archives encoded as 64 KiB
         * substreams. The resource layer still verifies the decoded hash. */
        if (Status == XPRESS_HUFF_CORRUPT_DATA && Expected > XPRESS_HUFF_BLOCK_SIZE)
            Status = XpressHuffDecompress(Input, InputSize, &Consumed,
                                          Output, Expected);
        if (Status == XPRESS_HUFF_OUT_OF_MEMORY)
            return WIM_CODEC_STATUS_OUT_OF_MEMORY;
        if (Status != XPRESS_HUFF_OK)
            return Status == XPRESS_HUFF_INVALID_ARGUMENT
                ? WIM_CODEC_STATUS_INVALID_ARGUMENT : WIM_CODEC_STATUS_CORRUPT_DATA;
        if (Consumed > InputSize || InputSize - Consumed > WIM_XPRESS_HUFF_MAX_PADDING)
            return WIM_CODEC_STATUS_CORRUPT_DATA;

        *InputUsed = InputSize;      /* format end plus tolerated padding */
        *OutputUsed = Expected;
    }
    else
    {
        size_t Capacity = OutputSize;

        if (InputSize == 0)
            return WIM_CODEC_STATUS_INVALID_ARGUMENT;
        if (S->MaximumOutputSize != 0 && S->MaximumOutputSize < Capacity)
            Capacity = (size_t)S->MaximumOutputSize;
        Status = XpressHuffCompress(&S->Allocator, S->Level, Input, InputSize,
                                    Output, Capacity, &Produced);
        if (Status == XPRESS_HUFF_BUFFER_TOO_SMALL)
            return WIM_CODEC_STATUS_NEED_OUTPUT;
        if (Status == XPRESS_HUFF_OUT_OF_MEMORY)
            return WIM_CODEC_STATUS_OUT_OF_MEMORY;
        if (Status != XPRESS_HUFF_OK)
            return WIM_CODEC_STATUS_INVALID_ARGUMENT;
        *InputUsed = InputSize;
        *OutputUsed = Produced;
    }
    S->Completed = 1;
    return WIM_CODEC_STATUS_STREAM_END;
}

static const WIM_CODEC_PROVIDER WimXpressHuffmanProvider = {
    WIM_CODEC_ABI_VERSION,
    sizeof(WIM_CODEC_PROVIDER),
    WIM_CODEC_XPRESS_HUFFMAN,
    WIM_CODEC_CAP_DECODE | WIM_CODEC_CAP_ENCODE | WIM_CODEC_CAP_WIM_CHUNKS,
    "XPRESS-Huffman",
    WimXpressHuffmanCreate,
    WimXpressHuffmanDestroy,
    WimXpressHuffmanProcess,
    WimXpressHuffmanReset,
    WimXpressHuffmanMaximumCompressedSize,
    NULL
};

WIM_CODEC_STATUS
WimCodecRegisterXpressHuffmanProvider(void)
{
    return WimCodecRegisterProvider(&WimXpressHuffmanProvider);
}
