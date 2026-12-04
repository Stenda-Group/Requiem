"""Requiem's visual identity, drawn from code.

    python tools/brand.py

Writes:
- assets/emblem.svg        the emblem alone, transparent (the README, the launcher);
- assets/logo.svg          the emblem on its black tile: the application icon;
- assets/banner.svg        the README's banner, the REQUIEM wordmark drawn as shapes (no font
                           needed, so GitHub shows it the same everywhere);
- assets/requiem.ico       16 to 256 px, from logo.svg;
- assets/logo.png          256 px;
- src/requiem/BrandLogo.h  the emblem as 96x96 RGBA, for the in-game menu.

The look is a contract killer's, modern and plain: black, white and one red. The emblem is a
sniper's reticle around an R whose stem is a barcode and whose leg is a red tie. Nothing of IO
Interactive's own (no logo, no 47).

The SVGs are rendered to PNG by Microsoft Edge without a window (installed with Windows).
"""
import math
import pathlib
import subprocess
import tempfile

from PIL import Image

ROOT = pathlib.Path(__file__).resolve().parent.parent
ASSETS = ROOT / "assets"
EDGE = r"C:\Program Files (x86)\Microsoft\Edge\Application\msedge.exe"

RED, WHITE, INK = "#d7141e", "#f2f2f2", "#0a0a0b"

DEFS = """
    <linearGradient id="rq-red" x1="0" y1="0" x2="1" y2="1">
      <stop offset="0" stop-color="#f0222c"/><stop offset="1" stop-color="#a50c14"/>
    </linearGradient>
    <linearGradient id="rq-white" x1="0" y1="0" x2="0" y2="1">
      <stop offset="0" stop-color="#ffffff"/><stop offset="1" stop-color="#d9d9dc"/>
    </linearGradient>"""


def reticle():
    """A scope's reticle: a ring broken at the four ticks, a finer inner ring, small marks."""
    parts = []
    # outer ring in four arcs, gaps where the ticks are
    r = 214
    for a0, a1 in ((-80, -10), (10, 80), (100, 170), (190, 260)):
        x0, y0 = 256 + r * math.cos(math.radians(a0)), 256 + r * math.sin(math.radians(a0))
        x1, y1 = 256 + r * math.cos(math.radians(a1)), 256 + r * math.sin(math.radians(a1))
        parts.append(f'<path d="M{x0:.1f} {y0:.1f} A{r} {r} 0 0 1 {x1:.1f} {y1:.1f}" fill="none" '
                     f'stroke="url(#rq-white)" stroke-width="12" stroke-linecap="butt"/>')
    # ticks: the top one red, as a mark
    parts.append(f'<rect x="250" y="12" width="12" height="62" fill="{RED}"/>')
    parts.append(f'<rect x="250" y="438" width="12" height="62" fill="{WHITE}"/>')
    parts.append(f'<rect x="12" y="250" width="62" height="12" fill="{WHITE}"/>')
    parts.append(f'<rect x="438" y="250" width="62" height="12" fill="{WHITE}"/>')
    # inner ring, thin
    parts.append(f'<circle cx="256" cy="256" r="188" fill="none" stroke="{WHITE}" stroke-opacity=".28" stroke-width="2"/>')
    # small graduation marks on the right, like a rangefinder
    for i, y in enumerate(range(300, 380, 14)):
        w = 18 if i % 2 == 0 else 10
        parts.append(f'<rect x="{404 - w}" y="{y}" width="{w}" height="3" fill="{WHITE}" fill-opacity=".45"/>')
    return parts


def monogram():
    """The R: a barcode for its stem, a solid bowl, a red tie for its leg."""
    parts = []
    # barcode stem, 128 to 392 tall, x 152..222
    x = 152
    for width, gap in ((14, 5), (4, 4), (8, 6), (3, 4), (10, 5), (5, 0)):
        parts.append(f'<rect x="{x}" y="128" width="{width}" height="264" fill="url(#rq-white)"/>')
        x += width + gap
    # bowl, joined to the last bar
    parts.append('<path d="M222 128 H290 A66 66 0 0 1 290 260 H222 V226 H288 A32 32 0 0 0 288 162 H222 Z" '
                 'fill="url(#rq-white)"/>')
    # the tie, as the leg: knot under the bowl, blade going down to the right
    parts.append('<g transform="rotate(-24 262 262)">'
                 '<path d="M244 258 H284 L278 290 H250 Z" fill="#9e0b12"/>'
                 '<path d="M250 292 H278 L300 376 L264 414 L228 376 Z" fill="url(#rq-red)"/>'
                 '<path d="M264 292 L270 300 L264 400 L258 300 Z" fill="#000" fill-opacity=".16"/>'
                 '</g>')
    return parts


def emblem():
    return "\n    ".join(reticle() + monogram())


def svg(body, width, height, title="Requiem"):
    return (f'<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 {width} {height}" width="{width}" height="{height}" '
            f'role="img" aria-label="{title}">\n  <title>{title}</title>\n  <defs>{DEFS}\n  </defs>\n  {body}\n</svg>\n')


def tile():
    return (f'<rect width="512" height="512" rx="104" fill="{INK}"/>\n'
            f'  <rect x="3" y="3" width="506" height="506" rx="101" fill="none" stroke="#ffffff" stroke-opacity=".08" stroke-width="6"/>\n'
            f'  <g transform="translate(56 56) scale(.78)">\n    {emblem()}\n  </g>')


# ---------------------------------------------------------------- the wordmark
# A heavy condensed sans on a 100-unit cap height, square cuts, 18-unit stems.
LETTERS = {
    "R": (66, ["M0 0 H36 A27 27 0 0 1 40 53.5 L66 100 H46 L23 56 H18 V100 H0 Z M18 16 V40 H35 A12 12 0 0 0 35 16 Z"]),
    "E": (56, ["M0 0 H56 V16 H18 V42 H48 V58 H18 V84 H56 V100 H0 Z"]),
    "Q": (66, ["M22 0 H44 A22 22 0 0 1 66 22 V78 A22 22 0 0 1 44 100 H22 A22 22 0 0 1 0 78 V22 A22 22 0 0 1 22 0 Z "
               "M24 16 A6 6 0 0 0 18 22 V78 A6 6 0 0 0 24 84 H42 A6 6 0 0 0 48 78 V22 A6 6 0 0 0 42 16 Z"],
          ["M38 68 H56 L78 110 H60 Z"]),
    "U": (66, ["M0 0 H18 V72 A12 12 0 0 0 30 84 H36 A12 12 0 0 0 48 72 V0 H66 V74 A26 26 0 0 1 40 100 H26 A26 26 0 0 1 0 74 Z"]),
    "I": (18, ["M0 0 H18 V100 H0 Z"]),
    "M": (84, ["M0 0 H22 L42 56 L62 0 H84 V100 H66 V42 L49 88 H35 L18 42 V100 H0 Z"]),
}


def wordmark(text="REQUIEM", gap=16):
    """(svg, total width) for a 100-unit cap height; the Q's tail is red."""
    x, out = 0, []
    for ch in text:
        entry = LETTERS[ch]
        width, paths = entry[0], entry[1]
        out.append(f'<path transform="translate({x} 0)" d="{" ".join(paths)}" fill-rule="evenodd" fill="url(#rq-white)"/>')
        if len(entry) > 2:
            out.append(f'<path transform="translate({x} 0)" d="{" ".join(entry[2])}" fill="{RED}"/>')
        x += width + gap
    return "\n      ".join(out), x - gap


def banner():
    words, width = wordmark()
    scale = 0.92
    left = 420
    bars = []
    x = 1010
    for w, g in ((6, 4), (2, 3), (4, 5), (2, 2), (8, 4), (3, 6), (2, 3), (5, 4), (2, 5), (7, 3), (3, 4), (2, 0)):
        bars.append(f'<rect x="{x}" y="112" width="{w}" height="92" fill="{WHITE}" fill-opacity=".22"/>')
        x += w + g
    return f"""<linearGradient id="bn-bg" x1="0" y1="0" x2="1" y2="1">
      <stop offset="0" stop-color="#141416"/><stop offset=".6" stop-color="#0a0a0b"/><stop offset="1" stop-color="#050506"/>
    </linearGradient>
    <radialGradient id="bn-glow" cx=".5" cy=".5" r=".5">
      <stop offset="0" stop-color="{RED}" stop-opacity=".30"/><stop offset="1" stop-color="{RED}" stop-opacity="0"/>
    </radialGradient>
  </defs>
  <rect width="1280" height="400" fill="url(#bn-bg)"/>
  <circle cx="210" cy="200" r="230" fill="url(#bn-glow)"/>
  <rect x="0" y="392" width="1280" height="8" fill="{RED}"/>
  <g transform="translate(60 40) scale(.625)">
    {emblem()}
  </g>
  <g transform="translate({left} 112) scale({scale})">
      {words}
  </g>
  <rect x="{left}" y="236" width="{width * scale:.0f}" height="4" fill="{RED}"/>
  <text x="{left}" y="290" fill="#a9a9ae"
        font-family="Bahnschrift, 'DIN Alternate', 'Segoe UI', Helvetica, Arial, sans-serif"
        font-size="22" font-weight="600" letter-spacing="7">REMASTER  ·  MOD SDK  ·  HITMAN: BLOOD MONEY</text>
  {"".join(bars)}"""


def render(svg_path, png_path, width, height=None):
    """Renders an SVG to a transparent PNG with Edge, without a window."""
    height = height or width
    html = pathlib.Path(tempfile.gettempdir()) / "requiem_brand.html"
    html.write_text(f'<html><body style="margin:0;background:transparent">'
                    f'<img src="{svg_path.as_uri()}" width="{width}" height="{height}"></body></html>', encoding="utf-8")
    subprocess.run([EDGE, "--headless", "--disable-gpu", "--hide-scrollbars", f"--window-size={width},{height}",
                    "--default-background-color=00000000", f"--screenshot={png_path}", html.as_uri()],
                   check=True, capture_output=True, timeout=60)
    return Image.open(png_path).convert("RGBA").crop((0, 0, width, height))


def main():
    (ASSETS / "emblem.svg").write_text(svg(emblem(), 512, 512), encoding="utf-8")
    (ASSETS / "logo.svg").write_text(svg(tile(), 512, 512), encoding="utf-8")
    head, rest = banner().split("</defs>", 1)
    (ASSETS / "banner.svg").write_text(
        f'<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 1280 400" width="1280" height="400" role="img" '
        f'aria-label="Requiem — remaster and mod SDK for Hitman: Blood Money">\n  <title>Requiem</title>\n'
        f'  <defs>{DEFS}\n    {head}</defs>{rest}\n</svg>\n', encoding="utf-8")

    work = pathlib.Path(tempfile.mkdtemp(prefix="requiem_brand_"))
    big = render(ASSETS / "logo.svg", work / "logo.png", 512)
    sizes = [16, 24, 32, 48, 64, 128, 256]
    frames = [big.resize((s, s), Image.LANCZOS) for s in sizes]
    frames[-1].save(ASSETS / "requiem.ico", sizes=[(s, s) for s in sizes], append_images=frames[:-1])
    big.resize((256, 256), Image.LANCZOS).save(ASSETS / "logo.png")
    render(ASSETS / "banner.svg", work / "banner.png", 1280, 400).save(work / "banner.png")

    # The in-game menu's mark, 96 px, as a C array.
    menu = render(ASSETS / "emblem.svg", work / "menu.png", 512).resize((96, 96), Image.LANCZOS)
    data = menu.tobytes()
    lines = [", ".join(f"0x{b:02X}" for b in data[i:i + 24]) for i in range(0, len(data), 24)]
    (ROOT / "src" / "requiem" / "BrandLogo.h").write_text(
        "// Requiem's emblem for the in-game menu: 96x96 RGBA, written by tools/brand.py (do not edit).\n"
        "#pragma once\n\nnamespace BrandLogo\n{\n    constexpr int SIZE = 96;\n"
        "    inline const unsigned char RGBA[SIZE * SIZE * 4] = {\n        " + ",\n        ".join(lines) + "\n    };\n}\n",
        encoding="utf-8")
    print(f"written; previews in {work}")


if __name__ == "__main__":
    main()
