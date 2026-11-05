#!/usr/bin/env python
"""Checks every language file against the English one (src/i18n/en.inc).

An error here would mean garbled text or, in the case of a wrong placeholder, a crash in the running program:
    - every string of en.inc exists in the language, and there are no unknown or repeated ones;
    - the %-placeholders are the same and in the same order;
    - line breaks (\\n) are kept;
    - the file is valid UTF-8 and every string literal is closed;
    - the text is really translated, not left in English by accident.

Usage: python tests/check_translations.py
"""
import os
import re
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
FOLDER = os.path.join(ROOT, "src", "i18n")
ENTRY = re.compile(r'^X\((\w+),\s*"((?:[^"\\]|\\.)*)"\)\s*$')
PLACEHOLDER = re.compile(r"%(?:%|[-+ #0]*\d*(?:\.\d+)?(?:hh|h|ll|l|z|j|t|L)?[diouxXeEfFgGaAcspn])")

# A few strings are the same in several languages: names, units and very short words.
SAME_ALLOWED = 12


def read(path):
    errors, entries = [], {}
    try:
        text = open(path, encoding="utf-8").read()
    except UnicodeDecodeError as e:
        return {}, [f"not valid UTF-8: {e}"]
    for number, line in enumerate(text.splitlines(), 1):
        line = line.strip()
        if not line or line.startswith("//"):
            continue
        m = ENTRY.match(line)
        if not m:
            errors.append(f"line {number}: cannot read it: {line[:80]}")
            continue
        name, value = m.groups()
        if name in entries:
            errors.append(f"line {number}: {name} is repeated")
        entries[name] = value
    return entries, errors


def main():
    reference, errors = read(os.path.join(FOLDER, "en.inc"))
    failed = bool(errors)
    for e in errors:
        print("en:", e)
    print(f"English: {len(reference)} strings")

    files = sorted(f for f in os.listdir(FOLDER) if f.endswith(".inc") and f != "en.inc")
    if not files:
        print("No translations found")
        return 1
    for name in files:
        code = name[:-4]
        entries, errors = read(os.path.join(FOLDER, name))
        same = 0
        for key, english in reference.items():
            if key not in entries:
                errors.append(f"{key} is missing")
                continue
            value = entries[key]
            if PLACEHOLDER.findall(value) != PLACEHOLDER.findall(english):
                errors.append(f"{key}: placeholders differ: {PLACEHOLDER.findall(english)} and {PLACEHOLDER.findall(value)}")
            if value.count("\\n") != english.count("\\n"):
                errors.append(f"{key}: line breaks differ")
            if value == english and len(PLACEHOLDER.sub("", english).strip()) > 3:
                same += 1
            if not value.strip():
                errors.append(f"{key} is empty")
        for key in entries:
            if key not in reference:
                errors.append(f"{key} does not exist in English")
        if same > SAME_ALLOWED:
            errors.append(f"{same} strings look untranslated (at most {SAME_ALLOWED} may match English)")
        print(f"{code}: {len(entries)} strings, {same} match English, {len(errors)} problems")
        for e in errors:
            print("   ", e)
        failed = failed or bool(errors)
    print("RESULT:", "problems found" if failed else "OK")
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
