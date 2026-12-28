# Paging and low-memory validation

Run on a disposable VM with kernel debugger and a separate recovery boot entry.
These are test procedures, not recorded passing results.

## Matrix

Run on BIOS and UEFI, with one and multiple mounted WIM volumes, using
uncompressed and supported compressed resources. Repeat with constrained
guest RAM and concurrent SEC_IMAGE mappings and noncached reads.

Where supported by the kernel, enable Driver Verifier special pool, pool
tracking, I/O verification, deadlock detection and low-resource simulation
for wimfs.sys and ramdisk.sys. Verify the selected options are actually
implemented by this kernel before interpreting results.

## Required cases

- Fail each paging context, child IRP, MDL, bounce buffer and codec allocation.
  Expect a bounded error completion, no leaked references, and no double completion.
- Cancel before queue insertion, while queued, during a pending child read,
  and at completion. Verify exactly one parent completion and no early child free.
- Exercise four simultaneous paging requests on different volumes, then on
  one volume. Confirm forward progress and inspect the volume mutex contention.
- Map an executable, close its handle, fault image pages, and unmap.
  Concurrently attempt dismount; it must refuse while references remain.
- Delay cache uninitialization completion and verify cleanup returns without
  waiting for the event. Verify retired CCB reclamation after signaling.
- Inject failure at each system thread creation. Verify all previously created
  threads terminate before DriverEntry returns failure.
- Test unload only after a future mount/dispatch rundown implementation enables
  DriverUnload. Require no mounted devices, no queued or active requests, no
  retired CCBs, no callbacks, and no live worker threads.

## Deadlock gates

Capture kernel stacks and lock ownership if progress stalls. In particular
inspect faults while holding the volume mutex, codec allocations from paged
pool, paging-worker dependence on pageable storage code, and Cache Manager
callbacks. Dedicated workers do not guarantee forward progress under memory
pressure. A paging-critical nonpaged working set and bounded allocation strategy
must be validated before claiming low-memory safety.

Record build revision, RAM size, verifier options, test duration, status codes,
pool usage, debugger traces and pass/fail for each case.


## Reserved resource regression gates

- Saturate all 128 parent contexts with delayed backing I/O. Submit a 129th
  request and require STATUS_INSUFFICIENT_RESOURCES without waiting. Cancel
  queued and active requests, release the backing I/O, and repeat saturation.
  Verify PagingOutstanding returns to zero and all contexts return to the free list.
- After mount, inject nonpaged pool allocation failures during paging. Verify
  the parent context, backing buffer, child IRP and MDL use reserved storage.
  Inspect lower-driver allocations and MDL mapping failures independently.
- For uncompressed, XPRESS, XPRESS-2, LZX and LZMS images, exercise supported
  chunk sizes, short final chunks, long multi-chunk reads and corrupt chunks.
  Compare every successful range with a trusted full extraction.
- Record scratch high-water usage for each codec. Verify repeated reads reset
  ScratchUsed and codec destruction reclaims temporary allocations. Force
  arena exhaustion and require a bounded error without pool fallback.
- Check kernel stack usage for codec decoders (particularly LZX and LZMS);
  nonpaged heap reserves do not address large automatic stack objects.
- Run under constrained physical memory with executable page faults while
  another thread performs cache cleanup and volume verification. Capture
  all paging worker stacks on timeout. Check for volume mutex dependency
  cycles and paging into the backing filesystem.
- Repeat mount failure injection for each reserve allocation and verify
  pool tags, child IRP and MDL ownership, and VPB state return to baseline.

No runtime results are asserted by this document. Driver unload remains
disabled pending complete rundown validation.


## Scratch coalescing regression cases

Exercise the actual allocator with a suitably aligned arena and serialized access:
- Allocate A, B, C, D; free B and allocate a smaller E into its hole.
- Free E and verify its split remainder merges back into the original hole.
- Free B and D (in a fresh layout), then C; verify predecessor and successor
  merge into a single span without changing A's payload.
- Repeat with reverse and randomized free order. After all frees, require
  ScratchUsed == 0 and one free span equal to ScratchSize.
- Test exact fit, unsplittable remainder, exhaustion, zero and overflowing
  sizes, interior pointers and duplicate frees before address reuse.
- Verify every returned payload is 16-byte aligned and live payloads never
  overlap. Check data canaries around live allocations after every operation.
- Repeat long multi-chunk reads with all supported codecs under low-memory
  injection. Record peak live span usage and allocation failures.

These cases are unexecuted until a kernel or allocator harness is available.
