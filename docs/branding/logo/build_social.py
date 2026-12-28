# /// script
# requires-python = ">=3.11,<3.14"
# dependencies = [
#     "fonttools>=4.67.0",
#     "pillow>=13.0.0",
#     "resvg-py>=0.5.0",
#     "uharfbuzz>=0.56.3",
# ]
# ///
"""The GitHub social preview card (1280x640) of waboros, laid out on GitHub's Repo Card
Template: everything important stays inside the 80 px safe border. Adapted from
natify-sh/.github (branding/social/build_social.py), so the card matches the organisation's:
same layout and fonts, with the waboros logo and wordmark in place of the organisation's, and
the organisation's name below.

    uv run docs/branding/logo/build_social.py               # -> social/waboros-<theme>.{svg,png}
    uv run docs/branding/logo/build_social.py --theme dark  # black background / white text

Dependencies are declared inline (PEP 723): `uv run` installs them. Fonts are bundled in fonts/
(Inter, JetBrains Mono; OFL).
Text is converted to outlines, so the SVGs look the same in every viewer (no font dependency).
"""

import os
import re
from typing import Any

import resvg_py
import uharfbuzz
from fontTools.pens.svgPathPen import SVGPathPen
from fontTools.pens.transformPen import TransformPen
from fontTools.ttLib import TTFont
from PIL import ImageFont

hb: Any = uharfbuzz  # the package ships no type stubs
HERE = os.path.dirname(os.path.abspath(__file__))
FONTS = os.path.join(HERE, "fonts")
OUT = os.path.join(HERE, "social")
LOGO = os.path.join(HERE, "waboros-654FF0.svg")

ORG = "waboros"  # the wordmark next to the logo
REPOS = {  # the title under the wordmark, and the description
    "natify-sh": "A WebAssembly compiler and runtime in pure Python: "
    "JIT to machine code, or Python where it cannot",
}

W, H, SAFE = 1280, 640, 80
THEMES = {  # background, wordmark, title, description
    "light": {"bg": "#ffffff", "ink": "#1b2a3a", "title": "#1f2328", "body": "#3d444d"},
    "dark": {"bg": "#000000", "ink": "#ffffff", "title": "#ffffff", "body": "#c9d1d9"},
}

# layout (px)
LOGO_SIZE = 150
LOGO_TOP = 104
MARK_SIZE = 104  # wordmark font size
GAP = 36  # logo <-> wordmark
TITLE_SIZE, TITLE_Y = 68, 388
DESC_SIZE, DESC_Y, DESC_LH, DESC_MAX_W = 32, 452, 46, W - 2 * SAFE - 120

f_mark = ImageFont.truetype(os.path.join(FONTS, "JetBrainsMono-ExtraBold.ttf"), MARK_SIZE)
f_title = ImageFont.truetype(os.path.join(FONTS, "Inter-Bold.otf"), TITLE_SIZE)
f_desc = ImageFont.truetype(os.path.join(FONTS, "Inter-Regular.otf"), DESC_SIZE)


_shapers = {}


def _shaper(file):
    if file not in _shapers:
        path = os.path.join(FONTS, file)
        _shapers[file] = (hb.Font(hb.Face(hb.Blob.from_file_path(path))), TTFont(path))
    return _shapers[file]


def text_path(file, text, size, x, y, fill, anchor="start", extra=""):
    """Text as an SVG <path> of glyph outlines, shaped with HarfBuzz (kerning included).
    Returns (svg, width); anchor is "start" or "middle" around x, y is the baseline."""
    hbfont, tt = _shaper(file)
    buf = hb.Buffer()
    buf.add_str(text)
    buf.guess_segment_properties()
    hb.shape(hbfont, buf)
    scale = size / tt["head"].unitsPerEm
    width = sum(p.x_advance for p in buf.glyph_positions) * scale
    cx = x - width / 2 if anchor == "middle" else x
    gs, order = tt.getGlyphSet(), tt.getGlyphOrder()
    pen = SVGPathPen(gs, ntos=lambda v: f"{v:.2f}".rstrip("0").rstrip("."))
    for info, pos in zip(buf.glyph_infos, buf.glyph_positions, strict=True):
        t = (scale, 0, 0, -scale, cx + pos.x_offset * scale, y - pos.y_offset * scale)
        gs[order[info.codepoint]].draw(TransformPen(pen, t))
        cx += pos.x_advance * scale
    return f'<path fill="{fill}" {extra}d="{pen.getCommands()}"/>', width


def wrap(text, font, max_w):
    """One line if it fits, else the 2-line split with the most even widths (no orphans)."""
    if font.getlength(text) <= max_w:
        return [text]
    words = text.split()
    splits = [(" ".join(words[:i]), " ".join(words[i:])) for i in range(1, len(words))]
    splits = [s for s in splits if max(map(font.getlength, s)) <= max_w]
    if not splits:
        raise ValueError(f"description too long for 2 lines: {text!r}")
    return list(min(splits, key=lambda s: max(map(font.getlength, s))))


def logo_inner():
    """Logo SVG as a nested <svg> (keeps its own viewBox; mask id is file-unique already)."""
    with open(LOGO) as f:
        src = f.read()
    m = re.search(r'viewBox="([^"]+)"', src)
    assert m, f"no viewBox in {LOGO}"
    vb = m.group(1)
    body = src[src.index(">") + 1 : src.rindex("</svg>")]
    return vb, body


def card(repo, desc, theme="light"):
    t = THEMES[theme]
    vb, body = logo_inner()
    mark_w = f_mark.getlength(ORG)
    top, bottom = f_mark.getbbox(ORG, anchor="ls")[1::2]  # glyph extent around baseline
    group_w = LOGO_SIZE + GAP + mark_w
    x0 = (W - group_w) / 2
    cy = LOGO_TOP + LOGO_SIZE / 2
    mark_base = cy - (top + bottom) / 2

    title_w = f_title.getlength(repo)
    if title_w > W - 2 * SAFE:
        raise ValueError(f"title too wide: {repo}")
    lines = wrap(desc, f_desc, DESC_MAX_W)

    desc_svg = "".join(
        "  "
        + text_path(
            "Inter-Regular.otf",
            line,
            DESC_SIZE,
            W / 2,
            DESC_Y + i * DESC_LH,
            t["body"],
            "middle",
        )[0]
        + "\n"
        for i, line in enumerate(lines)
    )
    mark_svg = text_path(
        "JetBrainsMono-ExtraBold.ttf",
        ORG,
        MARK_SIZE,
        x0 + LOGO_SIZE + GAP,
        mark_base,
        t["ink"],
    )[0]
    title_svg = text_path("Inter-Bold.otf", repo, TITLE_SIZE, W / 2, TITLE_Y, t["title"], "middle")[
        0
    ]
    return (
        f'<svg xmlns="http://www.w3.org/2000/svg" width="{W}" height="{H}" viewBox="0 0 {W} {H}">\n'
        f'  <rect width="{W}" height="{H}" fill="{t["bg"]}"/>\n'
        f'  <svg x="{x0:.1f}" y="{LOGO_TOP}" width="{LOGO_SIZE}" height="{LOGO_SIZE}"'
        f' viewBox="{vb}">{body}</svg>\n'
        f"  {mark_svg}\n  {title_svg}\n" + desc_svg + "</svg>\n"
    )


def render(svg):
    return bytes(resvg_py.svg_to_bytes(svg_string=svg, font_dirs=[FONTS], skip_system_fonts=True))


if __name__ == "__main__":
    import argparse

    ap = argparse.ArgumentParser(
        description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter
    )
    ap.add_argument(
        "--theme",
        choices=[*THEMES, "all"],
        default="all",
        help="light = white bg, dark = black bg / white text (default: all)",
    )
    a = ap.parse_args()
    themes = list(THEMES) if a.theme == "all" else [a.theme]
    for theme in themes:
        os.makedirs(OUT, exist_ok=True)
        for name in REPOS:
            svg = card(name, REPOS[name], theme)
            png = render(svg)
            base = os.path.join(OUT, f"{ORG}-{theme}")
            with open(base + ".svg", "w") as f:
                f.write(svg)
            with open(base + ".png", "wb") as f:
                f.write(png)
            print(f"social/{ORG}-{theme}.png  {len(png) // 1024} KB")
