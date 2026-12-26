#!/usr/bin/env python3
"""Put the numbers of a measurement into performance.json; build_performance.py writes them into the pages.

    python site_tools/import_performance.py LOG_FOLDER [--also FILE ...] [--runner PATH]

Every .txt and .log in the folder is read, and a row takes the numbers its "log" name has there; a row the folder does not name keeps
the ones it has, and both are listed. The forms, by what a line looks like:

  metric   js060 min  now min  lua min ...    a header; below it a row is a name and one time a column (- where there is none).
                                              JaiScript's column is "now" or "jai"; a kernel's NAME_dyn is its "with var" time
  NAME lua=1.0 jai=2.0 first=2.1 ...          one time a column: programs/run.py and embedding/run.py of the comparisons, and minute.txt,
                                              the seconds of one minute of each game (workers= for eight cores)
  JaiScript - NAME, 1000 calls: 528uS/iteration, and Lua(sol2) - NAME ...  comparison_benchmarks

--also reads a log that lies elsewhere the same way. --runner PATH also times the page's fast and slow samples on that runner,
which takes ten seconds. The date the page gives is the one in the folder's name (log_20261223_1604).
"""

import argparse
import datetime
import pathlib
import re
import subprocess
import sys
import tempfile

import performance_data as data
import run_samples

PROGRAM_FILES = "programs"   # their names are "program:NAME"; those of any other file are "FILE:NAME"
HOST = re.compile(r"^\s*(JaiScript|Lua\(sol2\)) - (.+?), 1000 calls: ([\d.]+)uS/iteration", re.M)


def number(text):
    return None if text == "-" else float(text)


def read_log(path, found):
    """found[log name][column] = time, from one file."""
    text = path.read_text(encoding="utf-8", errors="replace")
    columns = None
    for line in text.splitlines():
        if line.startswith("metric"):
            columns = re.findall(r"(\S+) min", line)
            continue
        fields = re.match(r"^(\S+) ((?:\w+=\S+ ?)+)", line)
        if fields:
            prefix = "program" if path.stem.startswith(PROGRAM_FILES) else path.stem
            times = dict(pair.split("=") for pair in fields.group(2).split())
            found.setdefault("%s:%s" % (prefix, fields.group(1)), {}).update({key: float(value) for key, value in times.items()})
            continue
        if columns and not line.startswith(("geomean", "ratios", "NOTE")):
            row = re.match(r"^(\S+(?: \S+)*?)\s+((?:(?:[\d.]+|-)\s+){%d})" % len(columns), line)
            if row:
                times = dict(zip(columns, map(number, row.group(2).split())))
                name, own = row.group(1), times.get("now", times.get("jai"))
                if name.endswith("_dyn"):
                    found.setdefault(name[:-4], {})["untyped"] = own
                else:
                    found.setdefault(name, {}).update({key: value for key, value in (("lua", times.get("lua")), ("jai", own)) if value})
    for side, name, us in HOST.findall(text):   # 1000 calls a benchmark iteration
        found.setdefault("host:" + name, {})["jai" if side == "JaiScript" else "lua"] = float(us) / 1000


def time_samples(runner):
    """The page's samples marked data-timing: the milliseconds each prints, the least of three runs."""
    result = {}
    blocks = run_samples.page_blocks(data.PAGE.read_text(encoding="utf-8"))
    with tempfile.TemporaryDirectory() as folder:
        for block in blocks:
            if block.get("support"):
                (pathlib.Path(folder) / block["name"]).write_text(block["code"], encoding="utf-8")
        for block in blocks:
            name = block["attrs"].get("data-timing")
            if not name:
                continue
            sample = pathlib.Path(folder) / "sample.jai"
            sample.write_text(block["code"], encoding="utf-8")
            runs = [subprocess.run([str(runner), "--no-pause", sample.name], cwd=folder, capture_output=True, text=True).stdout for _ in range(3)]
            result[name] = min(float(re.search(r"([\d.]+) ms", run).group(1)) for run in runs)
            print("  %s: %.2f ms" % (name, result[name]))
    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("folder", type=pathlib.Path)
    parser.add_argument("--also", type=pathlib.Path, action="append", default=[])
    parser.add_argument("--runner", type=pathlib.Path)
    args = parser.parse_args()

    found = {}
    files = sorted(path for path in args.folder.iterdir() if path.suffix in (".txt", ".log")) + args.also
    for path in files:
        if path.stem != "about":
            read_log(path, found)

    page = data.read()
    kept = []
    for table in page["tables"]:
        for row in table["rows"]:
            times = found.pop(row["log"], None)
            if times:
                row["times"].update(times)
            for column in ["lua"] + [c for c in table["columns"] if c in data.OWN]:
                if not times or column not in times:
                    kept.append("%s %s%s" % (row["log"], column, "" if row["times"].get(column) else " (no number at all)"))
    dated = re.search(r"(\d{4})(\d\d)(\d\d)", args.folder.resolve().name)
    if dated:
        page["about"]["measured"] = datetime.date(*map(int, dated.groups())).strftime("%d %B %Y").lstrip("0")
    else:
        print("no date in the folder's name: the page keeps " + page["about"]["measured"])
    version = re.search(r"^\s*VERSION (\d+\.\d+\.\d+)", (data.HERE.parents[1] / "CMakeLists.txt").read_text(encoding="utf-8"), re.M)
    page["about"]["jaiscript"] = version.group(1)
    if args.runner:
        page["samples"].update(time_samples(args.runner.resolve()))
    data.write(page)

    print("from %d files" % len(files))
    if kept:
        print("not in them, so left as it was:\n  " + "\n  ".join(kept))
    if found:
        print("in them, but no row's: " + ", ".join(sorted(found)))
    return 0


if __name__ == "__main__":
    sys.exit(main())
