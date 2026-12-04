#!/usr/bin/env python3
"""Texts of the C++ core in other languages (Sources/AstroCore).

The core's texts are written in Japanese. Each one that is shown to the user is wrapped in tr("…")
(or ASTRO_TR_KEY("…") for a text that is also a key, such as the category of a process); the English
is in tools/i18n/core_en.tsv (Japanese <TAB> English, one text per line) and is compiled into
Sources/AstroCore/i18n/I18nTable_en.inc.

  python3 tools/i18n_core.py wrap      # wrap the Japanese texts that are not wrapped yet in tr()
  python3 tools/i18n_core.py check     # every wrapped text has English (exit 1 when one is missing)
  python3 tools/i18n_core.py missing   # the texts without English, as TSV lines to fill in
  python3 tools/i18n_core.py table     # write I18nTable_en.inc from core_en.tsv

In the TSV, write a line break as \\n and a tab as \\t. Keep the printf conversions (%d, %s, %.1f …)
in the same order. Texts made of pieces ("…（" + n + " 個）") are translated piece by piece: write each
piece so that the pieces read well together.
"""
import os
import re
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
CORE = os.path.join(ROOT, "Sources", "AstroCore")
TSV = os.path.join(ROOT, "tools", "i18n", "core_en.tsv")
TABLE = os.path.join(CORE, "i18n", "I18nTable_en.inc")
SKIP_FILES = {"polar/PoleCatalog.cpp", "i18n/I18n.cpp", "i18n/I18n.hpp", "i18n/I18nTable_en.inc"}
JAPANESE = re.compile("[\u3000-\u303f\u3040-\u30ff\u3400-\u9fff\uff00-\uffef]")


def sources():
    for d, _, files in os.walk(CORE):
        for f in sorted(files):
            if f.endswith((".cpp", ".hpp", ".mm", ".h", ".inc")):
                p = os.path.join(d, f)
                rel = os.path.relpath(p, CORE).replace(os.sep, "/")
                if rel not in SKIP_FILES:
                    yield p, rel


def tokens(text):
    """(kind, start, end) of comments, strings and preprocessor lines; kind: 'comment', 'string', 'pp'."""
    i, n = 0, len(text)
    line_start = True
    while i < n:
        c = text[i]
        if line_start and c == "#":
            j = i
            while j < n and text[j] != "\n":
                j += 2 if text[j] == "\\" else 1
            yield ("pp", i, j)
            i = j
            continue
        if c == "\n":
            line_start = True
            i += 1
            continue
        if c in " \t\r":
            i += 1
            continue
        line_start = False
        if text.startswith("//", i):
            j = text.find("\n", i)
            j = n if j < 0 else j
            yield ("comment", i, j)
            i = j
            continue
        if text.startswith("/*", i):
            j = text.find("*/", i + 2)
            j = n if j < 0 else j + 2
            yield ("comment", i, j)
            i = j
            continue
        m = re.match(r'(u8|u|U|L)?R"([^(\s]*)\(', text[i:i + 40])
        if m and (i == 0 or not (text[i - 1].isalnum() or text[i - 1] == "_")):
            end = text.find(")" + m.group(2) + '"', i)
            end = n if end < 0 else end + len(m.group(2)) + 2
            yield ("raw", i, end)
            i = end
            continue
        if c == '"':
            j = i + 1
            while j < n and text[j] != '"':
                j += 2 if text[j] == "\\" else 1
            yield ("string", i, j + 1)
            i = j + 1
            continue
        if c == "'":
            j = i + 1
            while j < n and text[j] != "'":
                j += 2 if text[j] == "\\" else 1
            i = j + 1
            continue
        i += 1


def groups(text):
    """Adjacent string literals ("a" "b", across lines) as (start, end, [literal spans])."""
    toks = [t for t in tokens(text) if t[0] in ("string", "comment")]
    out = []
    k = 0
    while k < len(toks):
        if toks[k][0] != "string":
            k += 1
            continue
        spans = [toks[k]]
        m = k + 1
        while m < len(toks):
            gap = text[spans[-1][2]:toks[m][1]]
            if toks[m][0] == "string" and gap.strip() == "":
                spans.append(toks[m])
                m += 1
            elif toks[m][0] == "comment" and gap.strip() == "" and m + 1 < len(toks) and toks[m + 1][0] == "string" \
                    and text[toks[m][2]:toks[m + 1][1]].strip() == "":
                m += 1  # a comment between the pieces
            else:
                break
        out.append((spans[0][1], spans[-1][2], [(s, e) for _, s, e in spans]))
        k = m
    return out


def unescape(lit):
    body = lit[1:-1]
    out, i = [], 0
    while i < len(body):
        c = body[i]
        if c == "\\" and i + 1 < len(body):
            d = body[i + 1]
            out.append({"n": "\n", "t": "\t", '"': '"', "\\": "\\", "'": "'", "0": "\0", "r": "\r"}.get(d, "\\" + d))
            i += 2
        else:
            out.append(c)
            i += 1
    return "".join(out)


def value(text, spans):
    return "".join(unescape(text[s:e]) for s, e in spans)


def wrapper_before(text, start):
    """'tr', 'key' or None: the call the group is the first argument of."""
    before = text[max(0, start - 40):start].rstrip()
    if before.endswith("ASTRO_TR_KEY("):
        return "key"
    if re.search(r"(?<![A-Za-z0-9_])tr\($", before):
        return "tr"
    return None


def literals():
    """(rel, line, kind, value) of every Japanese text; kind: 'tr', 'key' or None (not wrapped)."""
    for path, rel in sources():
        text = open(path, encoding="utf-8").read()
        for start, end, spans in groups(text):
            v = value(text, spans)
            if JAPANESE.search(v):
                yield rel, text.count("\n", 0, start) + 1, wrapper_before(text, start), v


def wrap():
    changed = 0
    for path, rel in sources():
        text = open(path, encoding="utf-8").read()
        edits = []
        for start, end, spans in groups(text):
            if not JAPANESE.search(value(text, spans)) or wrapper_before(text, start):
                continue
            line_start = text.rfind("\n", 0, start) + 1
            line = text[line_start:start]
            if re.search(r"\.category\s*=\s*$", line):
                edits.append((start, end, "ASTRO_TR_KEY(", ")"))
            else:
                edits.append((start, end, "tr(", ")"))
        if not edits:
            continue
        for start, end, a, b in reversed(edits):
            text = text[:start] + a + text[start:end] + b + text[end:]
        if '#include "i18n/I18n.hpp"' not in text:
            # after the last #include of the first block (before any code)
            pos = 0
            for line in re.finditer(r'^.*$', text, re.M):
                t = line.group(0).strip()
                if t.startswith("#include"):
                    pos = line.end()
                elif t and not t.startswith(("#", "//", "/*", "*")):
                    break
            text = text[:pos] + '\n#include "i18n/I18n.hpp"' + text[pos:]
        open(path, "w", encoding="utf-8").write(text)
        changed += len(edits)
        print(f"{rel}: {len(edits)}")
    print(f"wrapped {changed} texts")


def read_tsv():
    table = {}
    if not os.path.exists(TSV):
        return table
    for n, line in enumerate(open(TSV, encoding="utf-8"), 1):
        line = line.rstrip("\n")
        if not line or line.startswith("#"):
            continue
        if "\t" not in line:
            raise SystemExit(f"{TSV}:{n}: no tab")
        ja, en = line.split("\t", 1)
        table[ja.replace("\\n", "\n").replace("\\t", "\t")] = en.replace("\\n", "\n").replace("\\t", "\t")
    return table


def esc(s):
    return '"' + s.replace("\\", "\\\\").replace('"', '\\"').replace("\n", "\\n").replace("\t", "\\t") + '"'


def tsv_esc(s):
    return s.replace("\n", "\\n").replace("\t", "\\t")


def check(report_missing=False):
    table = read_tsv()
    missing, unwrapped, seen = [], [], set()
    for rel, line, kind, v in literals():
        if kind is None:
            unwrapped.append((rel, line, v))
        elif v not in table and v not in seen:
            seen.add(v)
            missing.append((rel, line, v))
    if report_missing:
        for rel, line, v in missing:
            print(f"{tsv_esc(v)}\t")
        return 0
    for rel, line, v in unwrapped:
        print(f"not wrapped: {rel}:{line}: {v[:60]}")
    for rel, line, v in missing:
        print(f"no English: {rel}:{line}: {v[:60]}")
    conv = re.compile(r"%[-+#0]*\d*(?:\.\d+)?(?:ll|l|z|h)?[diouxXfFeEgGsc]")
    bad = [(ja, en) for ja, en in table.items() if conv.findall(ja) != conv.findall(en)]
    for ja, en in bad:
        print(f"printf conversions differ: {ja[:40]} / {en[:40]}")
    print(f"{len(seen) + len([1 for _ in table])} texts, {len(missing)} without English, {len(unwrapped)} not wrapped")
    return 1 if missing or unwrapped or bad else 0


def write_table():
    table = read_tsv()
    used = {v for _, _, kind, v in literals() if kind}
    lines = ["// Made by tools/i18n_core.py from tools/i18n/core_en.tsv: do not edit", ""]
    for ja in sorted(table):
        if ja in used:
            lines.append(f"{{{esc(ja)}, {esc(table[ja])}}},")
    open(TABLE, "w", encoding="utf-8").write("\n".join(lines) + "\n")
    print(f"{TABLE}: {len(lines) - 2} texts ({len(table) - (len(lines) - 2)} not used)")


if __name__ == "__main__":
    cmd = sys.argv[1] if len(sys.argv) > 1 else "check"
    if cmd == "wrap":
        wrap()
    elif cmd == "check":
        sys.exit(check())
    elif cmd == "missing":
        check(report_missing=True)
    elif cmd == "table":
        write_table()
    elif cmd == "list":
        for rel, line, kind, v in literals():
            print(f"{rel}:{line}\t{kind}\t{tsv_esc(v)}")
    else:
        raise SystemExit(__doc__)
