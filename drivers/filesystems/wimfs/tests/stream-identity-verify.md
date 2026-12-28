# WIMFS stream, identity and verification regression

The host-side `sdk/lib/libwim/tests/identity_verify_test.c` fixture constructs
raw and XPRESS archives with two hard links, a content-deduplicated independent
file, legacy and standard alternate data stream records, retained security
descriptors, native reparse data, optional integrity tables, and malformed
directory metadata. The fixture deliberately corrupts raw archive bytes,
integrity counts, security IDs and symlink offsets. Run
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
  selected stream. Capture regular files, directory reparse points and
  relative symlinks with a WIM producer that preserves these tags. Test
  `FILE_OPEN_REPARSE_POINT`, `FSCTL_GET_REPARSE_POINT`, tag information and
  directory entries. Verify bounded same-volume relative redirects (including
  nested directories, `..`, a chain, an ADS suffix, dangling targets, and
  cycles); absolute targets, junction redirects and opaque tags must fail
  closed unless opened raw. Reparse mutation requests must be write-protected.
- Capture a file with a DACL that denies a test user read access, a readable
  file with an owner/group/DACL, and a directory that denies traversal to
  a subject without traverse privilege. Exercise user and forced-kernel
  opens, relative links through restricted directories, generic access,
  MAXIMUM_ALLOWED, denied writes, and owner/group/DACL/SACL queries.
  SACL queries require ACCESS_SYSTEM_SECURITY; test output buffers with
  zero, short and exact lengths. Check missing security IDs use the read-only
  fallback ACL; malformed descriptors must reject mount.
- With manage-volume privilege, open the volume directly, lock it, verify
  new opens fail, unlock, and retry. Existing open files and active mappings
  must prevent locking; cleanup/close of the owner must release VPB_LOCKED.
  A privileged caller with a locked direct-volume handle may request
  dismount. The old VPB stays locked and blocks access until the handle and
  all remaining references drain; then periodic reclamation detaches it.
  Test concurrent closes, verify requests, remounts and repeated dismounts.
  The handle-free kernel dismount continues to require full rundown.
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
WIM. When present, the optional integrity table is validated at mount and
verification time against its raw covered chunks; an absent table is accepted. Hard-link
aliases must agree on metadata and named-stream order/data; inconsistent groups
fail mount. No WIMFS kernel or firmware boot execution is asserted here.

Driver unloading remains disabled pending native VPB/dispatch/paging rundown
validation. WIMFS remains read-only. Native namespace/absolute and junction
redirection, arbitrary reparse filters and writable security descriptors
remain outside these changes. The standalone host tests do not exercise
kernel security-manager or I/O-manager interactions, Cache Manager, Memory
Manager, paging workers or VPB lifetime.

