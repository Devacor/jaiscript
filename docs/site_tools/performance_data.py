"""performance.json, the numbers and the row texts of the performance page: how the tools here read, write and compare it.

A table's row has an id, a name, one plain sentence (what), the name its measurement has in the logs (log), its sources and
its times by column. A column's key is one of COLUMNS; a table lists the ones it shows, five at most with the names.
"""

import json
import math
import pathlib
import re

HERE = pathlib.Path(__file__).resolve().parent
DATA = HERE / "performance.json"
SITE = HERE.parent / "site"
PAGE = SITE / "performance" / "index.html"

COLUMNS = {"lua": "Lua 5.4", "jai": "JaiScript", "first": "JaiScript, first run", "workers": "JaiScript, 8 cores", "untyped": "with var",
           "squirrel": "Squirrel 3.2", "chaiscript": "ChaiScript 6.1", "python": "Python 3"}
OWN = ("jai", "first", "workers", "untyped")   # JaiScript's own columns: each cell says how it stands against Lua


def read():
    return json.loads(DATA.read_text(encoding="utf-8"))


def write(data):
    text = json.dumps(data, indent="\t", ensure_ascii=False)
    text = re.sub(r'(?<="times": )\{[^{}]*\}|(?<="source": )\{[^{}]*\}|(?<="columns": )\[[^\[\]]*\]',
                  lambda m: re.sub(r"\s*\n\s*", " ", m.group(0)).replace("{ ", "{").replace(" }", "}").replace("[ ", "[").replace(" ]", "]"), text)
    DATA.write_text(text + "\n", encoding="utf-8", newline="\n")


def ratio(row, column="jai"):
    """JaiScript's time over Lua's, or None where one of them was not measured."""
    times = row["times"]
    return times[column] / times["lua"] if times.get(column) and times.get("lua") else None


def average(rows, column="jai"):
    """The geometric mean of the rows' ratios."""
    ratios = [r for r in (ratio(row, column) for row in rows) if r]
    return math.exp(sum(map(math.log, ratios)) / len(ratios)) if ratios else None
