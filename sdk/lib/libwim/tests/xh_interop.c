/*
 * Interop/round-trip test for the XPRESS-Huffman core against wimlib's
 * public compressor API used purely as a black-box oracle.
 * Build: see Makefile (needs libwim-dev). Not part of the ReactOS build.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wimlib.h>
#include <libwim/xpress_huff.h>

static void *Alloc(void *C, size_t S) { (void)C; return malloc(S); }
static void Free(void *C, void *P) { (void)C; free(P); }
static const WIM_CODEC_ALLOCATOR A = { NULL, Alloc, Free };

static uint32_t Rng = 12345;
static uint32_t Rand(void) { Rng = Rng * 1664525u + 1013904223u; return Rng >> 8; }

static void Fill(uint8_t *B, size_t N, int Kind)
{
    size_t I;
    switch (Kind) {
    case 0: for (I = 0; I < N; ++I) B[I] = (uint8_t)Rand(); break;           /* random */
    case 1: memset(B, 0, N); break;                                           /* zeros */
    case 2: for (I = 0; I < N; ++I) B[I] = "the quick brown fox jumps "[I % 26]; break;
    case 3: for (I = 0; I < N; ++I) B[I] = (uint8_t)(Rand() % 4 ? 'a' + Rand() % 6 : Rand()); break;
    case 4: /* text-like with long-range repeats */
        for (I = 0; I < N; ++I) {
            if (I > 5000 && (Rand() % 50) == 0) {
                size_t L = 3 + Rand() % 400, Off = 1 + Rand() % (I < 60000 ? I : 60000), J;
                for (J = 0; J < L && I < N; ++J, ++I) B[I] = B[I - Off];
                --I;
            } else B[I] = (uint8_t)('a' + Rand() % 20);
        }
        break;
    case 5: for (I = 0; I < N; ++I) B[I] = (uint8_t)(I * 7 + (I >> 8)); break;
    }
}

static int Failures;
#define CHECK(c, ...) do { if (!(c)) { printf("FAIL: " __VA_ARGS__); printf("\n"); ++Failures; } } while (0)

int main(void)
{
    static const size_t Sizes[] = { 1, 2, 3, 4, 5, 15, 16, 17, 31, 100, 255, 256, 257,
        1000, 4095, 4096, 4097, 8192, 16384, 32767, 32768, 32769, 65535, 65536, 65537,
        131072, 200000, 300001 };
    static const unsigned OracleChunks[] = { 4096, 8192, 32768, 65536 };
    unsigned K, Si, Lv;
    size_t Mismatch = 0, Tot = 0, OursBytes = 0, TheirsBytes = 0;

    for (K = 0; K < 6; ++K)
    for (Si = 0; Si < sizeof(Sizes) / sizeof(Sizes[0]); ++Si) {
        size_t N = Sizes[Si];
        uint8_t *In = malloc(N), *Out = malloc(N), *Comp, *Their;
        size_t Cap = XpressHuffMaximumCompressedSize(N), Used = 0, InUsed = 0;
        XPRESS_HUFF_STATUS S;

        Fill(In, N, (int)K);
        Comp = malloc(Cap);

        for (Lv = 1; Lv <= 9; Lv += 4) {          /* levels 1, 5, 9 */
            S = XpressHuffCompress(&A, Lv, In, N, Comp, Cap, &Used);
            CHECK(S == XPRESS_HUFF_OK, "compress kind=%u n=%zu lv=%u status=%d", K, N, Lv, S);
            if (S != XPRESS_HUFF_OK) continue;
            memset(Out, 0xCC, N);
            S = XpressHuffDecompress(Comp, Used, &InUsed, Out, N);
            CHECK(S == XPRESS_HUFF_OK && !memcmp(In, Out, N),
                  "self roundtrip kind=%u n=%zu lv=%u status=%d", K, N, Lv, S);
            CHECK(InUsed == Used, "InputUsed %zu != %zu kind=%u n=%zu", InUsed, Used, K, N);

            /* Oracle decode (single chunk <= 64 KiB). */
            if (N <= 65536) {
                struct wimlib_decompressor *D;
                int Rc = wimlib_create_decompressor(WIMLIB_COMPRESSION_TYPE_XPRESS,
                                                    N < 4096 ? 4096 : 65536, &D);
                if (Rc == 0) {
                    memset(Out, 0xCC, N);
                    Rc = wimlib_decompress(Comp, Used, Out, N, D);   /* uses decompressor handle */
                    CHECK(Rc == 0 && !memcmp(In, Out, N),
                          "wimlib rejects/misdecodes OUR stream kind=%u n=%zu lv=%u rc=%d", K, N, Lv, Rc);
                    wimlib_free_decompressor(D);
                }
            }
        }

        /* Oracle encode -> our decode. */
        if (N <= 65536) {
            unsigned Ci;
            for (Ci = 0; Ci < 4; ++Ci) {
                struct wimlib_compressor *C;
                size_t Cs;
                if (N > OracleChunks[Ci]) continue;
                if (wimlib_create_compressor(WIMLIB_COMPRESSION_TYPE_XPRESS, OracleChunks[Ci], 50, &C))
                    continue;
                Their = malloc(N);
                Cs = wimlib_compress(In, N, Their, N, C);
                if (Cs) {
                    ++Tot;
                    memset(Out, 0xCC, N);
                    S = XpressHuffDecompress(Their, Cs, &InUsed, Out, N);
                    CHECK(S == XPRESS_HUFF_OK && !memcmp(In, Out, N),
                          "OUR decoder fails on wimlib stream kind=%u n=%zu chunk=%u status=%d",
                          K, N, OracleChunks[Ci], S);
                    if (S == XPRESS_HUFF_OK && InUsed != Cs) ++Mismatch;
                    TheirsBytes += Cs;
                    {
                        size_t U2;
                        if (XpressHuffCompress(&A, 5, In, N, Comp, Cap, &U2) == XPRESS_HUFF_OK)
                            OursBytes += U2;
                    }
                }
                free(Their);
                wimlib_free_compressor(C);
            }
        }
        free(In); free(Out); free(Comp);
    }
    printf("oracle-encoded streams decoded: %zu, InputUsed!=size cases: %zu\n", Tot, Mismatch);
    printf("compressed bytes (compressible streams): ours(lv5)=%zu wimlib(lvl50)=%zu\n", OursBytes, TheirsBytes);
    printf("%s (%d failures)\n", Failures ? "FAILED" : "PASSED", Failures);
    return Failures != 0;
}
