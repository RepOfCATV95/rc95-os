# WIMFS stream, identity and verification regression

The host-side `sdk/lib/libwim/tests/identity_verify_test.c` fixture constructs
raw and XPRESS archives with two hard links, a content-deduplicated independent
file, an alternate data stream, and malformed directory metadata. Run
`make identity_verify_test && ./identity_verify_test` from the LIBWIM tests
folder. This is not a kernel driver test.

## Kernel fixture

Capture a directory using the in-tree WIM writer/capture on NTFS with these
entries: `a.txt` (nonempty), a hard link `b.txt` to it, a distinct `c.txt` with
identical contents, `a.txt:probe:$DATA` (nonempty), and an empty alternate
stream. Include a nested directory with an alternate stream if supported by
the capture environment. Mount the WIM via the normal boot/device route.

- Enumerate `FileIdFullDirectoryInformation` and `FileIdBothDirectoryInformation`.
  Compare IDs against `FileInternalInformation`: `a` and `b` must match, `c`
  must differ, and NumberOfLinks must equal two for the aliases. Repeat after
  remount and changed open order. Content deduplication is not hard linking.
- Open canonical IDs with `NtOpenFile(FILE_OPEN_BY_FILE_ID)` and a volume
  handle. Reject nonexistent IDs, malformed ID lengths and nonvolume related
  handles. `FileNameInformation` must return an absolute canonical path for an
  ID open and preserve the actual directory-entry alias for a path open.
- Open a hard-link alias with exclusive sharing and attempt to read through
  the other alias; expect a sharing violation for that stream. Check separate
  cache maps for distinct streams, and shared maps for the same hard link and
  stream. Close and reopen; compare data, size and file ID.
- Query `FileStreamInformation` on base and named-stream handles. Walk aligned
  records until NextEntryOffset=0, check lengths/size, and try a buffer that
  holds no complete record or only the first record. Open `:probe` and
  `:probe:$DATA` (including case variants); check cached, noncached, asynchronous
  paging, EOF, broken names, unsupported attribute types, and empty streams.
  For executable content in an ADS, exercise SEC_IMAGE; no claim of successful
  image paging is made before VM testing.
- Test relative file opens including `:probe` on a base handle and `::$DATA`
  for the unnamed stream. File and directory options should apply to the
  selected stream. Reparse points must fail closed, not follow arbitrary data.
- With manage-volume privilege, open the volume directly, lock it, verify
  new opens fail, unlock, and retry. Existing open files and active mappings
  must prevent locking; cleanup/close of the owner must release VPB_LOCKED.
  User-mode dismount is intentionally not enabled: a live VPB must not be
  freed. The existing handle-free kernel dismount still requires rundown.
- Verify the intact volume (IRP_MN_VERIFY_VOLUME), then alter the backing
  length, selected image, lookup table, XML or a compressed/uncompressed data
  resource in a disposable test disk. Require verification failure and no
  subsequent new opens or archive reads after an identity/digest failure.
  Restore the archive and verify again before allowing new access. Existing
  mapped/cached pages are not forcibly revoked by this check.
- Test scratch exhaustion and lower-I/O failures; verify error propagation
  without freeing the reusable request or buffer before lower completion.
  Verify long scans in parallel with paging and low-memory simulation.

The verification scan hashes every non-free lookup resource and compares raw
header-described metadata to its mount snapshot. It does not authenticate a
WIM or interpret the optional integrity table's own chunk hashes. Hard-link
aliases must agree on metadata and named-stream order/data; inconsistent groups
fail mount. No WIMFS kernel or firmware boot execution is asserted here.

Driver unloading remains disabled pending native VPB/dispatch/paging rundown
validation. WIMFS is read-only; archived ACL enforcement and native reparse
buffer/redirect handling remain outside these changes.
