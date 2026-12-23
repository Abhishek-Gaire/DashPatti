#!/usr/bin/env python3
"""Generate the Instant Games shell from the shared web/game.html.

web/game.html stays the single source for markup, styles and client logic.
This script only inserts the FBInstant SDK and the wasm/local glue before the
inline game script, and drops favicon links the bundle does not ship.
"""
import argparse
import pathlib
import re
import sys

ROOT = pathlib.Path(__file__).resolve().parent.parent
SOURCE = ROOT / "web" / "game.html"

MARKER = "<script>\n// web/game.js"
GLUE = """<script src="https://connect.facebook.net/en_US/fbinstant.8.0.js"></script>
<script src="game.js"></script>
<script src="local_socket.js"></script>
<script src="fb.js"></script>
"""
FAVICON = re.compile(r'^\s*<link rel="(?:icon|apple-touch-icon)"[^\n]*\n', re.M)
ABSOLUTE_ASSET = re.compile(
    r"""(?:src|href)=["']/(?:cards|sounds)/|url\(['"]?/(?:cards|sounds)/""")


def build(source: str) -> str:
    if source.count(MARKER) != 1:
        raise SystemExit(f"expected exactly one inline game script marker in {SOURCE}")
    if ABSOLUTE_ASSET.search(source):
        raise SystemExit("game.html still has absolute /cards or /sounds asset paths")
    out = FAVICON.sub("", source)
    return out.replace(MARKER, GLUE + MARKER, 1)


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--out", help="write here instead of stdout")
    args = parser.parse_args()
    html = build(SOURCE.read_text(encoding="utf-8"))
    if args.out:
        pathlib.Path(args.out).write_text(html, encoding="utf-8")
    else:
        sys.stdout.write(html)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
