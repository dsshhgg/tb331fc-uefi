#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""Set the one-line image identity tag in PlatformBootManager.c.

- Inserts it right before HideUfsLun4() on first run.
- On later runs REPLACES any existing tag line, so the tag can never lie
  about which fixes the image actually contains.
- Preserves CRLF.

NOTE: re.sub() expands backslash escapes in the replacement string, which
would turn the C escape \\n into a real newline and break the string literal.
A lambda is used so the replacement is taken verbatim.
"""
import re
import sys

PATH = "/root/woa/uefi-tb128fu/Silicon/Qualcomm/QcomPkg/Library/PlatformBootManagerLib/PlatformBootManager.c"
TAG = "[TB331FC] image=exp21 build=2026-12-03 fix=hide-lu4"
ANCHOR = "  HideUfsLun4 ();\r\n"
TAG_LINE_RE = re.compile(r'^  DEBUG \(\(DEBUG_WARN, "\[TB331FC\] image=.*\)\);\r\n', re.M)

src = open(PATH, "r", newline="").read()
line = '  DEBUG ((DEBUG_WARN, "%s\\n"));\r\n' % TAG

if TAG_LINE_RE.search(src):
    src = TAG_LINE_RE.sub(lambda m: line, src, count=1)
    open(PATH, "w", newline="").write(src)
    print("tag replaced -> " + TAG)
elif ANCHOR in src:
    src = src.replace(ANCHOR, line + ANCHOR, 1)
    open(PATH, "w", newline="").write(src)
    print("tag inserted -> " + TAG)
else:
    sys.exit("ERROR: neither an existing tag line nor the HideUfsLun4 anchor was found")
