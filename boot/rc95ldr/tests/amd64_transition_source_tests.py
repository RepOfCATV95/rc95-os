#!/usr/bin/env python3
"""Source-level ABI and ordering checks for both AMD64 RT64 sources.

This does not replace executing the image: the emulator harness
(tests/emulator/amd64) does that on a CPU model. It protects the image's
serialized header, the fixed entry/return slots and the ordering invariants
whose violation is catastrophic (NMI masking before the first mode change,
IA-32e re-entry order, success publication only after full restoration, no
store through an untrusted base) in the GAS source, and checks that the MASM
twin is a structurally valid byte image. tests/amd64_rt64_masm_sync_tests.py
proves the two are byte-identical.
"""
import pathlib
import re
import sys
import tempfile


def fail(message: str) -> None:
    raise SystemExit(f"RT64 source contract failed: {message}")


def normalized_lines(source: str):
    result = []
    for line in source.splitlines():
        line = line.split("/*", 1)[0].split(";", 1)[0].strip().lower()
        if line:
            result.append(re.sub(r"\s+", " ", line))
    return result


def check_normalization() -> None:
    sample = "  CLI   \t CLD  "
    if normalized_lines(sample) != ["cli cld"]:
        fail("instruction whitespace normalization is not stable")


def require_sequence(lines, sequence, path, description):
    for index in range(len(lines) - len(sequence) + 1):
        if lines[index:index + len(sequence)] == sequence:
            return
    fail(f"{path}: {description} is missing or out of order")


def require_ordered(lines, predicates, path, description, start=0):
    """Every predicate must match a later line than the previous one."""
    position = start
    for predicate in predicates:
        for index in range(position, len(lines)):
            if lines[index] == predicate:
                position = index + 1
                break
        else:
            fail(f"{path}: {description}: {predicate!r} missing or out of order")
    return position


def check_gas(path: pathlib.Path) -> None:
    lines = normalized_lines(path.read_text(encoding="utf-8"))
    require_sequence(lines, [
        '.ascii "rt64"',
        '.long rc95ldr_bios_amd64_transition_image_header_size',
        '.long rc95ldr_bios_amd64_transition_image_version',
        '.long rc95ldrbiosamd64transitionimageend - rc95ldrbiosamd64transitionimagestart',
        '.long rc95ldr_bios_amd64_transition_entry_offset',
        '.long rc95ldr_bios_amd64_transition_return_offset',
        '.long rc95ldrbiosamd64transitionrelocations - rc95ldrbiosamd64transitionimagestart',
        '.long 0',
    ], path, "RT64 v1 header")
    if any("rt64_fail_stop" in line for line in lines):
        fail(f"{path}: the placeholder fail-stop entry must not return")
    try:
        entry = lines.index("rc95ldrbiosamd64transitionimageentry:")
        end = next(i for i in range(entry, len(lines))
                   if lines[i].startswith(".org rc95ldr_bios_amd64_transition_return_offset"))
    except (ValueError, StopIteration):
        fail(f"{path}: GAS entry or return-slot boundary missing")
    if lines[entry + 1:end] != ["jmp rt64main"]:
        fail(f"{path}: GAS entry must be exactly a jump to the body; got {lines[entry + 1:end]!r}")
    try:
        ret = lines.index("rc95ldrbiosamd64transitionimagereturn:", end)
    except ValueError:
        fail(f"{path}: GAS return symbol missing")
    if lines[ret + 1] != "ret":
        fail(f"{path}: GAS return slot must begin with RET")

    # Success is a single store each: any earlier copy would let a caller
    # observe "restored" while the CPU context is still half rebuilt.
    for needle, what in (("[rbx + w_completion]", "completion token"),
                         ("rc95ldr_bios_amd64_phase_restored", "RESTORED phase"),
                         ("not_busy", "BUSY release")):
        hits = [l for l in lines if needle in l and not l.startswith(".equ")]
        if len(hits) != 1:
            fail(f"{path}: expected exactly one {what} store, found {len(hits)}")

    # Rejection paths: the untrusted-base path may not store through RCX.
    try:
        base_start = lines.index(".lerrbase:")
        base_end = lines.index(".lerrpacket:", base_start)
    except ValueError:
        fail(f"{path}: rejection labels missing")
    if any("[rcx" in line for line in lines[base_start:base_end]):
        fail(f"{path}: ERR_BASE path stores through an untrusted RCX")
    if "ret" not in lines[base_start:base_end]:
        fail(f"{path}: ERR_BASE path must return")

    # Departure: validate, publish STATE_SAVED, THEN mask NMI, THEN touch CPU
    # mode; PG is cleared before LME; far hops follow the documented chain.
    p = require_ordered(lines, [
        "rt64main:",
        "jne .lerrbase",
        "jne .lerrpacket",
        "jne .lerrstate",
        "jne .lerrmode",
        "mov dword ptr [rcx + w_phase], rc95ldr_bios_amd64_phase_state_saved",
        "out rc95ldr_bios_amd64_cmos_index_port, al",
        "lgdt [rbx + w_gdtr]",
        "lea rsp, [rbx + w_stack_top]",
        ".byte 0x48, 0xcb",
    ], path, "long-mode departure order")
    p = require_ordered(lines, [
        "rt64compat:",
        "lidt [ebx + w_idtr]",
        "and eax, 0x7fffffff",
        "mov cr0, eax",
        "rdmsr",
        "and eax, not_efer_lme",
        "wrmsr",
        ".byte 0xea",
        "rt64pm16:",
        "and eax, 0xfffffffe",
        "mov cr0, eax",
        "rt64real:",
    ], path, "PG-then-LME-then-PE teardown order", p)
    p = require_ordered(lines, [
        "mov di, rc95ldr_bios_amd64_packet_offset",
        "rt64realreturn:",
        "out rc95ldr_bios_amd64_cmos_index_port, al",
        "rt64pm32:",
        "mov cr4, eax",
        "mov cr3, eax",
        "wrmsr",
        "mov cr0, eax",
        "retf",
        "rt64long:",
    ], path, "IA-32e re-entry order (NMI mask, CR4, CR3, EFER, CR0)", p)
    require_ordered(lines, [
        "lgdt [rsi + rc95ldr_bios_amd64_state_off_gdtr]",
        "lidt [rsi + rc95ldr_bios_amd64_state_off_idtr]",
        ".byte 0x48, 0xcb",
        "rt64final:",
        "mov ecx, msr_fs_base",
        "wrmsr",
        "mov ecx, msr_gs_base",
        "wrmsr",
        "and dword ptr [rbx + w_pkt_flags], not_busy",
        "mov dword ptr [rbx + w_phase], rc95ldr_bios_amd64_phase_restored",
        "mov dword ptr [rbx + w_completion], rc95ldr_bios_amd64_meta_completion_token",
        "out rc95ldr_bios_amd64_cmos_index_port, al",
        "jmp rax",
    ], path, "restoration then success publication order", p)


def parse_masm_image(path: pathlib.Path):
    """Return (image bytes, {label: offset}) from the generated DB twin."""
    data = bytearray()
    labels = {}
    for raw in path.read_text(encoding="utf-8").splitlines():
        line = raw.split(";", 1)[0].strip()
        match = re.match(r"^(\w+)\s+LABEL\s+BYTE$", line, re.IGNORECASE)
        if match:
            labels[match.group(1)] = len(data)
            continue
        if line.upper().startswith("DB "):
            for token in line[3:].split(","):
                token = token.strip()
                if not re.fullmatch(r"[0-9A-Fa-f]{1,3}h", token):
                    fail(f"{path}: malformed DB token {token!r}")
                value = int(token[:-1], 16)
                if value > 0xFF:
                    fail(f"{path}: DB value {token} exceeds a byte")
                data.append(value)
        elif re.match(r"^(DD|DW|DQ|ORG|ALIGN)\b", line, re.IGNORECASE):
            fail(f"{path}: the MASM twin must be bytes only, found {line!r}")
    return bytes(data), labels


def check_masm(path: pathlib.Path) -> None:
    image, labels = parse_masm_image(path)
    if image[:4] != b"RT64":
        fail(f"{path}: image does not start with RT64")
    size = int.from_bytes(image[12:16], "little")
    header = [int.from_bytes(image[o:o + 4], "little") for o in (4, 8, 16, 20, 24, 28)]
    if len(image) != size:
        fail(f"{path}: carries {len(image)} bytes but the header says ImageSize {size}")
    if header != [32, 1, 0x20, 0x100, size, 0]:
        fail(f"{path}: header fields do not match the RT64 v1 ABI: {header!r}")
    expected = {
        "Rc95LdrBiosAmd64TransitionImageStart": 0,
        "Rc95LdrBiosAmd64TransitionImageEntry": 0x20,
        "Rc95LdrBiosAmd64TransitionImageReturn": 0x100,
        "Rc95LdrBiosAmd64TransitionImageEnd": size,
        "Rc95LdrBiosAmd64TransitionRelocations": size,
    }
    for name, offset in expected.items():
        if labels.get(name) != offset:
            fail(f"{path}: label {name} at {labels.get(name)!r}, expected {offset:#x}")
    if image[0x20] != 0xE9:
        fail(f"{path}: entry must be JMP rel32")
    if image[0x100] != 0xC3:
        fail(f"{path}: MASM return slot must begin with RET")
    text = path.read_text(encoding="utf-8").lower()
    if "rt64failstop" in text or "fail-closed" in text:
        fail(f"{path}: stale fail-stop placeholder text")


def require_ordered_lines(lines, predicates, path, description):
    positions = []
    for predicate in predicates:
        position = next((i for i, line in enumerate(lines) if predicate(line)), None)
        if position is None:
            fail(f"{path}: missing {description} operation")
        positions.append(position)
    if positions != sorted(positions) or len(set(positions)) != len(positions):
        fail(f"{path}: {description} operations are out of order")


def check_adapter(path: pathlib.Path) -> None:
    """Check the adapter's actual stores, restores, and capture publication order."""
    lines = normalized_lines(path.read_text(encoding="utf-8"))
    source = "\n".join(lines)
    required_state_fields = (
        "state_off_gpr", "state_off_rip", "state_off_rflags",
        "state_off_cr0", "state_off_cr2", "state_off_cr3", "state_off_cr4",
        "state_off_efer", "state_off_fs_base", "state_off_gs_base",
        "state_off_kernel_gs_base", "state_off_cs", "state_off_ss",
        "state_off_ds", "state_off_es", "state_off_fs", "state_off_gs",
        "state_off_tr", "state_off_ldtr", "state_off_gdtr", "state_off_idtr",
        "state_off_cmos_index", "state_off_flags",
    )
    for field in required_state_fields:
        if field not in source:
            fail(f"{path}: adapter does not reference {field}")

    required_gprs = (
        "gpr_rax", "gpr_rcx", "gpr_rdx", "gpr_rbx", "gpr_rsp",
        "gpr_rbp", "gpr_rsi", "gpr_rdi", "gpr_r8", "gpr_r9",
        "gpr_r10", "gpr_r11", "gpr_r12", "gpr_r13", "gpr_r14", "gpr_r15",
    )
    for gpr in required_gprs:
        slot_stores = [line for line in lines if "state_off_gpr" in line and gpr in line]
        if len(slot_stores) != 1 or not any(
            instruction in slot_stores[0] for instruction in ("mov qword ptr", "lea rdx")
        ):
            fail(f"{path}: {gpr} is not written to exactly one CPU-state slot")

    for register in range(6, 16):
        token = f"xmm{register}"
        stores = [line for line in lines if "movdqu xmmword ptr [rsp +" in line and line.endswith(", " + token)]
        loads = [line for line in lines if line.startswith("movdqu " + token + ", xmmword ptr [rsp +")]
        if len(stores) != 1 or len(loads) != 2:
            fail(f"{path}: {token} must be saved once and restored on both return paths")

    control_pairs = (
        ("stmxcsr", "ldmxcsr"),
        ("fnstcw", "fldcw"),
    )
    for save_instruction, restore_instruction in control_pairs:
        if not any(line.startswith(save_instruction + " ") for line in lines):
            fail(f"{path}: missing {save_instruction} save")
        if sum(line.startswith(restore_instruction + " ") for line in lines) != 2:
            fail(f"{path}: {restore_instruction} must restore both return paths")

    for instruction in ("sgdt", "sidt", "rdmsr", "call rax"):
        if not any(instruction in line for line in lines):
            fail(f"{path}: missing architectural adapter instruction {instruction}")

    # A capture-completion bit may only become visible after its whole group
    # has been stored; partial snapshots must never pass CPU-state validation.
    require_ordered_lines(lines, (
        lambda line: "state_off_rflags" in line and "mov qword ptr" in line,
        lambda line: "state_off_flags" in line and "state_capture_gprs" in line,
        lambda line: "state_off_cr4" in line and "mov qword ptr" in line,
        lambda line: "state_capture_control" in line,
        lambda line: "state_off_kernel_gs_base" in line and "mov qword ptr" in line,
        lambda line: "state_capture_msr" in line,
        lambda line: "state_off_tr" in line and "mov word ptr" in line,
        lambda line: "state_capture_segments" in line,
        lambda line: line.startswith("sidt "),
        lambda line: "state_capture_tables" in line,
        lambda line: "state_off_cmos_index" in line and "mov byte ptr" in line,
        lambda line: "state_capture_platform" in line,
    ), path, "capture publication")


def check_abi_assertion_parity(gas_adapter: pathlib.Path,
                               masm_adapter: pathlib.Path) -> None:
    """Keep assembler-side ABI guards in lockstep across GAS and MASM."""
    gas_source = gas_adapter.read_text(encoding="utf-8")
    masm_source = masm_adapter.read_text(encoding="utf-8")
    def assertion_map(source: str, directive: str):
        matches = re.findall(
            rf"^\s*{directive}\s+(RC95LDR_BIOS_AMD64_[A-Z0-9_]+)\s+(.+)$",
            source, re.IGNORECASE | re.MULTILINE)
        result = {}
        for name, expression in matches:
            # GAS and MASM spell the same conditional operators differently.
            # Rewrite whole-word operators before stripping whitespace, or the
            # space-separated MASM forms (NE 32 / OR) fuse into the next token
            # and never match.
            normalized = expression.upper()
            normalized = re.sub(r"\bNE\b", "!=", normalized)
            normalized = re.sub(r"\bOR\b", "||", normalized)
            normalized = re.sub(r"\s+", "", normalized)
            result[name.upper()] = normalized
        return result

    gas_assertions = assertion_map(gas_source, r"\.if")
    masm_assertions = assertion_map(masm_source, r"IF")
    if gas_assertions.keys() != masm_assertions.keys():
        fail("GAS/MASM adapter ABI assertion sets differ: "
             f"GAS-only={sorted(gas_assertions.keys() - masm_assertions.keys())!r}, "
             f"MASM-only={sorted(masm_assertions.keys() - gas_assertions.keys())!r}")
    for name in gas_assertions:
        if gas_assertions[name] != masm_assertions[name]:
            fail(f"GAS/MASM ABI assertion expression differs for {name}")

    # Assertion lines group several operands with OR, so validate the exact
    # name/value pairs anywhere in the normalized assertion set instead of
    # assuming one assertion per line.
    joined_assertions = "||".join(
        f"{name}{expression}" for name, expression in gas_assertions.items())
    required_pairs = {
        "RC95LDR_BIOS_AMD64_ADAPTER_XMM_OFF_XMM6": "0",
        "RC95LDR_BIOS_AMD64_ADAPTER_XMM_OFF_XMM10": "64",
        "RC95LDR_BIOS_AMD64_ADAPTER_XMM_OFF_XMM14": "128",
        "RC95LDR_BIOS_AMD64_ADAPTER_SYSV_CALL_RESERVE": "8",
        "RC95LDR_BIOS_AMD64_ADAPTER_WIN64_CALL_RESERVE": "40",
        "RC95LDR_BIOS_AMD64_ADAPTER_FRAME_OFF_RFLAGS": "296",
        "RC95LDR_BIOS_AMD64_ADAPTER_BASIC_RAX_OFFSET": "112",
    }
    for name, expected_value in required_pairs.items():
        if f"{name}!={expected_value}" not in joined_assertions:
            fail(f"required ABI assertion {name} is missing the pinned "
                 f"value {expected_value}")



def check_abi_parity_mutations(gas_adapter: pathlib.Path,
                               masm_adapter: pathlib.Path) -> None:
    """Prove the GAS/MASM assertion parity guard rejects both drift classes."""
    gas_source = gas_adapter.read_text(encoding="utf-8")
    masm_source = masm_adapter.read_text(encoding="utf-8")
    with tempfile.TemporaryDirectory(prefix="rt64-abi-parity-") as directory:
        root = pathlib.Path(directory)
        gas_copy = root / "gas.S"
        masm_copy = root / "masm.asm"

        # Removing a single GAS assertion must be caught as cross-dialect drift.
        gas_copy.write_text(re.sub(
            r"^\s*\.if\s+RC95LDR_BIOS_AMD64_ADAPTER_XMM_OFF_XMM6[^\n]*\n",
            "", gas_source, count=1, flags=re.IGNORECASE | re.MULTILINE),
            encoding="utf-8")
        masm_copy.write_text(masm_source, encoding="utf-8")
        try:
            check_abi_assertion_parity(gas_copy, masm_copy)
        except SystemExit:
            pass
        else:
            fail("ABI parity guard accepted a GAS-only assertion deletion")

        # A changed condition in only one dialect must fail expression parity.
        gas_copy.write_text(gas_source.replace(
            "RC95LDR_BIOS_AMD64_ADAPTER_XMM_OFF_XMM6 != 0",
            "RC95LDR_BIOS_AMD64_ADAPTER_XMM_OFF_XMM6 != 16", 1),
            encoding="utf-8")
        masm_copy.write_text(masm_source, encoding="utf-8")
        try:
            check_abi_assertion_parity(gas_copy, masm_copy)
        except SystemExit:
            pass
        else:
            fail("ABI parity guard accepted a changed GAS assertion expression")

        # Identical drift in both dialects must fail the pinned-value contract.
        gas_copy.write_text(gas_source.replace(
            "RC95LDR_BIOS_AMD64_ADAPTER_XMM_OFF_XMM6 != 0",
            "RC95LDR_BIOS_AMD64_ADAPTER_XMM_OFF_XMM6 != 16", 1),
            encoding="utf-8")
        masm_copy.write_text(masm_source.replace(
            "RC95LDR_BIOS_AMD64_ADAPTER_XMM_OFF_XMM6 NE 0",
            "RC95LDR_BIOS_AMD64_ADAPTER_XMM_OFF_XMM6 NE 16", 1),
            encoding="utf-8")
        try:
            check_abi_assertion_parity(gas_copy, masm_copy)
        except SystemExit:
            pass
        else:
            fail("ABI parity guard accepted identical incorrect assertion expressions")

        # Removing the same required assertion from both dialects preserves
        # parity, but must still fail the mandatory-coverage check.
        gas_copy.write_text(re.sub(
            r"^\s*\.if\s+RC95LDR_BIOS_AMD64_ADAPTER_XMM_OFF_XMM6[^\n]*\n",
            "", gas_source, count=1, flags=re.IGNORECASE | re.MULTILINE),
            encoding="utf-8")
        masm_copy.write_text(re.sub(
            r"^\s*IF\s+RC95LDR_BIOS_AMD64_ADAPTER_XMM_OFF_XMM6[^\n]*\n",
            "", masm_source, count=1, flags=re.IGNORECASE | re.MULTILINE),
            encoding="utf-8")
        try:
            check_abi_assertion_parity(gas_copy, masm_copy)
        except SystemExit:
            pass
        else:
            fail("ABI parity guard accepted deletion of a required assertion")


def check_rejects_mutations(gas_path: pathlib.Path, masm_path: pathlib.Path,
                            gas_adapter: pathlib.Path, masm_adapter: pathlib.Path) -> None:
    """Prove the source guard rejects drift in either assembler dialect."""
    mutations = (
        (gas_path, "Rc95LdrBiosAmd64TransitionImageEntry:\n",
         "Rc95LdrBiosAmd64TransitionImageEntry:\n    nop\n", check_gas,
         "GAS entry mutation"),
        (masm_path, "Rc95LdrBiosAmd64TransitionImageEntry LABEL BYTE\n    DB 0E9h",
         "Rc95LdrBiosAmd64TransitionImageEntry LABEL BYTE\n    DB 090h", check_masm,
         "MASM entry mutation"),
        (gas_path, "Rc95LdrBiosAmd64TransitionImageReturn:\n    /* Reserved",
         "Rc95LdrBiosAmd64TransitionImageReturn:\n    nop\n    /* Reserved",
         check_gas, "GAS return-slot mutation"),
        (masm_path, "Rc95LdrBiosAmd64TransitionImageReturn LABEL BYTE\n    DB 0C3h",
         "Rc95LdrBiosAmd64TransitionImageReturn LABEL BYTE\n    DB 090h",
         check_masm, "MASM return-slot mutation"),
        (gas_path, "    mov eax, RC95LDR_BIOS_AMD64_RT64_ERR_BASE\n    ret",
         "    mov eax, RC95LDR_BIOS_AMD64_RT64_ERR_BASE\n    mov DWORD PTR [rcx + W_ERROR], eax\n    ret",
         check_gas, "store through untrusted base"),
        (gas_path, "    or al, RC95LDR_BIOS_AMD64_CMOS_NMI_MASK\n    out RC95LDR_BIOS_AMD64_CMOS_INDEX_PORT, al\n\n    mov ebx, ecx",
         "    mov ebx, ecx",
         check_gas, "missing NMI mask before the first mode change"),
        (gas_path, "    mov cr3, eax\n    mov ecx, MSR_EFER",
         "    mov ecx, MSR_EFER",
         check_gas, "IA-32e re-entry without reloading CR3"),
        (gas_path, "    and DWORD PTR [rbx + W_PKT_FLAGS], NOT_BUSY\n",
         "",
         check_gas, "success published without releasing the packet"),
        (gas_path, "    mov ecx, MSR_FS_BASE\n    mov rax, QWORD PTR",
         "    mov DWORD PTR [rbx + W_COMPLETION], RC95LDR_BIOS_AMD64_META_COMPLETION_TOKEN\n    mov ecx, MSR_FS_BASE\n    mov rax, QWORD PTR",
         check_gas, "completion token published before restoration finished"),
    )

    with tempfile.TemporaryDirectory(prefix="rt64-source-guard-") as directory:
        for index, (source_path, before, after, checker, description) in enumerate(mutations):
            source = source_path.read_text(encoding="utf-8")
            if source.count(before) != 1:
                fail(f"self-test fixture not unique for {description}")
            mutated_path = pathlib.Path(directory) / f"mutation-{index}.asm"
            mutated_path.write_text(source.replace(before, after, 1), encoding="utf-8")
            try:
                checker(mutated_path)
            except SystemExit:
                continue
            fail(f"source guard accepted {description}")

        for index, adapter_path in enumerate((gas_adapter, masm_adapter), start=6):
            source = adapter_path.read_text(encoding="utf-8")
            if "xmm15" not in source:
                fail(f"self-test fixture missing XMM15 in {adapter_path}")
            mutated_path = pathlib.Path(directory) / f"adapter-mutation-{index}.asm"
            mutated_path.write_text(source.replace("xmm15", "xmm14"), encoding="utf-8")
            try:
                check_adapter(mutated_path)
            except SystemExit:
                continue
            fail(f"source guard accepted XMM15 mutation in {adapter_path}")

        # Every architectural GPR must map to a distinct packet slot. Mutate
        # each source mapping independently so the guard cannot accidentally
        # protect only the final (R15) slot.
        gpr_names = (
            "rax", "rcx", "rdx", "rbx", "rsp", "rbp", "rsi", "rdi",
            "r8", "r9", "r10", "r11", "r12", "r13", "r14", "r15",
        )
        mutation_index = 8
        for adapter_path in (gas_adapter, masm_adapter):
            source = adapter_path.read_text(encoding="utf-8")
            for register in gpr_names:
                replacement = "R14" if register != "r14" else "R15"
                before = f"RC95LDR_BIOS_AMD64_GPR_{register.upper()} * 8"
                after = f"RC95LDR_BIOS_AMD64_GPR_{replacement} * 8"
                if source.count(before) != 1:
                    fail(f"self-test fixture missing unique {register.upper()} slot in {adapter_path}")
                mutated_path = pathlib.Path(directory) / f"gpr-slot-mutation-{mutation_index}.asm"
                mutation_index += 1
                mutated_path.write_text(source.replace(before, after, 1), encoding="utf-8")
                try:
                    check_adapter(mutated_path)
                except SystemExit:
                    continue
                fail(f"source guard accepted corrupted {register.upper()} slot in {adapter_path}")

        # Check both restore exits independently for every nonvolatile XMM
        # register; aggregate counts alone can miss a broken individual path.
        mutation_index = 40
        for adapter_path in (gas_adapter, masm_adapter):
            source = adapter_path.read_text(encoding="utf-8")
            for register in range(6, 16):
                token = f"xmm{register}"
                restore = f"movdqu {token}, xmmword ptr [rsp +"
                occurrences = [m.start() for m in re.finditer(re.escape(restore), source.lower())]
                if len(occurrences) != 2:
                    fail(f"self-test fixture expected two {token.upper()} restores in {adapter_path}")
                for branch_index, position in enumerate(occurrences):
                    replacement = "xmm14" if register != 14 else "xmm15"
                    mutated = source[:position] + source[position:].replace(token, replacement, 1)
                    mutated_path = pathlib.Path(directory) / f"xmm-restore-mutation-{mutation_index}-{branch_index}.asm"
                    mutation_index += 1
                    mutated_path.write_text(mutated, encoding="utf-8")
                    try:
                        check_adapter(mutated_path)
                    except SystemExit:
                        continue
                    fail(f"source guard accepted missing {token.upper()} restore in {adapter_path}")

        for index, adapter_path in enumerate((gas_adapter, masm_adapter), start=12):
            raw_lines = adapter_path.read_text(encoding="utf-8").splitlines(keepends=True)
            control_store = next((i for i, line in enumerate(raw_lines)
                                  if "state_off_cr4" in line.lower()
                                  and "mov qword ptr" in line.lower()), None)
            control_publish = next((i for i, line in enumerate(raw_lines)
                                    if "state_capture_control" in line.lower()), None)
            if control_store is None or control_publish is None:
                fail(f"self-test fixture missing control capture boundary in {adapter_path}")
            raw_lines[control_store], raw_lines[control_publish] = (
                raw_lines[control_publish], raw_lines[control_store])
            mutated_path = pathlib.Path(directory) / f"capture-order-mutation-{index}.asm"
            mutated_path.write_text("".join(raw_lines), encoding="utf-8")
            try:
                check_adapter(mutated_path)
            except SystemExit:
                continue
            fail(f"source guard accepted early control-state publication in {adapter_path}")


def main() -> None:
    if len(sys.argv) != 5:
        fail("usage: amd64_transition_source_tests.py GAS_IMAGE MASM_IMAGE GAS_ADAPTER MASM_ADAPTER")
    gas = pathlib.Path(sys.argv[1])
    masm = pathlib.Path(sys.argv[2])
    gas_adapter = pathlib.Path(sys.argv[3])
    masm_adapter = pathlib.Path(sys.argv[4])
    if not all(path.is_file() for path in (gas, masm, gas_adapter, masm_adapter)):
        fail("both transition images and both native adapters must exist")
    check_normalization()
    check_gas(gas)
    check_masm(masm)
    check_adapter(gas_adapter)
    check_adapter(masm_adapter)
    check_abi_assertion_parity(gas_adapter, masm_adapter)
    check_abi_parity_mutations(gas_adapter, masm_adapter)
    check_rejects_mutations(gas, masm, gas_adapter, masm_adapter)


if __name__ == "__main__":
    main()
