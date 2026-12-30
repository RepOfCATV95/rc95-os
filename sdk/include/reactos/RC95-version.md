# RC95-OS version information

The generated release identity is:

```
major.minor.build.revision.branch-arch.full-HEAD-hash.Weekday.YYYYMMDD-HHMM
```

The base is 6.0.1100.0 at commit `74ad18f62ae65879c26ac04f396b8dd364b02bb4`.
With N commits reachable from HEAD but not from that commit, build is
`1100 + N / 16` (integer division), and revision is `N % 16`.
The four numeric fields also populate the default PE version resource.

The branch comes from the checked-out Git ref (or the CI branch for a detached
checkout). Architecture is the configured WINARCH. The timestamp is the
configuration time converted to fixed UTC+07:30, with an English weekday.
Set SOURCE_DATE_EPOCH for reproducible builds.

For source archives or incomplete Git histories, configure with
`-DRC95_VERSION_BRANCH=<branch>`, `-DRC95_VERSION_COMMIT=<full hash>` (only
when Git HEAD is unavailable), and `-DRC95_VERSION_COMMIT_COUNT=<N>`.
Without complete history or an override a warning is issued and the numeric
version falls back to the baseline. A detached checkout without CI branch
metadata is labeled detached. Unavailable hashes are labeled unknown.

The NT compatibility target (including NT version APIs and compatibility
resource overrides) is independent of the RC95-OS release identity.
The copyright year remains configured in version.cmake.

Run the version generation regression tests with
`cmake -P sdk/cmake/tests/rc95-version.cmake`.

## DLL resources

The `RC95Version` and `RC95VersionNumber` string values in each
`StringFileInfo` block identify the exact RC95-OS build, even when
`FileVersion` and `ProductVersion` must report a compatibility version.
Version APIs that return a Windows or component interface version (such as
`DllGetVersion`) are intentionally not changed to return an RC95 release
number.

Native system DLLs that require the configured NT version define
`REACTOS_NT_COMPAT_VERSION` before including reactos/version.rc.
Wine-derived DLLs preserve explicit component version tuples and strings;
their RC95 release fields are always present. The Btrfs user-mode DLLs
report the RC95 version in the ordinary version fields and retain the
original WinBtrfs version in the `UpstreamVersion` string.

Run `python3 sdk/cmake/tests/rc95-dll-version.py` with a C preprocessor
available to exercise shared resource macro expansion.
