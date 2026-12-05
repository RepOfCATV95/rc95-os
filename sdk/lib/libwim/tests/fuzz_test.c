/*
 * Mutation fuzz: corrupt valid XPRESS-Huffman streams and whole WIMs and make
 * sure nothing crashes or reads/writes out of bounds (run under ASan/UBSan).
 * Usage: fuzz_test some.wim
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <libwim/xpress_huff.h>
#include <libwim/wimcore.h>

static void *Alloc(void *C, size_t S) { (void)C; return malloc(S); }
static void Free(void *C, void *P) { (void)C; free(P); }
static const WIM_CODEC_ALLOCATOR A = { NULL, Alloc, Free };
static uint32_t Rng = 7;
static uint32_t Rand(void) { Rng = Rng * 1664525u + 1013904223u; return Rng >> 8; }

int main(int argc, char **argv)
{
    unsigned Iter, Ok = 0, Rejected = 0;
    enum { N = 70000 };
    static uint8_t In[N], Out[N], Comp[2 * N + 4096], Mut[2 * N + 4096];
    size_t I, Used, Cs;

    for (I = 0; I < N; ++I)
        In[I] = (uint8_t)(Rand() % 5 ? "lorem ipsum dolor sit amet "[I % 27] : Rand());
    for (Iter = 0; Iter < 3000; ++Iter) {
        size_t Len = 1 + Rand() % N, M, K, InUsed;
        if (XpressHuffCompress(&A, 1 + Iter % 9, In, Len, Comp, sizeof(Comp), &Cs) != XPRESS_HUFF_OK) return 1;
        memcpy(Mut, Comp, Cs);
        M = 1 + Rand() % 4;
        for (K = 0; K < M; ++K) Mut[Rand() % Cs] ^= (uint8_t)(1u << (Rand() % 8));
        if (Iter % 7 == 0) Cs = Rand() % (Cs + 1);          /* truncate */
        memset(Out, 0, sizeof(Out));
        if (XpressHuffDecompress(Mut, Cs, &InUsed, Out, Len) == XPRESS_HUFF_OK) ++Ok; else ++Rejected;
    }
    printf("xpress-huff mutation: %u decoded (benign flips), %u rejected\n", Ok, Rejected);

    if (argc > 1) {
        FILE *F = fopen(argv[1], "rb"); long L; uint8_t *Img; unsigned Opened = 0, Failed = 0;
        WIM_CORE_OPTIONS Co; memset(&Co, 0, sizeof(Co)); Co.StructureSize = sizeof(Co);
        Co.Allocator.Allocate = Alloc; Co.Allocator.Free = Free;
        fseek(F, 0, SEEK_END); L = ftell(F); fseek(F, 0, SEEK_SET);
        Img = malloc((size_t)L); if (fread(Img, 1, (size_t)L, F) != (size_t)L) return 1; fclose(F);
        for (Iter = 0; Iter < 400; ++Iter) {
            uint8_t *Bad = malloc((size_t)L); WIM_CORE_MEMORY_SOURCE Mem; WIM_CORE_SOURCE Src; WIM_CORE *C;
            size_t K, Hits = 1 + Rand() % 6;
            memcpy(Bad, Img, (size_t)L);
            for (K = 0; K < Hits; ++K) {     /* bias toward header, tables, chunk tables */
                size_t Pos = (Rand() % 3 == 0) ? Rand() % 400 : Rand() % (size_t)L;
                Bad[Pos] ^= (uint8_t)(1u << (Rand() % 8));
            }
            WimCoreSourceFromMemory(&Src, &Mem, Bad, (size_t)L);
            if (WimCoreOpen(&C, &Src, &Co) == WIM_CORE_OK) {
                size_t B, Count; WIM_CORE_INFO Info; ++Opened;
                WimCoreGetInfo(C, &Info); Count = Info.BlobCount;
                for (B = 0; B < Count; ++B) {
                    WIM_CORE_STREAM *S; static uint8_t Buf[70000]; size_t Got;
                    if (WimCoreOpenBlobStream(C, B, &S) != WIM_CORE_OK) continue;
                    if (WimCoreStreamSize(S) <= sizeof(Buf)) (void)WimCoreStreamRead(S, 0, Buf, sizeof(Buf), &Got);
                    else (void)WimCoreStreamRead(S, Rand() % WimCoreStreamSize(S), Buf, 3000, &Got);
                    WimCoreStreamClose(S);
                }
                WimCoreClose(C);
            } else ++Failed;
            free(Bad);
        }
        printf("wimcore mutation: %u still opened (reads exercised), %u rejected\n", Opened, Failed);
        free(Img);
    }
    puts("no crash");
    return 0;
}
