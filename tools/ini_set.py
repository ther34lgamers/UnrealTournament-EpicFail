#!/usr/bin/env python3
"""Set keys in an Unreal .ini file, creating the section/key when missing, preserving everything else.

  ini_set.py <file.ini> "<Section>" Key=Value [Key=Value ...]
Array entries use the ini form, e.g. ButtonBind[0]=Jump.
"""
import re, sys

def main(a):
    if len(a) < 3: print(__doc__); return 2
    path, section, pairs = a[0], a[1], a[2:]
    raw = open(path, encoding="latin-1", newline="").read(); nl = "\r\n" if "\r\n" in raw else "\n"
    lines = raw.replace("\r\n", "\n").split("\n")
    head = f"[{section}]"
    try: start = next(i for i, l in enumerate(lines) if l.strip().lower() == head.lower())
    except StopIteration:
        while lines and lines[-1] == "": lines.pop()
        lines += ["", head]; start = len(lines) - 1
    end = next((i for i in range(start + 1, len(lines)) if lines[i].startswith("[")), len(lines))
    for p in pairs:
        key, _, val = p.partition("=")
        pos = next((i for i in range(start + 1, end) if lines[i].split("=")[0].strip().lower() == key.lower()), None)
        if pos is None: lines.insert(end, f"{key}={val}"); end += 1
        else: lines[pos] = f"{key}={val}"
    open(path, "w", encoding="latin-1", newline="").write(nl.join(lines) + (nl if not raw or raw.endswith(("\n")) else ""))

if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
