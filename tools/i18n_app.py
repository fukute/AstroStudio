#!/usr/bin/env python3
"""Texts of the macOS app in other languages (Sources/AstroStudioApp).

The app's texts are written in Japanese; each one shown to the user goes through L("…") (Core/
Localization.swift). An interpolation "…\\(x)…" becomes L("…%@…", x): the key has %@ where the values go,
in order (an English text may take them in another order with %1$@, %2$@ …). The English is in
tools/i18n/app_en.tsv (Japanese <TAB> English) and is compiled into Core/Localization_en.swift.

  python3 tools/i18n_app.py wrap      # put the Japanese texts that are not wrapped yet into L()
  python3 tools/i18n_app.py check     # every text has English (exit 1 when one is missing)
  python3 tools/i18n_app.py list      # every text with where it is
  python3 tools/i18n_app.py table     # write Core/Localization_en.swift from app_en.tsv

A text that is also a key (compared with what the core gives, a category …) stays as it is: put
// i18n: key at the end of its line. Texts after case, ==, != are left too.
"""
import os
import re
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
APP = os.path.join(ROOT, "Sources", "AstroStudioApp")
TSV = os.path.join(ROOT, "tools", "i18n", "app_en.tsv")
TABLE = os.path.join(APP, "Core", "Localization_en.swift")
SKIP_FILES = {"Core/Localization.swift", "Core/Localization_en.swift"}
JAPANESE = re.compile("[\u3000-\u303f\u3040-\u30ff\u3400-\u9fff\uff00-\uffef]")


def sources():
    for d, _, files in os.walk(APP):
        for f in sorted(files):
            if f.endswith(".swift"):
                p = os.path.join(d, f)
                rel = os.path.relpath(p, APP).replace(os.sep, "/")
                if rel not in SKIP_FILES:
                    yield p, rel


class Lit:
    """A string literal: [start, end) in the text; parts: ('text', raw) or ('expr', start, end)."""

    def __init__(self, start, end, parts, multi):
        self.start, self.end, self.parts, self.multi = start, end, parts, multi


def parse_string(text, i):
    """The literal starting at text[i] == '"' (or '\"\"\"'). Returns Lit."""
    multi = text.startswith('"""', i)
    j = i + (3 if multi else 1)
    parts, buf = [], []
    while j < len(text):
        if multi and text.startswith('"""', j):
            break
        c = text[j]
        if not multi and c == '"':
            break
        if c == "\\":
            if text[j + 1] == "(":
                if buf:
                    parts.append(("text", "".join(buf)))
                    buf = []
                k = skip_expr(text, j + 2)
                parts.append(("expr", j + 2, k))
                j = k + 1
                continue
            buf.append(text[j:j + 2])
            j += 2
            continue
        buf.append(c)
        j += 1
    if buf:
        parts.append(("text", "".join(buf)))
    end = j + (3 if multi else 1)
    return Lit(i, end, parts, multi)


def skip_expr(text, j):
    """From inside '\\(' to the matching ')': returns its index."""
    depth = 1
    while j < len(text):
        c = text[j]
        if c == '"':
            j = parse_string(text, j).end
            continue
        if c == "(":
            depth += 1
        elif c == ")":
            depth -= 1
            if depth == 0:
                return j
        j += 1
    return j


def literals_in(text, start=0, end=None):
    """Top-level string literals (not those inside interpolations) between start and end, skipping comments."""
    end = len(text) if end is None else end
    i = start
    out = []
    while i < end:
        if text.startswith("//", i):
            k = text.find("\n", i)
            i = end if k < 0 else k
            continue
        if text.startswith("/*", i):
            depth, i = 1, i + 2
            while i < end and depth:
                if text.startswith("/*", i):
                    depth, i = depth + 1, i + 2
                elif text.startswith("*/", i):
                    depth, i = depth - 1, i + 2
                else:
                    i += 1
            continue
        if text[i] == '"' and not (i > 0 and text[i - 1] == "#"):
            lit = parse_string(text, i)
            out.append(lit)
            i = lit.end
            continue
        i += 1
    return out


SWIFT_ESC = {"n": "\n", "t": "\t", '"': '"', "\\": "\\", "'": "'", "0": "\0", "r": "\r"}


def unescape(raw):
    out, i = [], 0
    while i < len(raw):
        if raw[i] == "\\" and i + 1 < len(raw):
            out.append(SWIFT_ESC.get(raw[i + 1], raw[i + 1]))
            i += 2
        else:
            out.append(raw[i])
            i += 1
    return "".join(out)


def key_of(lit):
    """The runtime key: the text with %@ for each interpolation."""
    return "".join(unescape(p[1]) if p[0] == "text" else "%@" for p in lit.parts)


def is_japanese(lit):
    return any(p[0] == "text" and JAPANESE.search(p[1]) for p in lit.parts)


def skip_reason(text, lit):
    line_start = text.rfind("\n", 0, lit.start) + 1
    line_end = text.find("\n", lit.end)
    line_end = len(text) if line_end < 0 else line_end
    line = text[line_start:line_end]
    before = text[line_start:lit.start]
    after = text[lit.end:line_end]
    if "// i18n: key" in line:
        return "key"
    if line.lstrip().startswith("#"):
        return "directive"
    if re.search(r"(?<![A-Za-z0-9_])L\(\s*$", before):
        return "wrapped"
    if re.search(r"\bcase\b[^:]*$", before) and not re.search(r"\breturn\b", before):
        return "case"
    if re.search(r"(==|!=)\s*$", before) or re.match(r"\s*(==|!=)", after):
        return "compare"
    return None


def transform(text, start, end, edits, found, rel):
    for lit in literals_in(text, start, end):
        # the interpolations first (texts inside them)
        for p in lit.parts:
            if p[0] == "expr":
                transform(text, p[1], p[2], edits, found, rel)
        if not is_japanese(lit):
            continue
        reason = skip_reason(text, lit)
        line = text.count("\n", 0, lit.start) + 1
        found.append((rel, line, reason, key_of(lit)))
        if reason:
            continue
        if lit.multi:
            raise SystemExit(f"{rel}:{line}: multi-line text: wrap it by hand")
        raw = "".join(p[1] if p[0] == "text" else "%@" for p in lit.parts)
        args = [("expr", p[1], p[2]) for p in lit.parts if p[0] == "expr"]
        edits.append((lit.start, lit.end, raw, args))


def apply(text, start, end, edits):
    """Text between start and end with the edits inside it applied (nested ones too)."""
    out, i = [], start
    inner = sorted([e for e in edits if e[0] >= start and e[1] <= end], key=lambda e: e[0])
    top = []
    for e in inner:
        if top and e[0] < top[-1][1]:
            continue  # inside a previous one: handled by recursion
        top.append(e)
    for s, e, raw, args in top:
        out.append(apply_plain(text, i, s, edits))
        call = 'L("' + raw + '"'
        for _, a, b in args:
            call += ", " + apply(text, a, b, edits).strip()
        out.append(call + ")")
        i = e
    out.append(apply_plain(text, i, end, edits))
    return "".join(out)


def apply_plain(text, start, end, edits):
    """Text between start and end that is not itself an edited literal; literals in it may hold edits."""
    pieces, i = [], start
    for lit in literals_in(text, start, end):
        if any(e[0] == lit.start for e in edits):
            continue
        has = [e for e in edits if lit.start < e[0] and e[1] <= lit.end]
        if not has:
            continue
        pieces.append(text[i:lit.start])
        # rebuild the literal with its interpolations edited
        s = '"'
        for p in lit.parts:
            s += p[1] if p[0] == "text" else "\\(" + apply(text, p[1], p[2], edits) + ")"
        pieces.append(s + '"')
        i = lit.end
    pieces.append(text[i:end])
    return "".join(pieces)


def scan(path, rel):
    text = open(path, encoding="utf-8").read()
    edits, found = [], []
    transform(text, 0, len(text), edits, found, rel)
    return text, edits, found


def wrap():
    total = 0
    for path, rel in sources():
        text, edits, _ = scan(path, rel)
        if not edits:
            continue
        new = apply(text, 0, len(text), edits)
        open(path, "w", encoding="utf-8").write(new)
        total += len(edits)
        print(f"{rel}: {len(edits)}")
    print(f"wrapped {total} texts")


def found_all():
    for path, rel in sources():
        _, _, found = scan(path, rel)
        yield from found


def read_tsv():
    table = {}
    if os.path.exists(TSV):
        for n, line in enumerate(open(TSV, encoding="utf-8"), 1):
            line = line.rstrip("\n")
            if not line or line.startswith("#"):
                continue
            if "\t" not in line:
                raise SystemExit(f"{TSV}:{n}: no tab")
            ja, en = line.split("\t", 1)
            table[ja.replace("\\n", "\n").replace("\\t", "\t")] = en.replace("\\n", "\n").replace("\\t", "\t")
    return table


def tsv_esc(s):
    return s.replace("\n", "\\n").replace("\t", "\\t")


def placeholders(s):
    return len(re.findall(r"%(?:\d+\$)?@", s))


def check():
    table = read_tsv()
    missing, seen, keys = [], set(), 0
    for rel, line, reason, key in found_all():
        if reason in ("wrapped", None):
            keys += 1
            if key not in table and key not in seen:
                seen.add(key)
                missing.append((rel, line, key))
    for rel, line, key in missing:
        print(f"no English: {rel}:{line}: {key[:70]}")
    conv = re.compile(r"%[-+#0]*\d*(?:\.\d+)?(?:ll|l|z|h)?[diouxXfFeEgGsc]")
    bad = [(ja, en) for ja, en in table.items()
           if placeholders(ja) != placeholders(en) or conv.findall(ja) != conv.findall(en)]
    for ja, en in bad:
        print(f"placeholders differ: {ja[:40]} / {en[:40]}")
    print(f"{keys} texts, {len(missing)} without English")
    return 1 if missing or bad else 0


def swift_esc(s):
    return '"' + s.replace("\\", "\\\\").replace('"', '\\"').replace("\n", "\\n").replace("\t", "\\t") + '"'


def write_table():
    table = read_tsv()
    used = {key for _, _, reason, key in found_all() if reason in ("wrapped", None)}
    lines = ["// Made by tools/i18n_app.py from tools/i18n/app_en.tsv: do not edit", "",
             "let kEnglishTexts: [String: String] = ["]
    n = 0
    for ja in sorted(table):
        if ja in used and table[ja] != "":
            lines.append(f"    {swift_esc(ja)}: {swift_esc(table[ja])},")
            n += 1
        elif ja in used:
            lines.append(f"    {swift_esc(ja)}: \"\",")
            n += 1
    lines.append("]")
    if n == 0:
        lines[-2:] = ["let kEnglishTexts: [String: String] = [:]"]
    open(TABLE, "w", encoding="utf-8").write("\n".join(lines) + "\n")
    print(f"{TABLE}: {n} texts ({len(table) - n} not used)")


if __name__ == "__main__":
    cmd = sys.argv[1] if len(sys.argv) > 1 else "check"
    if cmd == "wrap":
        wrap()
    elif cmd == "check":
        sys.exit(check())
    elif cmd == "table":
        write_table()
    elif cmd == "list":
        for rel, line, reason, key in found_all():
            print(f"{rel}:{line}\t{reason or '-'}\t{tsv_esc(key)}")
    else:
        raise SystemExit(__doc__)
