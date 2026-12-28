/*
 * PROJECT:    RC95-OS libwim
 * LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:    XPRESS-Huffman (MS-XCA "LZ77+Huffman") one-shot codec.
 * COPYRIGHT:  Copyright 1997-2028 Republic of CATV 95
 *
 * This is the compression format that the WIM XPRESS header flag selects.
 * It is NOT the "plain LZ77" XPRESS variant implemented by wim_xpress.c.
 *
 * Stream layout, repeated once per block of at most 65536 output bytes:
 *   - a 256-byte table of 512 four-bit Huffman code lengths (the low nibble
 *     belongs to the even symbol), describing a complete canonical code of
 *     maximum length 15;
 *   - a bit stream of 16-bit little-endian words consumed most-significant
 *     bit first. Symbols 0..255 are literals; symbols 256..511 are matches
 *     whose low 4 bits are the length header and whose bits 4..7 give the
 *     number of offset bits.
 * Match-length extension bytes are interleaved in the *byte* stream directly
 * after the 16-bit words that the bit reader had loaded when the symbol was
 * decoded. A block ends on the same word boundary, and the next block's table
 * starts there.
 */
#ifndef _LIBWIM_XPRESS_HUFF_H_
#define _LIBWIM_XPRESS_HUFF_H_

#include <stddef.h>
#include <stdint.h>
#include <libwim/wim_codec.h>

#ifdef __cplusplus
extern "C" {
#endif

#define XPRESS_HUFF_SYMBOL_COUNT   512u
#define XPRESS_HUFF_MAX_CODE_BITS  15u
#define XPRESS_HUFF_BLOCK_SIZE     65536u
#define XPRESS_HUFF_TABLE_SIZE     256u
#define XPRESS_HUFF_MIN_MATCH      3u
#define XPRESS_HUFF_MAX_OFFSET     65535u

typedef enum _XPRESS_HUFF_STATUS {
    XPRESS_HUFF_OK = 0,
    XPRESS_HUFF_INVALID_ARGUMENT,
    XPRESS_HUFF_CORRUPT_DATA,     /* Malformed or truncated compressed input. */
    XPRESS_HUFF_BUFFER_TOO_SMALL, /* Output capacity exhausted (encoder). */
    XPRESS_HUFF_OUT_OF_MEMORY
} XPRESS_HUFF_STATUS;

/*
 * Worst-case compressed size for InputSize bytes. Compression into a buffer
 * this large cannot fail with XPRESS_HUFF_BUFFER_TOO_SMALL.
 */
size_t XpressHuffMaximumCompressedSize(size_t InputSize);

/*
 * Decode exactly OutputSize bytes. The decoder never writes past OutputSize
 * and rejects invalid/incomplete code tables, zero or too-far offsets,
 * matches that overrun their 64 KiB block or OutputSize, and truncated input
 * (including truncated interleaved length bytes).
 * *InputUsed receives the number of input bytes the stream occupies, i.e. the
 * position where a following stream could begin. Trailing input bytes are not
 * an error; callers that need an exact fit compare *InputUsed themselves.
 */
XPRESS_HUFF_STATUS XpressHuffDecompress(
    const uint8_t *Input, size_t InputSize, size_t *InputUsed,
    uint8_t *Output, size_t OutputSize);

/* WIM chunks have one Huffman table, regardless of decoded chunk size. */
XPRESS_HUFF_STATUS XpressHuffDecompressWimChunk(
    const uint8_t *Input, size_t InputSize, size_t *InputUsed,
    uint8_t *Output, size_t OutputSize);

/*
 * Compress InputSize bytes (> 0) into Output. Allocator is used for match
 * finder state only and everything is released before return. On success
 * *OutputUsed is the stream size. XPRESS_HUFF_BUFFER_TOO_SMALL means the data
 * did not fit in OutputCapacity (WIM chunk writers treat that as
 * "incompressible" and store the chunk raw).
 * Level selects match-search effort: 0 = default, 1 = fastest, 9 = deepest.
 */
XPRESS_HUFF_STATUS XpressHuffCompress(
    const WIM_CODEC_ALLOCATOR *Allocator, unsigned Level,
    const uint8_t *Input, size_t InputSize,
    uint8_t *Output, size_t OutputCapacity, size_t *OutputUsed);

#ifdef __cplusplus
}
#endif
#endif /* _LIBWIM_XPRESS_HUFF_H_ */
