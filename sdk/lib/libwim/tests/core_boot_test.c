/*
 * WIMCORE + WIMBoot tests. Usage: core_boot_test a.wim [b.wim ...]
 * Every WIM given must have been created by an independent tool.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <libwim/libwim.h>
#include <libwim/wimcore.h>
#include <libwim/wimboot.h>

static void *Alloc(void *C, size_t S) { (void)C; return malloc(S); }
static void Free(void *C, void *P) { (void)C; free(P); }
static int Failures, Checks;
#define CHECK(c, ...) do { ++Checks; if (!(c)) { printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); ++Failures; } } while (0)

static uint32_t Rng = 99;
static uint32_t Rand(void) { Rng = Rng * 1664525u + 1013904223u; return Rng >> 8; }

static uint8_t *ReadFile(const char *Path, size_t *Size)
{
    FILE *F = fopen(Path, "rb"); uint8_t *B; long L;
    if (!F) return NULL;
    fseek(F, 0, SEEK_END); L = ftell(F); fseek(F, 0, SEEK_SET);
    B = malloc((size_t)L); if (fread(B, 1, (size_t)L, F) != (size_t)L) return NULL;
    fclose(F); *Size = (size_t)L; return B;
}

static void TestWim(const char *Path)
{
    size_t Size, I, Blobs = 0, Compressed = 0;
    uint8_t *Image = ReadFile(Path, &Size);
    WIM_CORE_MEMORY_SOURCE Mem; WIM_CORE_SOURCE Src; WIM_CORE *Core, *CoreIo;
    WIM_CORE_OPTIONS Co; WIM_CORE_INFO Info;
    WIM_READER *R; WIM_READER_OPTIONS Ro;
    WIM_IO *Io;
    WIM_CORE_SOURCE IoSrc;

    printf("== %s\n", Path);
    CHECK(Image != NULL, "read %s", Path);
    if (!Image) return;
    memset(&Co, 0, sizeof(Co)); Co.StructureSize = sizeof(Co);
    Co.Allocator.Allocate = Alloc; Co.Allocator.Free = Free;
    WimCoreSourceFromMemory(&Src, &Mem, Image, Size);
    CHECK(WimCoreOpen(&Core, &Src, &Co) == WIM_CORE_OK, "WimCoreOpen memory");
    WimCoreGetInfo(Core, &Info);
    printf("   algo=%d chunk=%u blobs=%zu\n", (int)Info.Algorithm, Info.ChunkSize, Info.BlobCount);

    /* Same WIM through a file-backed WIM_IO source: nothing loaded whole. */
    CHECK(WimIoOpenFile(&Io, Path, WIM_IO_FILE_READ) == WIM_IO_OK, "open file");
    CHECK(WimCoreSourceFromIo(&IoSrc, Io) == WIM_CORE_OK, "io source");
    CHECK(WimCoreOpen(&CoreIo, &IoSrc, &Co) == WIM_CORE_OK, "WimCoreOpen io");

    memset(&Ro, 0, sizeof(Ro)); Ro.StructureSize = sizeof(Ro);
    Ro.Allocator.Allocate = Alloc; Ro.Allocator.Free = Free;
    CHECK(WimReaderOpenMemory(&R, Image, Size, &Ro) == WIM_READER_OK, "reader open");

    for (I = 0; I < Info.BlobCount; ++I) {
        WIM_LOOKUP_ENTRY E; WIM_CORE_STREAM *S, *S2; uint8_t *Full, *Buf;
        size_t Used = 0, N, K, Got;
        size_t FoundIdx;
        WimCoreGetBlob(Core, I, &E);
        if (E.Resource.OriginalSize == 0) continue;
        ++Blobs;
        if (E.Resource.Flags & WIM_RESOURCE_FLAG_COMPRESSED) ++Compressed;
        N = (size_t)E.Resource.OriginalSize;

        /* Ground truth from the independent whole-resource reader. */
        Full = malloc(N);
        if (WimReaderReadLookupResource(R, I, Full, N, &Used) != WIM_READER_OK) {
            printf("   (reader cannot decode blob %zu; skipping comparison)\n", I);
            free(Full); continue;
        }
        CHECK(WimCoreOpenBlobStream(Core, I, &S) == WIM_CORE_OK, "open blob %zu", I);
        CHECK(WimCoreOpenBlobStream(CoreIo, I, &S2) == WIM_CORE_OK, "open blob io %zu", I);
        CHECK(WimCoreStreamSize(S) == N, "size");
        CHECK(WimCoreStreamVerify(S, E.Sha1) == WIM_CORE_OK, "verify blob %zu", I);
        CHECK(WimCoreStreamVerify(S2, E.Sha1) == WIM_CORE_OK, "verify io blob %zu", I);
        { uint8_t Bad[20]; memcpy(Bad, E.Sha1, 20); Bad[3] ^= 1;
          CHECK(WimCoreStreamVerify(S, Bad) == WIM_CORE_HASH_MISMATCH, "verify must reject wrong hash"); }

        /* SHA-1 index finds it (metadata blobs only on request). */
        {
            WIM_CORE_STATUS Fs = WimCoreFindBlob(Core, E.Sha1,
                (E.Resource.Flags & WIM_RESOURCE_FLAG_METADATA) ? WIM_CORE_FIND_ALLOW_METADATA : 0, &FoundIdx);
            CHECK(Fs == WIM_CORE_OK, "find blob %zu", I);
            if (Fs == WIM_CORE_OK) { WIM_LOOKUP_ENTRY F; WimCoreGetBlob(Core, FoundIdx, &F);
                CHECK(!memcmp(F.Sha1, E.Sha1, 20), "found wrong entry"); }
            if (E.Resource.Flags & WIM_RESOURCE_FLAG_METADATA)
                CHECK(WimCoreFindBlob(Core, E.Sha1, 0, &FoundIdx) == WIM_CORE_NOT_FOUND, "metadata hidden by default");
        }

        /* Random-access reads, including chunk-straddling and edge cases. */
        Buf = malloc(N + 8);
        for (K = 0; K < 60; ++K) {
            uint64_t Off = Rand() % (N + 3); size_t Len = Rand() % (K % 5 == 0 ? N + 5 : 9000);
            size_t Want = Off >= N ? 0 : (Len > N - Off ? N - Off : Len);
            WIM_CORE_STREAM *Use = (K & 1) ? S : S2;
            WIM_CORE_STATUS Rs = WimCoreStreamRead(Use, Off, Buf, Len, &Got);
            CHECK(Rs == WIM_CORE_OK && Got == Want && (Want == 0 || !memcmp(Buf, Full + Off, Want)),
                  "range read blob %zu off=%llu len=%zu got=%zu", I, (unsigned long long)Off, Len, Got);
        }
        /* Backwards single-byte probes defeat the one-chunk cache. */
        for (K = 0; K < 20 && N; ++K) {
            uint64_t Off = Rand() % N; uint8_t B1;
            CHECK(WimCoreStreamRead(S, Off, &B1, 1, &Got) == WIM_CORE_OK && Got == 1 && B1 == Full[Off], "byte probe");
        }
        free(Buf); free(Full);
        WimCoreStreamClose(S); WimCoreStreamClose(S2);
    }
    printf("   %zu blobs checked (%zu compressed)\n", Blobs, Compressed);
    WimReaderClose(R); WimCoreClose(Core); WimCoreClose(CoreIo); WimIoClose(Io);

    /* Corruption: flip a header byte / truncate. */
    {
        uint8_t *Bad = malloc(Size); WIM_CORE_MEMORY_SOURCE M2; WIM_CORE_SOURCE S2; WIM_CORE *C2;
        memcpy(Bad, Image, Size); Bad[0] ^= 0xff;
        WimCoreSourceFromMemory(&S2, &M2, Bad, Size);
        CHECK(WimCoreOpen(&C2, &S2, &Co) == WIM_CORE_BAD_SIGNATURE, "bad signature");
        memcpy(Bad, Image, Size);
        WimCoreSourceFromMemory(&S2, &M2, Bad, 100);
        CHECK(WimCoreOpen(&C2, &S2, &Co) == WIM_CORE_BAD_HEADER, "truncated header");
        WimCoreSourceFromMemory(&S2, &M2, Bad, Size / 2);
        CHECK(WimCoreOpen(&C2, &S2, &Co) != WIM_CORE_OK, "truncated image must not open");
        free(Bad);
    }
    free(Image);
}

/* ---- WIMBoot ---------------------------------------------------------- */

static void TestReparse(void)
{
    WIM_WIMBOOT_POINTER P, Q; uint8_t Buf[128]; size_t Used, I;
    memset(&P, 0, sizeof(P));
    P.RecordVersion = 2; P.DataSourceId = 0x0102030405060708ull;
    for (I = 0; I < 20; ++I) { P.ResourceHash[I] = (uint8_t)I; P.BlobTableHash[I] = (uint8_t)(100 + I); }
    P.Size = 0x1122334455ull; P.SizeInWim = 0x4455; P.OffsetInWim = 0xAABBCCDDEEull;

    CHECK(WimBootBuildReparse(&P, Buf, sizeof(Buf), &Used) == WIM_WIMBOOT_OK && Used == 96, "v2 build size");
    /* Hand-checked layout: 8-byte header, then 8-byte WOF info, then the record. */
    CHECK(Buf[0] == 0x17 && Buf[1] == 0 && Buf[2] == 0 && Buf[3] == 0x80, "tag bytes");
    CHECK(Buf[4] == 88 && Buf[5] == 0, "reparse data length = 8 + 80");
    CHECK(Buf[8] == 1 && Buf[12] == 1, "WOF version/provider");
    CHECK(Buf[16] == 2 && Buf[24] == 8 && Buf[31] == 1, "record version / data source id LE");
    CHECK(Buf[32] == 0 && Buf[51] == 19 && Buf[52] == 100, "hash placement");
    CHECK(Buf[72] == 0x55 && Buf[76] == 0x11 && Buf[80] == 0x55 && Buf[81] == 0x44 && Buf[88] == 0xEE, "size fields placement");
    CHECK(WimBootParseReparse(Buf, Used, &Q) == WIM_WIMBOOT_OK && !memcmp(&P, &Q, sizeof(P)), "v2 roundtrip");

    P.RecordVersion = 1;
    CHECK(WimBootBuildReparse(&P, Buf, sizeof(Buf), &Used) == WIM_WIMBOOT_OK && Used == 52, "v1 size");
    CHECK(Buf[4] == 44, "v1 data length = 8 + 36");
    memset(&Q, 0, sizeof(Q));
    CHECK(WimBootParseReparse(Buf, Used, &Q) == WIM_WIMBOOT_OK && Q.RecordVersion == 1 &&
          Q.DataSourceId == P.DataSourceId && !memcmp(Q.ResourceHash, P.ResourceHash, 20) && Q.Size == 0, "v1 roundtrip");

    CHECK(WimBootBuildReparse(&P, Buf, 51, &Used) == WIM_WIMBOOT_BUFFER_TOO_SMALL, "small buffer");
    /* Error cases */
    P.RecordVersion = 2; WimBootBuildReparse(&P, Buf, sizeof(Buf), &Used);
    CHECK(WimBootParseReparse(Buf, Used - 1, &Q) == WIM_WIMBOOT_CORRUPT_DATA, "length mismatch");
    Buf[0] = 0x0c; CHECK(WimBootParseReparse(Buf, Used, &Q) == WIM_WIMBOOT_NOT_WIMBOOT, "other tag (symlink-ish)");
    Buf[0] = 0x17; Buf[12] = 2; CHECK(WimBootParseReparse(Buf, Used, &Q) == WIM_WIMBOOT_UNSUPPORTED, "file provider");
    Buf[12] = 1; Buf[16] = 3; CHECK(WimBootParseReparse(Buf, Used, &Q) == WIM_WIMBOOT_UNSUPPORTED, "unknown record version");
    Buf[16] = 1; CHECK(WimBootParseReparse(Buf, Used, &Q) == WIM_WIMBOOT_CORRUPT_DATA, "v1 tag with v2 length");
    CHECK(WimBootParseReparse(Buf, 3, &Q) == WIM_WIMBOOT_CORRUPT_DATA, "tiny buffer");
}

static void Put32(uint8_t *P, uint32_t V) { P[0]=V; P[1]=V>>8; P[2]=V>>16; P[3]=V>>24; }
static void Put64(uint8_t *P, uint64_t V) { Put32(P, (uint32_t)V); Put32(P+4, (uint32_t)(V>>32)); }

static void TestOverlay(const uint8_t Guid[16])
{
    /* Synthesised from the layout description: 2 sources (GPT, MBR). */
    uint8_t F[4096]; size_t Pos = 24 + 2 * 40, I, Count; uint64_t Next;
    WIM_WIMBOOT_OVERLAY_SOURCE S[4];
    static const char *Names[2] = { "\\sources\\install.wim", "\\x.wim" };
    memset(F, 0, sizeof(F));
    Put32(F, 0x66436F57); Put32(F + 4, 1); Put32(F + 8, 0x28); Put32(F + 12, 2); Put64(F + 16, 7);
    for (I = 0; I < 2; ++I) {
        uint8_t *E1 = F + 24 + I * 40, *E2 = F + Pos; size_t L = strlen(Names[I]), K, Len2;
        Len2 = 104 + (L + 1) * 2;
        Put64(E1, 5 + I); Put32(E1 + 8, (uint32_t)Pos); Put32(E1 + 12, (uint32_t)Len2);
        Put32(E1 + 16, 1); Put32(E1 + 20, 1);
        memcpy(E1 + 24, I == 0 ? Guid : (const uint8_t *)"ABCDEFGHIJKLMNOP", 16);
        Put32(E2 + 8, (uint32_t)Len2);
        if (I == 0) { Put32(E2 + 0x44, 0); memset(E2 + 0x30, 0x11, 16); memset(E2 + 0x48, 0x22, 16); }
        else { Put32(E2 + 0x44, 1); Put64(E2 + 0x30, 0x100000); Put32(E2 + 0x48, 0xCAFEBABE); }
        for (K = 0; K < L; ++K) E2[104 + 2 * K] = (uint8_t)Names[I][K];
        Pos += Len2;
    }
    CHECK(WimBootParseOverlay(F, Pos, S, 4, &Count, &Next) == WIM_WIMBOOT_OK && Count == 2 && Next == 7, "overlay parse");
    CHECK(S[0].DataSourceId == 5 && S[0].PartitionTableType == 0 && S[0].PartitionGuid[3] == 0x11 &&
          S[0].DiskGuid[15] == 0x22 && S[0].PathLength == strlen(Names[0]) && S[0].Path[0] == '\\' &&
          S[0].Path[S[0].PathLength] == 0, "overlay entry 0");
    CHECK(S[1].DataSourceId == 6 && S[1].PartitionTableType == 1 && S[1].PartitionStartOffset == 0x100000 &&
          S[1].DiskId == 0xCAFEBABE, "overlay entry 1 (MBR)");
    CHECK(WimBootParseOverlay(F, Pos, S, 1, &Count, NULL) == WIM_WIMBOOT_BUFFER_TOO_SMALL && Count == 2, "capacity");
    F[0] ^= 1; CHECK(WimBootParseOverlay(F, Pos, S, 4, &Count, NULL) == WIM_WIMBOOT_CORRUPT_DATA, "bad magic");
    F[0] ^= 1; CHECK(WimBootParseOverlay(F, Pos - 2, S, 4, &Count, NULL) == WIM_WIMBOOT_CORRUPT_DATA, "truncated entry2");
    Put32(F + 12, 0x7fffffff); CHECK(WimBootParseOverlay(F, Pos, S, 4, &Count, NULL) == WIM_WIMBOOT_CORRUPT_DATA, "absurd count");
    Put32(F + 12, 2);
    /* Unterminated path: overwrite the NUL of entry 0 with a character. */
    { size_t Off0 = 24 + 80; size_t L0 = strlen(Names[0]); F[Off0 + 104 + 2 * L0] = 'q';
      CHECK(WimBootParseOverlay(F, Pos, S, 4, &Count, NULL) == WIM_WIMBOOT_CORRUPT_DATA, "unterminated path"); }
}

static void TestBoot(const char *Path)
{
    size_t Size, I, Opened = 0;
    uint8_t *Image = ReadFile(Path, &Size);
    WIM_CORE_MEMORY_SOURCE Mem; WIM_CORE_SOURCE Src; WIM_CORE *Core; WIM_CORE_OPTIONS Co; WIM_CORE_INFO Info;
    WIM_WIMBOOT_STORE Store; uint8_t TableHash[20];
    printf("== WIMBoot on %s\n", Path);
    memset(&Co, 0, sizeof(Co)); Co.StructureSize = sizeof(Co);
    Co.Allocator.Allocate = Alloc; Co.Allocator.Free = Free;
    WimCoreSourceFromMemory(&Src, &Mem, Image, Size);
    CHECK(WimCoreOpen(&Core, &Src, &Co) == WIM_CORE_OK, "open");
    WimCoreGetInfo(Core, &Info);
    printf("   recommended WIMBoot backing (XPRESS 4K): %s\n", WimBootIsRecommendedBacking(&Info) ? "yes" : "no");
    WimCoreGetLookupTableHash(Core, TableHash);

    WimBootStoreInitialize(&Store);
    CHECK(WimBootStoreAddSource(&Store, WIM_WIMBOOT_ANY_SOURCE, Core) == WIM_WIMBOOT_OK, "add any");
    CHECK(WimBootStoreAddSource(&Store, WIM_WIMBOOT_ANY_SOURCE, Core) == WIM_WIMBOOT_INVALID_ARGUMENT, "dup id rejected");
    TestOverlay(Info.Guid);

    for (I = 0; I < Info.BlobCount; ++I) {
        WIM_LOOKUP_ENTRY E; WIM_WIMBOOT_POINTER P; WIM_CORE_STREAM *S; uint8_t RB[128]; size_t Used;
        uint8_t *Data; size_t Got; WIM_WIMBOOT_STATUS St;
        WimCoreGetBlob(Core, I, &E);
        if (E.Resource.OriginalSize == 0 || (E.Resource.Flags & (WIM_RESOURCE_FLAG_METADATA | WIM_RESOURCE_FLAG_FREE))) continue;

        memset(&P, 0, sizeof(P)); P.RecordVersion = 2; P.DataSourceId = 3;
        memcpy(P.ResourceHash, E.Sha1, 20); memcpy(P.BlobTableHash, TableHash, 20);
        P.Size = E.Resource.OriginalSize; P.SizeInWim = E.Resource.CompressedSize; P.OffsetInWim = E.Resource.Offset;
        /* Through the real reparse encoding, as a loader would see it. */
        WimBootBuildReparse(&P, RB, sizeof(RB), &Used);
        CHECK(WimBootParseReparse(RB, Used, &P) == WIM_WIMBOOT_OK, "pointer reparse");

        St = WimBootOpenPointer(&Store, &P, WIM_WIMBOOT_OPEN_VERIFY_HASH | WIM_WIMBOOT_OPEN_CHECK_TABLE_HASH, &S);
        CHECK(St == WIM_WIMBOOT_OK, "open v2 pointer st=%d", St);
        if (St != WIM_WIMBOOT_OK) continue;
        ++Opened;
        CHECK(WimCoreStreamSize(S) == P.Size, "logical size");
        Data = malloc((size_t)P.Size);
        CHECK(WimCoreStreamRead(S, 0, Data, (size_t)P.Size, &Got) == WIM_CORE_OK && Got == P.Size, "read all");
        { uint8_t D[20]; WimSha1(Data, Got, D); CHECK(!memcmp(D, P.ResourceHash, 20), "content hash"); }
        free(Data); WimCoreStreamClose(S);

        /* Trust-location path: no lookup table involved. */
        St = WimBootOpenPointer(&Store, &P, WIM_WIMBOOT_OPEN_TRUST_LOCATION | WIM_WIMBOOT_OPEN_VERIFY_HASH, &S);
        CHECK(St == WIM_WIMBOOT_OK, "trust-location open st=%d", St);
        if (St == WIM_WIMBOOT_OK) WimCoreStreamClose(S);

        /* v1 shape (hash only). */
        { WIM_WIMBOOT_POINTER P1 = P; P1.RecordVersion = 1;
          CHECK(WimBootOpenPointer(&Store, &P1, 0, &S) == WIM_WIMBOOT_OK, "v1 open"); WimCoreStreamClose(S);
          CHECK(WimBootOpenPointer(&Store, &P1, WIM_WIMBOOT_OPEN_TRUST_LOCATION, &S) == WIM_WIMBOOT_INVALID_ARGUMENT, "v1 cannot trust location"); }

        /* Disagreeing pointers must be refused. */
        { WIM_WIMBOOT_POINTER Bad = P;
          Bad.Size += 1; CHECK(WimBootOpenPointer(&Store, &Bad, 0, &S) == WIM_WIMBOOT_MISMATCH, "size mismatch");
          Bad = P; Bad.OffsetInWim += 8; CHECK(WimBootOpenPointer(&Store, &Bad, 0, &S) == WIM_WIMBOOT_MISMATCH, "offset mismatch");
          Bad = P; Bad.BlobTableHash[0] ^= 1;
          CHECK(WimBootOpenPointer(&Store, &Bad, WIM_WIMBOOT_OPEN_CHECK_TABLE_HASH, &S) == WIM_WIMBOOT_MISMATCH, "table hash mismatch");
          Bad = P; Bad.ResourceHash[5] ^= 1;
          CHECK(WimBootOpenPointer(&Store, &Bad, 0, &S) == WIM_WIMBOOT_NOT_FOUND, "dangling pointer");
          Bad = P; Bad.OffsetInWim += 1;
          St = WimBootOpenPointer(&Store, &Bad, WIM_WIMBOOT_OPEN_TRUST_LOCATION | WIM_WIMBOOT_OPEN_VERIFY_HASH, &S);
          CHECK(St != WIM_WIMBOOT_OK, "forged location must fail verification (st=%d)", St); }
    }
    {
        WIM_WIMBOOT_STORE Empty; WIM_WIMBOOT_POINTER P; WIM_CORE_STREAM *S; memset(&P, 0, sizeof(P)); P.RecordVersion = 1;
        WimBootStoreInitialize(&Empty);
        CHECK(WimBootOpenPointer(&Empty, &P, 0, &S) == WIM_WIMBOOT_NOT_FOUND, "no source registered");
    }
    printf("   %zu pointers resolved\n", Opened);
    WimCoreClose(Core); free(Image);
}

int main(int argc, char **argv)
{
    int I;
    TestReparse();
    for (I = 1; I < argc; ++I) TestWim(argv[I]);
    if (argc > 1) TestBoot(argv[1]);
    printf("%d checks, %s (%d failures)\n", Checks, Failures ? "FAILED" : "PASSED", Failures);
    return Failures != 0;
}
