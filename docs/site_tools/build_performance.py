#!/usr/bin/env python3
"""Write performance.json into the site: the tables, the numbers in the prose, and the sources the tables' rows open.

    python site_tools/build_performance.py [--check]

A new measurement is two commands: import_performance.py puts its numbers into performance.json, this writes them out (and
the search index, whose text has them too).

  performance/index.html   each table between <!-- table: ID --> and <!-- /table -->; the time under each sample marked
                           data-timing="NAME" (performance.json's samples)
  any page                 the text of <span data-perf="KEY">, and the colour of a tile marked data-step="KEY": see fact()
  performance/sources/     the two sides of each row, copied from the comparison project beside or around this tree (or $JAISCRIPT_COMPARISONS)

A cell gives the time and how it stands against Lua, in words and in a colour: STEPS. --check writes nothing, and exits 1
when anything is not what this would write; where the comparisons are not beside the tree, it wants only that the files exist.
"""

import argparse
import html
import os
import pathlib
import re
import subprocess
import sys

import performance_data as data


def find_comparisons():
    """The folder that holds statements/statements.jai: the one around this tree or one beside it; None when there is neither."""
    if "JAISCRIPT_COMPARISONS" in os.environ:
        return pathlib.Path(os.environ["JAISCRIPT_COMPARISONS"])
    around = data.HERE.parents[2]
    found = [folder for folder in [around, *sorted(around.iterdir())] if os.path.isfile(folder / "statements/statements.jai")]
    return found[0] if found else None


COMPARISONS = find_comparisons()
SOURCES = data.PAGE.parent / "sources"
PASSES = "10000000"   # of a statement's loop, in the copy a reader runs
PROFILE = 'include "profile.jai";\n'

STEPS = ((0.5, "best"), (0.95, "better"), (1.05, "even"), (1.5, "worse"), (float("inf"), "worst"))   # of Lua's time, at most
TABLE_RE = re.compile(r"(<!-- table: (\w+) -->\n).*?(<!-- /table -->)", re.S)
FACT_RE = re.compile(r'(<span data-perf="([^"]+)"[^>]*>)[^<]*(</span>)')
TILE_RE = re.compile(r'(class="receipt perf-tile)[^"]*(" data-step="([^"]+)")')
TIMING_RE = re.compile(r'(data-timing="([^"]+)".*?<div class="codeblock cb-output">.*?<code class="lang-output">)[^<]*(</code>)', re.S)


def step(ratio):
    return next(name for limit, name in STEPS if ratio <= limit)


def factor(ratio):
    times = max(ratio, 1 / ratio)
    return "%.1f×" % times if times < 9.95 else "%.0f×" % times


def words(ratio, less_and_more=("faster", "slower")):
    return "even" if step(ratio) == "even" else "%s %s" % (factor(ratio), less_and_more[ratio > 1])


def amount(value, unit=""):
    whole = value >= 99.95 or (value >= 10 and value == int(value))   # Lua's clock counts whole milliseconds
    digits = "%.0f" if whole else "%.1f" if value >= 9.995 else "%.2f"
    return digits % value + ("&nbsp;" + unit if unit else "")


# ---------------------------------------------------------------- the numbers in the prose

def fact(page, key):
    """A KEY's text: about.NAME; sample.NAME; or ROWS.COLUMN with an optional :words, :Words (the first letter large),
    :step, or :slower (the factor, in a sentence that says so). ROWS is TABLE/ROW, or
    tables joined by +, whose average, best, worst and count can be asked for (programs+whole.average), or the average
    of another column (games.workers)."""
    head, _, rest = key.partition(".")
    if head == "about":
        value = page["about"][rest]
        return value
    if head == "sample":
        return amount(page["samples"][rest], "ms")
    tables = {table["id"]: table for table in page["tables"]}
    column, _, form = rest.partition(":")
    if "/" in head:
        table, name = head.split("/")
        row = next(row for row in tables[table]["rows"] if row["id"] == name)
        if not form:
            return amount(row["times"][column], row.get("unit", tables[table]["unit"]))
        ratio = data.ratio(row, column)
    else:
        rows = [row for table in head.split("+") for row in tables[table]["rows"] if data.ratio(row)]
        if column == "count":
            return str(len(rows))
        ratios = [data.ratio(row) for row in rows]
        ratio = data.average(rows, column) if column in data.OWN else {"average": data.average(rows), "best": min(ratios), "worst": max(ratios)}[column]
    if form == "slower" and step(ratio) not in ("worse", "worst"):
        raise SystemExit("%s: %s now, and the sentence it stands in says JaiScript is slower" % (key, words(ratio)))
    forms = {"slower": factor(ratio), "step": step(ratio), "Words": words(ratio).capitalize()}
    return forms.get(form, words(ratio))


# ---------------------------------------------------------------- the sources

def lua_blocks(text):
    """statements.lua's functions and tables by name; an alias (T.a = T.b) by the name it stands for."""
    blocks, aliases = {}, {}
    for block in text.split("\n\n"):
        for line in block.split("\n"):
            alias = re.match(r'T(?:\.(\w+)|\["(\w+)"\]) = T(?:\.(\w+)|\["(\w+)"\])$', line)
            if alias:
                aliases[alias.group(1) or alias.group(2)] = alias.group(3) or alias.group(4)
        named = re.match(r'(?:local function (\w+)|function ([\w.:]+)|(T)\["(\w+)"\] =|local (\w+) =|(\w+) =)', block)
        if named:
            blocks["T." + named.group(4) if named.group(3) else next(g for g in named.groups() if g)] = block
    return blocks, aliases


def lua_statement(text, name):
    """The function alone, below what it calls, and a line that runs it."""
    blocks, aliases = lua_blocks(text)
    name, _, count = name.rstrip(")").partition("(")
    own = name if count else "T." + aliases.get(name, name)
    body = blocks[own]
    needs, seen = [], {own}

    def add(part):
        for need in blocks:
            used = r"\b%s\b" % re.escape(need) if ":" not in need else r":%s\(" % re.escape(need.split(":")[1])
            if need not in seen and not need.startswith("T") and re.search(used, part):
                if ":" in need and not any(b.startswith(need.split(":")[0]) for b in needs):
                    continue
                seen.add(need)
                add(blocks[need])
                needs.append(need)

    add(body)
    order = list(blocks)
    body = re.sub(r'^(?:function T\.\w+|T\["\w+"\] = function)\(', "local function run(", body)
    parts = [blocks[need] for need in sorted(needs, key=order.index)]
    return "\n\n".join(parts + [body, "print(%s(%s))" % (name if count else "run", count or PASSES)]) + "\n"


def jai_statement(text, name):
    blocks = {}
    for block in text.split("\n\n"):
        named = re.match(r"(?:class (\w+)|\w+ (\w+)(?:\(| =))", block)
        if named:
            blocks[named.group(1) or named.group(2)] = block
    name, _, count = name.rstrip(")").partition("(")
    own = name if count else "p_" + name
    body = blocks[own]
    needs = [own]

    def add(part):
        for need in blocks:
            if need not in needs and not need.startswith("p_") and need != "bench" and re.search(r"\b%s\b" % need, part):
                needs.append(need)
                add(blocks[need])

    add(body)
    needs.remove(own)
    parts = []
    for need in sorted(needs, key=list(blocks).index):   # a class keeps the methods this statement calls
        lines = blocks[need].split("\n")
        parts.append("\n".join(line for line in lines if not (method := re.match(r"\t\w+ (\w+)\(", line)) or need == name
                               or re.search(r"\b%s\(" % method.group(1), body)))
    return "\n\n".join(parts + [body.replace("p_" + name + "(", "run("), "print(%s(%s));" % (name if count else "run", count or PASSES)]) + "\n"


def published(source):
    """(the path under performance/sources/, the text) of one side of a row: a file of the comparisons, or PATH#STATEMENT."""
    path, _, statement = source.partition("#")
    text = (COMPARISONS / path).read_text(encoding="utf-8").replace("\r\n", "\n")
    if statement:
        text = (jai_statement if path.endswith(".jai") else lua_statement)(text, statement)
    if PROFILE in text:   # one file that runs alone
        text = text.replace(PROFILE, (COMPARISONS / "kernels/jai/profile.jai").read_text(encoding="utf-8").replace("\r\n", "\n"))
    return published_path(source), text


def published_path(source):
    path, _, statement = source.partition("#")
    file = pathlib.PurePosixPath(path)
    return "%s/%s.txt" % (file.parts[0], statement.partition("(")[0] + file.suffix if statement else file.name)


def linked(source):
    return source if source.startswith("https://") else "sources/" + published_path(source)


# ---------------------------------------------------------------- the tables

def cell(row, column, unit):
    value = row["times"].get(column)
    if value is None:
        return '<td class="perf-none">%s</td>' % row.get("absent", {}).get(column, "&ndash;")
    shown = "<b>%s</b>" % amount(value, row.get("unit", unit))
    ratio = data.ratio(row, column) if column in data.OWN else None
    if ratio is None:
        return "<td>%s</td>" % shown
    return '<td class="perf-%s">%s <small>%s</small></td>' % (step(ratio), shown, words(ratio, row.get("words", ("faster", "slower"))))


def row_name(table, row):
    links = {side: linked(source) for side, source in row["source"].items()}
    sides = "".join(' data-%s="%s"' % (side, link) for side, link in links.items())
    about = "%s-%s-what" % (table["id"], row["id"])
    return ('<th scope="row"><a class="perf-name" href="%s"%s aria-describedby="%s">%s</a><span class="perf-what" role="tooltip" id="%s">%s</span></th>'
            % (next(iter(links.values())), sides, about, html.escape(row["name"]), about, html.escape(row["what"], quote=False)))


def rows_table(table, rows, average):
    headings = {**data.COLUMNS, **table.get("headings", {})}
    out = ['<table class="perf-table">',
           "<thead><tr><th scope=\"col\">%s</th>%s</tr></thead>" % (table.get("first_column", "Program"), "".join(
               '<th scope="col">%s</th>' % headings[column] for column in table["columns"])),
           "<tbody>"]
    for row in rows:
        out.append("<tr>%s%s</tr>" % (row_name(table, row), "".join(cell(row, column, table["unit"]) for column in table["columns"])))
    out.append("</tbody>")
    if average:
        cells = []
        for column in table["columns"]:
            whole = all(row["times"].get(column) for row in table["rows"] if data.ratio(row))   # an average of all rows or none
            ratio = data.average(table["rows"], column) if column in data.OWN and whole else None
            cells.append('<td class="perf-%s"><b>%s</b></td>' % (step(ratio), words(ratio)) if ratio else "<td></td>")
        out.append('<tfoot><tr><th scope="row">Average</th>%s</tr></tfoot>' % "".join(cells))
    out.append("</table>")
    return out


def table_html(table):
    assert len(table["columns"]) <= 4, "%s: a table has at most five columns" % table["id"]
    rows = table["rows"]
    if table.get("sorted"):
        rows = sorted(rows, key=lambda row: data.ratio(row) or 1)
    first = [row for row in rows if row.get("first")] or rows
    more = [row for row in rows if row not in first]
    out = ['<h3 id="%s">%s<a class="hlink" href="#%s" aria-label="link">&#8203;</a></h3>' % (table["id"], table["heading"], table["id"]),
           "<p>%s</p>" % table["note"]]
    out += rows_table(table, first, table.get("average", True))
    if more:
        out.append('<details class="perf-more"><summary>%d more, all counted in the average</summary>' % len(more))
        out += rows_table(table, more, False)
        out.append("</details>")
    return "\n".join(out) + "\n"


# ---------------------------------------------------------------- the files

def built(page):
    """{path: text}: every file this writes."""
    result = {}
    for path in sorted(data.SITE.rglob("*.html")):
        with path.open(encoding="utf-8", newline="") as handle:
            source = handle.read()
        text = source.replace("\r\n", "\n")
        if path == data.PAGE:
            tables = {table["id"]: table for table in page["tables"]}
            text = TABLE_RE.sub(lambda m: m.group(1) + table_html(tables.pop(m.group(2))) + m.group(3), text)
            if tables:
                raise SystemExit("no place in performance/index.html for: " + ", ".join(tables))
            text = TIMING_RE.sub(lambda m: m.group(1) + fact(page, "sample." + m.group(2)).replace("&nbsp;", " ") + m.group(3), text)
            text = TILE_RE.sub(lambda m: m.group(1) + " perf-" + fact(page, m.group(3) + ":step") + m.group(2), text)
        elif "data-perf=" not in text:
            continue
        text = FACT_RE.sub(lambda m: m.group(1) + fact(page, m.group(2)) + m.group(3), text)
        result[path] = text.replace("\n", "\r\n") if "\r\n" in source else text
    return result


def sources(page):
    return sorted({source for table in page["tables"] for row in table["rows"] for source in row["source"].values()
                   if not source.startswith("https://")})


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--check", action="store_true", help="report what is stale, write nothing")
    args = parser.parse_args()
    page = data.read()
    files = built(page)
    wanted = sources(page)
    stale = []
    if COMPARISONS and (COMPARISONS / "apps").is_dir():
        files.update((SOURCES / path, text) for path, text in map(published, wanted))
    else:
        stale += ["performance/sources/%s is missing" % published_path(s) for s in wanted if not (SOURCES / published_path(s)).is_file()]
    expected = {(SOURCES / published_path(source)) for source in wanted}
    extra = [path for path in SOURCES.rglob("*") if path.is_file() and path not in expected]
    for path, text in files.items():
        current = path.open(encoding="utf-8", newline="").read() if path.is_file() else None
        if path.parent != data.PAGE.parent and current is not None and path in expected:
            current = current.replace("\r\n", "\n")   # a checkout may give the copies its own line ends
        if current == text:
            continue
        stale.append(path.relative_to(data.SITE).as_posix())
        if not args.check:
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_text(text, encoding="utf-8", newline="")
    for path in extra:
        stale.append(path.relative_to(data.SITE).as_posix() + " belongs to no row")
        if not args.check:
            path.unlink()
    if args.check:
        print("\n".join("stale: " + name for name in stale) if stale else "performance tables up to date")
        return 1 if stale else 0
    print("performance: %d rows, %d sources, %d files written" % (sum(len(t["rows"]) for t in page["tables"]), len(wanted), len(stale)))
    return subprocess.call([sys.executable, str(data.HERE / "build_search_index.py")])


if __name__ == "__main__":
    sys.exit(main())
