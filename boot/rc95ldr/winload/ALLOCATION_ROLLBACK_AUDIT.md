# Native allocation rollback audit

Problem: Native preparation crosses several ownership boundaries before kernel transfer.

Why: Failure at any boundary must not leak pages or release unrelated provider state.

How: Track acquisition and release responsibilities explicitly.

| Owner | Resources | Rollback |
|---|---|---|
| Physical memory wrapper | allocation token, writable mapping | unmap then release; validate before returning success |
| Native provider | stack, page tables, heap, metadata workspace, loader block, BIOS snapshot | reverse allocation order; restore shared reservation snapshot |
| Native image provider | HAL and boot-driver PE images | release tracked modules |
| Metadata acquisition | SYSTEM hive and NLS file allocations | release acquired file storage |
| Native preparation | configuration tree and loader state | local release before publication; result release afterward |
| OS loader | kernel, result buffer, RAM disk, optional boot resource | common failure cleanup; provider release only after build entry |

## Outstanding verification

This is a source-level ownership audit, not proof of rollback completeness. Verify BIOS and UEFI allocator callback contracts (especially partial failure tokens), shared ledger mutations after snapshot, page-table mapping rollback, final EFI map buffer ownership and errors after ExitBootServices. Inject failures at every allocation, map, metadata read, PE load, reservation insertion and architecture validation boundary. Assert zero outstanding owned allocations, no duplicate frees, and unchanged preexisting reservations. Repeat cleanup and retry preparation. No firmware release may run after successful ExitBootServices.
