# WIMFS directory and metadata regression

Create a single-image WIM containing a `probe` directory with `Alpha.txt`,
`beta.TXT`, `ignore.bin`, and `Subdir`. Mount through the conventional WIMFS
volume path. Build `fsquery.c` as a Unicode console program and run against
its drive root. The fixture should contain exactly those entries.

Additional native API cases (run with a debugger/Verifier where supported):

- Query each of FileNamesInformation, FileDirectoryInformation,
  FileFullDirectoryInformation, FileBothDirectoryInformation,
  FileIdFullDirectoryInformation and FileIdBothDirectoryInformation. Walk
  NextEntryOffset until zero. Require 8-byte alignment, no offsets past
  IoStatus.Information, correct lengths, and no nonzero padding.
- Alternate single-entry and multi-entry queries on two independent handles.
  Test SL_RESTART_SCAN and SL_INDEX_SPECIFIED; require independent cursors and
  preservation of the first search expression across calls on each handle.
- Search exact names with different case, DOS wildcard patterns, unmatched
  patterns, and a name containing supplementary Unicode characters. Check
  STATUS_NO_SUCH_FILE for an unmatched first query and STATUS_NO_MORE_FILES
  on exhaustion. Try both aligned and short output buffers, including a
  partial first name; retry with a sufficiently large buffer.
- Use a nonresident user buffer, a bad pointer and an undersized MDL. Require
  a bounded failure or correct records, and no leaked MDL or locked pages.
- Compare FileInternalInformation and the enumeration FileId for every
  entry, reopen the files in a different order, and remount the same image.
  IDs identify canonical hard-link groups or independent metadata entries.
  Test binary open-by-ID against a direct volume handle. Never treat IDs as
  kernel addresses. See stream-identity-verify.md for more cases.
- Query volume, size, full size, device and attribute information; verify
  read-only characteristics, zero available allocation units, and consistent
  sector size. The reported size is the archive backing size, not the sum of
  uncompressed streams.
- Open the same path with incompatible sharing, then close and retry. Repeat
  across case variants, relative opens, cleanup while an image remains mapped,
  and metadata-only opens. Verify read-only mutation requests are refused.
- Perform enumeration, cached reads, image faults and verification in parallel;
  confirm the per-handle directory mutex does not block archive paging.

These are regression procedures, not recorded kernel test results.
