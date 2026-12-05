#!/usr/bin/env python3
"""Texts of the Qt app (apps/qt: Windows, Linux, later Android and iOS) in English.

The texts are written in Japanese, like the macOS app: in QML I18n.t("…") or I18n.t("…%@…", [values]),
in C++ L("…") or L("…%@…", value, …). The English comes from tools/i18n/app_en.tsv (the macOS app's
texts: the same text is translated once) and tools/i18n/qt_en.tsv (texts of the Qt app only).

  python3 tools/i18n_qt.py check   # every text has English, Localization_en.inc is up to date (exit 1 if not)
  python3 tools/i18n_qt.py table   # write apps/qt/src/Localization_en.inc
  python3 tools/i18n_qt.py missing # the texts without English, as TSV lines to fill in

A Japanese text that must stay as it is (a key, a bilingual label) gets // i18n: key at the end of its line.
In C++, every Japanese literal outside such lines is a text (L() or a table such as kFrameRoles).
In QML, a Japanese literal outside I18n.t( is reported.
"""
import os
import re
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
APP = os.path.join(ROOT, "apps", "qt")
TSV_APP = os.path.join(ROOT, "tools", "i18n", "app_en.tsv")
TSV_QT = os.path.join(ROOT, "tools", "i18n", "qt_en.tsv")
TABLE = os.path.join(APP, "src", "Localization_en.inc")
JAPANESE = re.compile("[\u3000-\u303f\u3040-\u30ff\u3400-\u9fff\uff00-\uffef]")
PRINTF = re.compile(r"%(?:\d+\$)?[-+ #0]*\d*(?:\.\d+)?[dfgesxc@]")


def read_tsv(path):
    table = {}
    if os.path.exists(path):
        for n, line in enumerate(open(path, encoding="utf-8"), 1):
            line = line.rstrip("\n")
            if not line or line.startswith("#"):
                continue
            if "\t" not in line:
                raise SystemExit(f"{path}:{n}: no tab")
            ja, en = line.split("\t", 1)
            table[ja.replace("\\n", "\n").replace("\\t", "\t")] = en.replace("\\n", "\n").replace("\\t", "\t")
    return table


def tsv_esc(s):
    return s.replace("\t", "\\t").replace("\n", "\\n")


def unescape(raw):
    out, i = [], 0
    while i < len(raw):
        c = raw[i]
        if c == "\\" and i + 1 < len(raw):
            n = raw[i + 1]
            out.append({"n": "\n", "t": "\t", '"': '"', "'": "'", "\\": "\\"}.get(n, "\\" + n))
            i += 2
            continue
        out.append(c)
        i += 1
    return "".join(out)


def literals(text):
    """(start, end, value) of every "…" literal, skipping // and /* */ comments."""
    i, n = 0, len(text)
    while i < n:
        c = text[i]
        if text.startswith("//", i):
            j = text.find("\n", i)
            i = n if j < 0 else j
            continue
        if text.startswith("/*", i):
            j = text.find("*/", i + 2)
            i = n if j < 0 else j + 2
            continue
        if c in "\"'":
            j = i + 1
            while j < n and text[j] != c:
                if text[j] == "\\":
                    j += 1
                elif text[j] == "\n":
                    break
                j += 1
            yield i, j + 1, unescape(text[i + 1:j])
            i = j + 1
            continue
        i += 1


def line_of(text, pos):
    a = text.rfind("\n", 0, pos) + 1
    b = text.find("\n", pos)
    return text[a:b if b >= 0 else len(text)], text.count("\n", 0, pos) + 1


def collect():
    """{text: [where]} and the problems (Japanese literals in QML outside I18n.t)."""
    keys, problems = {}, []
    for d, _, files in os.walk(APP):
        for f in sorted(files):
            if not (f.endswith(".qml") or f.endswith(".cpp") or f.endswith(".h")):
                continue
            path = os.path.join(d, f)
            rel = os.path.relpath(path, ROOT)
            if f == "Localization_en.inc":
                continue
            text = open(path, encoding="utf-8").read()
            for start, end, value in literals(text):
                if not JAPANESE.search(value):
                    continue
                line, no = line_of(text, start)
                if "// i18n: key" in line:
                    continue
                if f.endswith(".qml"):
                    before = text[max(0, start - 9):start]
                    if not before.endswith("I18n.t("):
                        problems.append(f"{rel}:{no}: not in I18n.t(): {value!r}")
                        continue
                keys.setdefault(value, []).append(f"{rel}:{no}")
    return keys, problems


def english():
    t = read_tsv(TSV_APP)
    t.update(read_tsv(TSV_QT))
    return t


def printf_specs(s):
    return sorted(m.group(0) for m in PRINTF.finditer(s) if "$" not in m.group(0))


def c_literal(s):
    out = []
    for ch in s:
        if ch == "\\":
            out.append("\\\\")
        elif ch == '"':
            out.append('\\"')
        elif ch == "\n":
            out.append("\\n")
        elif ch == "\t":
            out.append("\\t")
        else:
            out.append(ch)
    return '"' + "".join(out) + '"'


def render(keys, table):
    lines = ["// Made by tools/i18n_qt.py table from tools/i18n/app_en.tsv and qt_en.tsv: do not edit.\n"]
    for ja in sorted(keys):
        if ja in table:
            lines.append("    {" + c_literal(ja) + ", " + c_literal(table[ja]) + "},\n")
    return "".join(lines)


def main():
    cmd = sys.argv[1] if len(sys.argv) > 1 else "check"
    keys, problems = collect()
    table = english()
    if cmd == "table":
        open(TABLE, "w", encoding="utf-8", newline="\n").write(render(keys, table))
        print(f"{TABLE}: {sum(1 for k in keys if k in table)} texts")
        return 0
    if cmd == "missing":
        for ja in sorted(keys):
            if ja not in table:
                print(tsv_esc(ja) + "\t")
        return 0
    if cmd == "check":
        bad = list(problems)
        for ja, where in sorted(keys.items()):
            if ja not in table:
                bad.append(f"{where[0]}: no English: {ja!r}")
            elif printf_specs(ja) != printf_specs(table[ja]) and not re.search(r"%\d+\$", table[ja]):
                bad.append(f"{where[0]}: printf differs: {ja!r} / {table[ja]!r}")
        current = open(TABLE, encoding="utf-8").read() if os.path.exists(TABLE) else ""
        if current != render(keys, table):
            bad.append(f"{os.path.relpath(TABLE, ROOT)} is not up to date: python3 tools/i18n_qt.py table")
        for b in bad:
            print(b)
        print(f"{len(keys)} texts, {len(bad)} problems")
        return 1 if bad else 0
    raise SystemExit(__doc__)


if __name__ == "__main__":
    sys.exit(main())
