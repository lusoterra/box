#!/usr/bin/env python3
"""Translation completeness check, run by ctest.

Two guarantees per box_<locale>.ts:
  * content - every message has a non-empty translation, printf-style
    placeholders (%1..%9, %n) and `&` accelerators and inline tags (<b>, <br>)
    match the source, and the file declares its language;
  * coverage - every (context, source) pair extracted into the template
    box.ts also exists in the locale, so a locale cannot silently drift
    behind the UI (an untranslated string then falls back to English at
    runtime and the check cannot see it).
Usage: check_translations.py <translations-dir>
"""
import re
import sys
import xml.etree.ElementTree as ET
from pathlib import Path

PLACEHOLDER = re.compile(r"%[1-9]")
# A real mnemonic is & followed by a non-space ("Browse & downloads" keeps a
# literal-style & before a space, matching how Qt renders the source).
MNEMONIC = re.compile(r"&(?!\s)")
TAG = re.compile(r"</?[a-zA-Z]+>")
MAX_LISTED = 12


def entries(path: Path) -> tuple[set, list]:
    """(set of (context, source), list of (context, source, translation))."""
    root = ET.parse(path).getroot()
    keys, msgs = set(), []
    for ctx in root.iter("context"):
        name = ctx.findtext("name")
        for msg in ctx.iter("message"):
            src = (msg.findtext("source") or "")
            keys.add((name, src))
            tr_el = msg.find("translation")
            if msg.get("numerus") == "yes":
                forms = [(n.text or "")
                         for n in (tr_el.findall("numerusform")
                                   if tr_el is not None else [])]
                msgs.append((name, src, " ".join(f.strip() for f in forms)))
            else:
                tr = (tr_el.text or "") if tr_el is not None else ""
                msgs.append((name, src, tr))
    return keys, msgs


def failures(translations_dir: Path) -> list[str]:
    problems: list[str] = []
    files = sorted(p for p in translations_dir.glob("box_*.ts"))
    if not files:
        return ["no locale .ts files found"]
    template = translations_dir / "box.ts"
    template_keys: set = set()
    if template.exists():
        template_keys, _ = entries(template)
    for path in files:
        keys, msgs = entries(path)
        root = ET.parse(path).getroot()
        if not root.get("language"):
            problems.append(f"{path.name}: missing language attribute")
        if template_keys:
            missing = sorted(template_keys - keys)
            for name, src in missing[:MAX_LISTED]:
                problems.append(
                    f"{path.name} [{name}]: not extracted (run "
                    f"cmake --build build --target update_translations): "
                    f"{src[:60]!r}")
            if len(missing) > MAX_LISTED:
                problems.append(
                    f"{path.name}: {len(missing)} message(s) missing from the "
                    "template (listed first "
                    f"{MAX_LISTED}, run update_translations)")
        for name, src, tr in msgs:
            if not tr.strip():
                problems.append(f"{path.name} [{name}]: empty: {src[:60]!r}")
                continue
            if set(PLACEHOLDER.findall(src)) != set(PLACEHOLDER.findall(tr)):
                problems.append(
                    f"{path.name} [{name}]: placeholder mismatch: "
                    f"{src[:60]!r} -> {tr[:60]!r}")
            if "%n" in src and "%n" not in tr:
                problems.append(
                    f"{path.name} [{name}]: %n lost: {src[:60]!r}")
            if len(MNEMONIC.findall(src)) != len(MNEMONIC.findall(tr)):
                problems.append(
                    f"{path.name} [{name}]: accelerator count mismatch: "
                    f"{src[:60]!r} -> {tr[:60]!r}")
            if sorted(TAG.findall(src)) != sorted(TAG.findall(tr)):
                problems.append(
                    f"{path.name} [{name}]: markup mismatch: "
                    f"{src[:60]!r} -> {tr[:60]!r}")
        if not msgs:
            problems.append(f"{path.name}: no messages found")
    return problems


def main() -> int:
    problems = failures(Path(sys.argv[1]))
    for p in problems:
        print("FAIL:", p)
    if problems:
        print(f"{len(problems)} translation problem(s)")
        return 1
    print("translations OK")
    return 0


if __name__ == "__main__":
    sys.exit(main())
