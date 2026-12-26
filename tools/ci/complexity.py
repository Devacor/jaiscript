#!/usr/bin/env python3
"""The complexity ratchet: the numbers that say how much machinery the VM holds, from the source tree.

    python tools/ci/complexity.py                          # print the table: row, value, baseline, delta
    python tools/ci/complexity.py --map jaiscript.map      # also the hot-loop function sizes from an MSVC LTCG /MAP
    python tools/ci/complexity.py --check                  # the table; every row that grew is marked; exits 0
    python tools/ci/complexity.py --check --strict         # growth in the strict rows (opcodes, lane, vocabularies, map) exits 1
    python tools/ci/complexity.py --write-baseline         # write tools/ci/complexity_baseline.json from this tree
    python tools/ci/complexity.py --selftest               # the counters' own checks

Deterministic: no timing, no network, standard library only. Every row names its pattern below; a count is of the text
as it stands (comments are not stripped unless a row says so). The rows:

  opcodes.*               names declared in `enum class opcode` (comments stripped): total and by prefix
                          (op_t_, op_d_, everything else is general)
  lane.run_dispatch_cases distinct `case opcode::X:` labels directly in run_dispatch_loop's first `switch (op)`
  vocab.cell_counters     `<name> = 0` members of `struct cell_counters` in jaiscript_fwd.hpp
  vocab.tuning_thresholds how many of TUNING_CONSTANTS have a definition (`<name> = <value>`) in include/ or source/implementation/
  shape.*                 occurrences of `node_type::`, `.op ==/!= opcode::` and `code.back()` per file
  size.*                  lines (newline count) and bytes: the library (every C++ file under include/ and source/ but
                          source/tests/ and source/interpreter/), the VM (vm/ in both), type_checker.cpp, parallel_transform.cpp
  fn.*                    the longest functions, lines: an unindented line `...Class::name(` to the next line that starts with `}`
                          (tools/fnsizes.awk's rule) over the VM's two big files, type_checker.cpp and parallel_transform.cpp
  map.*                   bytes of a function in the LTCG map: its address to the next symbol's in the code section
  switch.run_dispatch_margin  4 x run_dispatch_loop's case labels minus the span of their opcode values (explicit enumerator
                          values honored): tracks switch density and table lowering in MSVC; --check names a change of sign from
                          the baseline's, --strict fails it
  form.run_dispatch_homes with --map, the registers run_dispatch_loop<false>'s prologue copies `this`, `ctx` and `fr` into, read
                          from the image beside the map (jaiscript.exe); --check marks a change from the baseline's "forms",
                          --strict fails it
  form.backend_layout     with --map, the line the runner beside the map prints for --vm-layout: vm_compiler's and vm_backend's sizes
                          and where the backend's run state starts, which sits behind the compiler, so a compile-time member moves
                          every hot field; --check marks a change from the baseline's "forms", --strict fails it
"""

import argparse
import json
import pathlib
import re
import struct
import subprocess
import sys

ROOT = pathlib.Path(__file__).resolve().parent.parent.parent
BASELINE = pathlib.Path(__file__).resolve().parent / "complexity_baseline.json"
NOT_MEASURED = "not measured"

OPCODE_HPP = "include/jaiscript/vm/opcode.hpp"
VM_BACKEND_CPP = "source/implementation/vm/vm_backend.cpp"
VM_COMPILER_CPP = "source/implementation/vm/vm_compiler.cpp"
FWD_HPP = "include/jaiscript/jaiscript_fwd.hpp"
CHECKER_CPP = "source/implementation/type_checker.cpp"
PARALLEL_CPP = "source/implementation/parallel_transform.cpp"
FUNCTION_FILES = (VM_BACKEND_CPP, VM_COMPILER_CPP, CHECKER_CPP, PARALLEL_CPP)
CPP_SUFFIXES = {".hpp", ".hh", ".hxx", ".h", ".inl", ".ipp", ".cpp", ".cc", ".cxx", ".c"}
LARGEST_FUNCTIONS = 12

# The tuning thresholds, each a cliff by construction
TUNING_CONSTANTS = (
    "k_inline_max_nodes", "k_inline_max_tree", "k_inline_call_max_nodes", "k_inline_max_hoists",
    "k_lead_max_nodes", "k_lead_max_sites",
    "k_lift_temp_limit", "k_max_fused_subscript_depth", "k_max_chain_ext",
)

# (row, how to find the symbol in a map): mangled-name prefixes; a template argument 0 is $0A@, 1 is $00
MAP_FUNCTIONS = (
    ("map.exec_extended", r"^\?exec_extended@vm_backend@"),
    ("map.return_with_result", r"^\?return_with_result@vm_backend@"),
    ("map.run_dispatch_loop_0", r"^\?\?\$run_dispatch_loop@\$0A@@vm_backend@"),
    ("map.run_dispatch_loop_1", r"^\?\?\$run_dispatch_loop@\$00@vm_backend@"),
)

STRICT_PREFIXES = ("opcodes.", "lane.", "vocab.", "map.")


def read_text(root, relative):
    return (root / relative).read_bytes().decode("utf-8", "replace")


def strip_line_comments(text):
    return re.sub(r"//[^\n]*", "", text)


def strip_comments(text):
    return re.sub(r"/\*.*?\*/", "", strip_line_comments(text), flags=re.S)


def function_body(text, signature):
    """The lines of the function whose unindented definition line contains signature, to its closing `}` at column 0."""
    lines = text.split("\n")
    for index, line in enumerate(lines):
        if line and not line[0].isspace() and signature in line and line.rstrip().endswith("{"):
            for end in range(index + 1, len(lines)):
                if lines[end].startswith("}"):
                    return lines[index:end + 1]
    return None


def opcode_names(root):
    text = read_text(root, OPCODE_HPP)
    start = text.index("enum class opcode")
    body = strip_comments(text[start:text.index("};", start)])
    return re.findall(r"\b(op_\w+)\b", body)


def opcode_rows(root):
    names = opcode_names(root)
    rows = {"opcodes.total": len(names)}
    families = {"opcodes.t": "op_t_", "opcodes.d": "op_d_"}
    rest = list(names)
    for row, prefix in families.items():
        mine = [name for name in names if name.startswith(prefix)]
        rows[row] = len(mine)
        rest = [name for name in rest if not name.startswith(prefix)]
    rows["opcodes.general"] = len(rest)
    return rows, {"opcodes.total": sorted(names)}


def blank_literals(line):
    line = re.sub(r"//.*", "", line)
    line = re.sub(r'"(?:\\.|[^"\\])*"', '""', line)
    return re.sub(r"'(?:\\.|[^'\\])*'", "''", line)


def run_dispatch_case_labels(root):
    body = function_body(read_text(root, VM_BACKEND_CPP), "vm_backend::run_dispatch_loop(")
    if body is None:
        return None
    depth = 0
    start = None
    labels = []
    for line in body:
        code = blank_literals(line)
        if start is None and re.search(r"switch \(op\) \{", code):
            start = depth
        if start is not None and depth == start + 1:
            labels += re.findall(r"case opcode::(\w+):", line)
        depth += code.count("{") - code.count("}")
        if start is not None and depth <= start:
            break
    return sorted(set(labels))


def opcode_values(root):
    return enum_values(read_text(root, OPCODE_HPP))


def enum_values(text):
    start = text.index("enum class opcode")
    values, value = {}, 0
    for name, literal in re.findall(r"\b(op_\w+)\b(?:\s*=\s*(\w+))?", strip_comments(text[start:text.index("};", start)])):
        value = int(literal, 0) if literal else value
        values[name] = value
        value += 1
    return values


def switch_margin(root, labels):
    order = opcode_values(root)
    values = [order[label] for label in labels if label in order]
    return 4 * len(values) - (max(values) - min(values) + 1)


def lane_rows(root):
    labels = run_dispatch_case_labels(root)
    result = {}
    members = {}
    if labels is not None:
        result["lane.run_dispatch_cases"] = len(labels)
        members["lane.run_dispatch_cases"] = labels
        result["switch.run_dispatch_margin"] = switch_margin(root, labels)
    return result, members



def cell_counters(root):
    text = read_text(root, FWD_HPP)
    start = text.index("struct cell_counters")
    body = strip_line_comments(text[start:text.index("};", start)])
    return sorted(re.findall(r"\b(\w+)\s*=\s*0\b", body))


def tuning_constants(root):
    found = []
    sources = [p for sub in ("include", "source/implementation") for p in sorted((root / sub).rglob("*"))
               if p.suffix in CPP_SUFFIXES]
    texts = [strip_line_comments(p.read_bytes().decode("utf-8", "replace")) for p in sources]
    for name in TUNING_CONSTANTS:
        pattern = re.compile(r"\b" + name + r"\b\s*=\s*[^=]")
        if any(pattern.search(text) for text in texts):
            found.append(name)
    return found


def vocabulary_rows(root):
    lists = {
        "vocab.cell_counters": cell_counters(root),
        "vocab.tuning_thresholds": tuning_constants(root),
    }
    return {row: len(items) for row, items in lists.items()}, lists


def count_in(root, relative, pattern):
    return len(re.findall(pattern, read_text(root, relative)))


def shape_rows(root):
    rows = {}
    files = (("vm_compiler", VM_COMPILER_CPP), ("vm_backend", VM_BACKEND_CPP),
             ("type_checker", CHECKER_CPP), ("parallel_transform", PARALLEL_CPP))
    for label, relative in files:
        rows["shape.node_type." + label] = count_in(root, relative, r"node_type::")
    for label, relative in (("vm_compiler", VM_COMPILER_CPP), ("vm_backend", VM_BACKEND_CPP)):
        rows["shape.op_opcode." + label] = count_in(root, relative, r"\.op (?:==|!=) opcode::")
        rows["shape.code_back." + label] = count_in(root, relative, r"code\.back\(\)")
    return rows


def sizes_of(root, relatives):
    lines = 0
    size = 0
    for relative in relatives:
        data = (root / relative).read_bytes()
        lines += data.count(b"\n")
        size += len(data)
    return lines, size


def cpp_files_under(root, subdirectories, excluded_prefixes=()):
    result = []
    for sub in subdirectories:
        for path in sorted((root / sub).rglob("*")):
            relative = path.relative_to(root).as_posix()
            if path.is_file() and path.suffix in CPP_SUFFIXES and not relative.startswith(excluded_prefixes):
                result.append(relative)
    return result


def size_rows(root):
    rows = {}
    units = (
        ("library", cpp_files_under(root, ("include", "source"), ("source/tests/", "source/interpreter/"))),
        ("vm", [r for r in cpp_files_under(root, ("include/jaiscript/vm", "source/implementation/vm"))]),
        ("vm_backend_cpp", [VM_BACKEND_CPP]),
        ("vm_compiler_cpp", [VM_COMPILER_CPP]),
        ("checker", [CHECKER_CPP]),
        ("parallel_transform", [PARALLEL_CPP]),
    )
    for label, files in units:
        lines, size = sizes_of(root, files)
        rows["size." + label + ".lines"] = lines
        rows["size." + label + ".bytes"] = size
    return rows


def function_sizes(text):
    """fnsizes.awk's rule: [(lines, name)] of each unindented `...::name(` definition to the next `}` at column 0."""
    result = []
    pattern = re.compile(r"^[A-Za-z].*[a-z_]+::[a-z_0-9~]+\(")
    start = None
    name = None
    for number, line in enumerate(text.split("\n")):
        if start is None and pattern.match(line):
            name = re.sub(r"\(.*", "", line).split("::")[-1]
            start = number
        if start is not None and line.startswith("}"):
            result.append((number - start + 1, name))
            start = None
    return result


def function_rows(root):
    best = {}
    for relative in FUNCTION_FILES:
        for lines, name in function_sizes(read_text(root, relative)):
            if lines > best.get(name, 0):
                best[name] = lines
    largest = sorted(best.items(), key=lambda item: (-item[1], item[0]))[:LARGEST_FUNCTIONS]
    return {"fn." + name: lines for name, lines in largest}


def map_function_sizes(map_path):
    entries = {}
    pattern = re.compile(r"^ 0001:([0-9a-f]{8})\s+(\S+)\s+[0-9a-f]{16}")
    with open(map_path, "r", encoding="utf-8", errors="replace") as handle:
        for line in handle:
            match = pattern.match(line)
            if match:
                entries.setdefault(int(match.group(1), 16), []).append(match.group(2))
    offsets = sorted(entries)
    rows = {}
    for row, mangled in MAP_FUNCTIONS:
        regex = re.compile(mangled)
        for position, offset in enumerate(offsets[:-1]):
            if any(regex.match(name) for name in entries[offset]):
                rows[row] = offsets[position + 1] - offset
                break
    return rows


REGISTERS = ("rax", "rcx", "rdx", "rbx", "rsp", "rbp", "rsi", "rdi", "r8", "r9", "r10", "r11", "r12", "r13", "r14", "r15")


def run_dispatch_homes(map_path):
    """run_dispatch_loop<false>'s prologue in the image beside the map: the registers `this` (rcx), `ctx` (rdx) and `fr` ([rax]) are loaded into after `sub rsp`"""
    image = pathlib.Path(map_path).with_suffix(".exe")
    if not image.exists():
        image = pathlib.Path(map_path).with_name("jaiscript_map.exe")
    text = pathlib.Path(map_path).read_text(encoding="utf-8", errors="replace")
    found = re.search(r"^ 0001:[0-9a-f]{8}\s+\?\?\$run_dispatch_loop@\$0A@@vm_backend@\S*\s+([0-9a-f]{16})", text, re.M)
    base = re.search(r"Preferred load address is ([0-9a-fA-F]+)", text)
    if not image.exists() or not found or not base:
        return None
    address = int(found.group(1), 16) - int(base.group(1), 16)
    data = image.read_bytes()
    pe = struct.unpack_from("<I", data, 0x3C)[0]
    sections, optional = struct.unpack_from("<H", data, pe + 6)[0], struct.unpack_from("<H", data, pe + 20)[0]
    for index in range(sections):
        size, start, _, raw = struct.unpack_from("<IIII", data, pe + 24 + optional + 40 * index + 8)
        if start <= address < start + size:
            code = data[raw + address - start:raw + address - start + 128]
            at = code.find(b"\x48\x81\xec") + 7
            homes = {}
            frame_reg = "stack"
            for i in range(at, at + 32):
                if code[i] in (0x48, 0x4C) and code[i + 1] == 0x8B and code[i + 2] >= 0xC0 and code[i + 2] & 7 in (1, 2):
                    homes.setdefault(code[i + 2] & 7, REGISTERS[(code[i] >> 2 & 1) * 8 + (code[i + 2] >> 3 & 7)])
                if frame_reg == "stack" and code[i] in (0x48, 0x4C) and code[i + 1] == 0x8B and (code[i + 2] & 0xC7) == 0x00:
                    frame_reg = REGISTERS[(code[i] >> 2 & 1) * 8 + (code[i + 2] >> 3 & 7)]
            return f"this {homes.get(1, 'stack')}, ctx {homes.get(2, 'stack')}, frame {frame_reg}"
    return None


def backend_layout(map_path):
    image = pathlib.Path(map_path).with_suffix(".exe")
    if not image.exists():
        image = pathlib.Path(map_path).with_name("jaiscript_map.exe")
    if not image.exists():
        return None
    try:
        line = subprocess.run([str(image), "--vm-layout"], capture_output=True, text=True, timeout=60).stdout.strip()
    except (OSError, subprocess.SubprocessError):
        return None
    return line or None


FORMS = ("run_dispatch_homes", "backend_layout")


def measured_forms(map_path):
    return {"run_dispatch_homes": run_dispatch_homes(map_path), "backend_layout": backend_layout(map_path)}


def measure(root, map_path=None):
    rows = {}
    members = {}
    for part in (opcode_rows, lane_rows, vocabulary_rows):
        values, detail = part(root)
        rows.update(values)
        members.update(detail)
    rows.update(shape_rows(root))
    rows.update(size_rows(root))
    rows.update(function_rows(root))
    if map_path:
        rows.update(map_function_sizes(map_path))
    return rows, members


def current_commit(root):
    try:
        return subprocess.run(["git", "-C", str(root), "rev-parse", "HEAD"], capture_output=True, text=True, check=True).stdout.strip()
    except (OSError, subprocess.CalledProcessError):
        return ""


def load_baseline():
    if not BASELINE.exists():
        return {"rows": {}, "members": {}}
    return json.loads(BASELINE.read_text(encoding="utf-8"))


def write_baseline(root, rows, members, previous, forms=None):
    kept = dict(rows)
    if not any(row.startswith("map.") for row in kept):
        for row, _ in MAP_FUNCTIONS:
            if row in previous.get("rows", {}):
                kept[row] = previous["rows"][row]
    merged_forms = {**previous.get("forms", {}), **{form: value for form, value in (forms or {}).items() if value}}
    document = {
        "commit": current_commit(root),
        "map_baseline": previous.get("map_baseline", ""),
        "forms": {form: merged_forms[form] for form in FORMS if form in merged_forms},
        "rows": kept,
        "members": members,
    }
    BASELINE.write_text(json.dumps(document, indent=2, sort_keys=True) + "\n", encoding="utf-8", newline="\n")


def is_strict(row):
    return row.startswith(STRICT_PREFIXES)


def table(rows, baseline, map_measured):
    names = sorted(set(rows) | set(baseline))
    lines = [("row", "value", "baseline", "delta", "")]
    grew = []
    for name in names:
        value = rows.get(name)
        base = baseline.get(name)
        if value is None:
            shown = NOT_MEASURED
        else:
            shown = f"{value:,}"
        base_shown = "-" if base is None else f"{base:,}"
        mark = ""
        delta = ""
        if value is not None and base is not None:
            delta = f"{value - base:+,}" if value != base else "0"
            if value > base:
                mark = "GREW"
                grew.append(name)
        elif value is not None:
            delta = "new"
        lines.append((name, shown, base_shown, delta, mark))
    widths = [max(len(line[column]) for line in lines) for column in range(4)]
    out = []
    for name, value, base, delta, mark in lines:
        out.append(f"{name:<{widths[0]}}  {value:>{widths[1]}}  {base:>{widths[2]}}  {delta:>{widths[3]}}  {mark}".rstrip())
    return out, grew


def report_new_members(grew, members, base_members):
    out = []
    for row in grew:
        if row in members and row in base_members:
            added = sorted(set(members[row]) - set(base_members[row]))
            if added:
                out.append(f"  {row}: new {', '.join(added)}")
    return out


def selftest():
    sample = "int a::b(int x) {\n\treturn x;\n}\nvoid c::d() {\n}\n"
    assert function_sizes(sample) == [(3, "b"), (2, "d")], function_sizes(sample)
    assert blank_literals("case '{': f(\"}\"); // {") == "case '': f(\"\"); ", blank_literals("case '{': f(\"}\"); // {")
    text = "op_status vm_backend::run_dispatch_loop(dispatch_ctx& ctx) {\n\tswitch (op) {\n\tcase opcode::op_a: case opcode::op_b: {\n\t\tswitch (x) { case opcode::op_z: break; }\n\t}\n\t}\n}\n"
    assert function_body(text, "vm_backend::run_dispatch_loop(")[0].startswith("op_status")
    assert re.match(dict(MAP_FUNCTIONS)["map.run_dispatch_loop_0"], "??$run_dispatch_loop@$0A@@vm_backend@vm@jai@@AEAA")
    assert re.match(dict(MAP_FUNCTIONS)["map.run_dispatch_loop_1"], "??$run_dispatch_loop@$00@vm_backend@vm@jai@@AEAA")
    assert not re.match(dict(MAP_FUNCTIONS)["map.run_dispatch_loop_0"], "??$run_dispatch_loop@$00@vm_backend@vm@jai@@AEAA")
    assert enum_values("enum class opcode : uint16_t {\n    op_a, // op_z\n    op_b = 0x10, op_c,\n};\n") == {"op_a": 0, "op_b": 16, "op_c": 17}
    print("complexity selftest: ok")


def main():
    parser = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    parser.add_argument("--map", dest="map_path", help="an MSVC LTCG /MAP file: adds the hot-loop function sizes")
    parser.add_argument("--check", action="store_true", help="compare against the baseline; mark every row that grew; exit 0")
    parser.add_argument("--strict", action="store_true", help="with --check: growth in opcodes, lane, vocab and map rows exits 1")
    parser.add_argument("--write-baseline", action="store_true", help="write complexity_baseline.json from this tree")
    parser.add_argument("--selftest", action="store_true")
    parser.add_argument("--root", default=str(ROOT), help="the package root to measure (default: this one)")
    args = parser.parse_args()
    if args.selftest:
        selftest()
        return 0
    root = pathlib.Path(args.root)
    rows, members = measure(root, args.map_path)
    previous = load_baseline()
    if args.write_baseline:
        write_baseline(root, rows, members, previous, measured_forms(args.map_path) if args.map_path else None)
        print(f"wrote {BASELINE}")
        return 0
    baseline = previous.get("rows", {})
    lines, grew = table(rows, baseline, bool(args.map_path))
    print("\n".join(lines))
    if not args.map_path:
        print("map.* rows: pass --map <jaiscript.map> to measure them")
    if args.check:
        if grew:
            print(f"grew: {len(grew)} row(s): {', '.join(grew)}")
            for line in report_new_members(grew, members, previous.get("members", {})):
                print(line)
        else:
            print("no row grew")
        margin, base_margin = rows.get("switch.run_dispatch_margin"), baseline.get("switch.run_dispatch_margin")
        crossed = margin is not None and base_margin is not None and (margin >= 0) != (base_margin >= 0)
        if crossed:
            print(f"switch.run_dispatch_margin crosses 0 ({base_margin:+} -> {margin:+}): MSVC lowers run_dispatch_loop's switch the other way and moves its registers")
        forms, base_forms = measured_forms(args.map_path) if args.map_path else {}, previous.get("forms", {})
        moved = [form for form in FORMS if forms.get(form) is not None and base_forms.get(form) is not None and forms[form] != base_forms[form]]
        for form in FORMS:
            print(f"form.{form}: {forms.get(form) or 'not measured'} (baseline {base_forms.get(form) or '-'}){'  MOVED' if form in moved else ''}")
        strict_grew = [row for row in grew if is_strict(row)]
        if args.strict and strict_grew:
            print(f"strict: {', '.join(strict_grew)} grew")
        if args.strict and moved:
            print(f"strict: {', '.join('form.' + form for form in moved)} moved")
        if args.strict and (strict_grew or crossed or moved):
            return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
