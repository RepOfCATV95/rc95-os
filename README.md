> [!IMPORTANT]
> RC95-OS is in active development since November 19, 2026. The builds on the [Releases](https://github.com/RepOfCATV95/rc95-os/releases) page are only 32-bit pre-releases for testing: run them only on a spare hardware, virtual machine or bare metal PC without important data in it.

<div align="center">
# [RC95-OS](https://catv95.com)
### A free NT operating system by the Republic of CATV 95

</div>

--

## Contributing

> [!WARNING]
> **Legal Notice:** Contributions made from leaked Windows source code (Windows NT4, 2000, XP, 2003 or Windows Research Kernel) are strictly FORBIDDEN.

---

## Use of AI

AI is here to help RC95-OS reach its goals. The AGENTS.md proves that otherwise.
If using Claude Code or Claude's web service and want to commit changes directly into heavily-protected catv95ntc2 branch, you need to put changes into .patch file and use `git apply` command.

> [!WARNING]
> Use of AI tools are strictly restricted in ReactOS since October 2026. In LiberNT, a reviewer of AI-assisted code must be strictly human.

---

## Bootloader roadmap

**FreeLoader remains in the current build and boot flow as a migration fallback**, not as proof that the RC95LDR replacement is complete. RC95LDR and WINLOAD are being developed as the replacement boot architecture. They must not become the exclusive/default path, and FreeLoader must not be removed, until memory mapping, kernel loading and handoff, boot-time driver loading, pre-OS video-mode support, filesystem/storage support, Setup/BCD migration, image packaging, recovery, and firmware qualification have all passed their gates.

See [RC95LDR_FUTURE_PLANS.md](RC95LDR_FUTURE_PLANS.md) for the consolidated roadmap, component responsibilities, implementation stages, and standalone completion criteria.

---

## License

RC95-OS is licensed under the [GNU GPL 3.0](COPYING). Code inherited from other projects are licensed under GPL 2.0 (represented by [COPYING2](COPYING2), [COPYING.LIB](COPYING.LIB) and [COPYING.ARM](COPYING.ARM)), LGPL 2.1, BSD and MIT licenses.

The GPL covers the code. It does not cover those that are protected by 16-year old Republic of CATV 95 rules. Hence, all names, logos and wordmarks of the Republic of CATV 95 are copyrighted.

RC95-OS is not affiliated with ReactOS and other projects. It is not also affiliated with, endorsed or sponsored by Microsoft. Windows® is a registered trademark of Microsoft Corporation.

---

## About

RC95-OS is built by and maintained the **Republic of CATV 95**.
