# WIMCORE and WIMBoot

## XPRESS-Huffman (`xpress_huff.h`, `xpress_huff.c`)

One-shot encoder/decoder for MS-XCA LZ77+Huffman, the algorithm behind the WIM
XPRESS header flag. `XpressHuffDecompress` decodes an exact output size with
bounds checks on every write; `XpressHuffCompress` takes an allocator and a
level (0 default, 1 fastest, 9 deepest) and returns `XPRESS_HUFF_BUFFER_TOO_SMALL`
when the data does not fit, which chunk writers treat as "store raw". Provider:
`wim_xpress_huffman.c` (`WIM_CODEC_XPRESS_HUFFMAN`, decode + encode + WIM chunks).

## WIMCORE (`wimcore.h`, `wimcore.c`)

Random-access container core. Differences from `WIM_READER`:

* reads through a `ReadAt` callback (memory and `WIM_IO` adapters provided), so
  a multi-gigabyte WIM is never loaded whole;
* decodes only the chunks a request touches; the chunk table is read two
  entries at a time and the most recent chunk is cached per stream;
* keeps a SHA-1 index of the lookup table (`WimCoreFindBlob`) and can verify a
  blob chunk by chunk without buffering it (`WimCoreStreamVerify`);
* exposes the SHA-1 of the lookup table as stored (`WimCoreGetLookupTableHash`).

Limits: single-part WIMs; spanned/solid resources and blobs in other parts
report `WIM_CORE_UNSUPPORTED`. Default caps: lookup table 256 MiB, chunk size
16 MiB (both configurable).

## WIMBoot (`wimboot.h`, `wimboot.c`)

* `WimBootParseReparse` / `WimBootBuildReparse`: WOF reparse buffers in both
  WIM-provider shapes. **v1** (36-byte record: hash only) and **v2** (80-byte
  record: hash, lookup-table hash, size, stored size, offset in WIM). The v2
  layout is what Windows deployments write; layouts follow wimlib's published
  description of these undocumented structures.
* `WimBootParseOverlay`: decodes `\System Volume Information\WimOverlay.dat`
  (DataSourceId -> backing WIM GUID, partition/disk identity, path).
  Parse-only; there is no builder.
* `WIM_WIMBOOT_STORE`: register backing WIMs (`WimBootStoreAddSource`, or
  `WimBootStoreAddByOverlay` to match by WIM GUID), then `WimBootOpenPointer`
  returns a `WIM_CORE_STREAM` of the file's logical size. Flags:
  `VERIFY_HASH` (SHA-1 the blob first), `CHECK_TABLE_HASH` (v2 lookup-table
  digest), `TRUST_LOCATION` (v2: use the recorded offset, skipping the
  hash index - pair it with `VERIFY_HASH` unless the WIM is trusted). For v2
  pointers the recorded size/offset must agree with the blob or the open fails
  with `WIM_WIMBOOT_MISMATCH`.

## Tests

`tests/` holds a host-side Makefile (not part of the ReactOS build).
`make check` needs `wimlib-imagex` and `libwim-dev` as an independent oracle:
XPRESS-Huffman interop both ways, WIMCORE random access against the
whole-resource reader across XPRESS 4K/32K, LZX and uncompressed WIMs,
WIMBoot pointer/overlay/store behaviour, a libwim-writer -> wimlib round trip,
and mutation fuzzing (build the `asan_*` targets for sanitizer runs).
Not covered: a real Windows WimOverlay.dat or WIMBoot pointer file, and
split/solid WIMs - none were available.
