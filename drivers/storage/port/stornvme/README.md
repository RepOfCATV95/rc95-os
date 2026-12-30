# RC95-OS NVMe miniport

The current miniport uses a single I/O queue pair and interrupt vector zero.
The Vista storage stack receives legacy SCSI request blocks by default; the
translation helpers also understand SRBEX power and PnP requests. The driver
still compiles against the newer storage declarations needed by Storport.

At discovery, BAR0 must match a memory resource with enough space for both
doorbell pairs, the controller must accept host-sized pages, and the queue
allocation must be physically contiguous. Active namespace discovery uses
Identify CNS 2 with a bounded legacy fallback. The first 255 discovered
usable namespaces are mapped to LUNs in order, keeping their actual NSIDs.

Reads and writes require matching CDB and SRB lengths, direction, capacity
and controller transfer limits. PRP lists begin on a DMA-visible page;
mid-page scatter/gather fragments must be contiguous. VERIFY is issued
only when the controller advertises it (without BYTCHK). FLUSH supports
legacy SRB_FUNCTION_FLUSH and SYNCHRONIZE CACHE (10/16).

Controller disable must succeed before outstanding request memory can be
released on stop or reset. If quiescence cannot be established the miniport
fails the operation and retains those requests for recovery rather than
releasing buffers that may still be DMA-accessible. Device removal and
recovery after unresponsive hardware depend on Storport and the PCI bus.

Limitations: host-page-sized DMA only, one queue pair, no metadata or
protection information, no NVMe dataset management/TRIM, and no live
namespace change notifications. Real-hardware boot, power, dump and reset
validation remains necessary.

Host regression:
```sh
cc -std=c99 -Wall -Wextra -Werror -fsanitize=undefined tests/validate.c -o /tmp/nvme-validate
/tmp/nvme-validate
```
