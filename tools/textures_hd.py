"""HD replacements for the textures Requiem dumped.

Reads Requiem\\textures\\dump\\<hash>.dds (written by the game with [Textures] dump=1),
enlarges each picture and writes Requiem\\textures\\replace\\<hash>.dds, which Requiem
binds in place of the game's texture from the next start.

    python tools\\textures_hd.py                     # Real-ESRGAN x4 (realesrgan-ncnn-vulkan)
    python tools\\textures_hd.py --tint              # test: Lanczos x2 tinted red, to see what is replaced
    python tools\\textures_hd.py --max 2048 --min 32 --only 1a2b3c… --force

- Colour goes through Real-ESRGAN (realesrgan-x4plus). Alpha goes through it too, on its
  own as a grey picture, so cut-outs (foliage, fences, hair) get sharp edges instead of
  a blurred Lanczos outline.
- Most of the game's textures repeat (walls, floors, cloth): each picture is padded with
  its own opposite edges before the upscale and cropped after, so the enlarged texture
  still tiles without a seam.
- The colours stay the original's: Real-ESRGAN's detail is kept, its low frequencies
  (where it greys the game's tints) are replaced by those of the plain enlargement.
- Normal maps (bluish pictures centred on 128, 128, 255) are renormalised after the
  upscale: Real-ESRGAN treats them as colours and shortens the vectors.
- Mip levels are each computed from the full picture, and for cut-outs the alpha of
  every level is rescaled to keep the coverage of the first one: without it, foliage
  and fences thin out and vanish in the distance (the alpha test keeps fewer pixels
  as the averages fall under the threshold).
- Output: DXT1 when the picture is opaque, DXT5 otherwise, with every mip level.
  The game is a 32-bit program: --max caps the size (1024 by default: the game has 2 GB of address space).
- Textures too small to gain anything (--min, 32 px by default) and formats Pillow does
  not read (A8, palettes) are skipped.
- A replacement already present is kept unless --force is given.

The pictures belong to IO Interactive: neither the dump nor the replacements go into
the repository.
"""
import argparse
import io
import os
import struct
import subprocess
import sys
import tempfile
from pathlib import Path

from PIL import Image, ImageOps

GAME = Path(r"C:\Program Files (x86)\Steam\steamapps\common\Hitman Blood Money")
ESRGAN = Path(r"C:\Divers\Développements divers\_telechargements\realesrgan\realesrgan-ncnn-vulkan.exe")

DDSD_MIPMAPCOUNT = 0x20000
DDSCAPS_COMPLEX = 0x8
DDSCAPS_MIPMAP = 0x400000


ALPHA_TEST = 128  # the game's alpha-test reference (D3DRS_ALPHAREF) for cut-outs


def coverage(alpha: Image.Image, scale: float = 1.0) -> float:
    """Share of pixels that pass the alpha test once alpha is multiplied by "scale"."""
    histogram = alpha.histogram()
    threshold = ALPHA_TEST / scale if scale > 0 else 256
    passed = sum(count for value, count in enumerate(histogram) if value >= threshold)
    return passed / max(1, sum(histogram))


def keep_coverage(level: Image.Image, target: float) -> Image.Image:
    """Rescales the alpha of a mip level so that as many pixels pass the test as in level 0."""
    alpha = level.getchannel("A")
    if coverage(alpha) >= target or target <= 0.0:
        return level
    low, high = 1.0, 8.0
    for _ in range(12):
        middle = (low + high) / 2
        if coverage(alpha, middle) < target:
            low = middle
        else:
            high = middle
    level = level.copy()
    level.putalpha(alpha.point(lambda v: min(255, int(v * high + 0.5))))
    return level


def encode_dds(image: Image.Image, alpha: bool, cutout: bool = False) -> bytes:
    """Every mip level of "image" in one DXT1/DXT5 DDS file."""
    fmt = "DXT5" if alpha else "DXT1"
    levels = []
    level = image
    target = coverage(image.getchannel("A")) if cutout else 0.0
    while True:
        buffer = io.BytesIO()
        level.save(buffer, "DDS", pixel_format=fmt)
        levels.append(buffer.getvalue())
        if level.width == 1 and level.height == 1:
            break
        # From the full picture each time: halving the previous level piles up the blur.
        level = image.resize((max(1, level.width // 2), max(1, level.height // 2)), Image.LANCZOS,
                             reducing_gap=3.0)
        if cutout:
            level = keep_coverage(level, target)
    header = bytearray(levels[0][:128])
    flags, = struct.unpack_from("<I", header, 8)
    struct.pack_into("<I", header, 8, flags | DDSD_MIPMAPCOUNT)
    struct.pack_into("<I", header, 28, len(levels))
    caps, = struct.unpack_from("<I", header, 108)
    struct.pack_into("<I", header, 108, caps | DDSCAPS_COMPLEX | DDSCAPS_MIPMAP)
    return bytes(header) + b"".join(data[128:] for data in levels)


def has_alpha(image: Image.Image) -> bool:
    return image.mode == "RGBA" and image.getchannel("A").getextrema()[0] < 250


def is_cutout(alpha: Image.Image) -> bool:
    """Alpha mostly made of fully opaque and fully clear pixels: an alpha-tested cut-out."""
    histogram = alpha.histogram()
    extremes = sum(histogram[:16]) + sum(histogram[240:])
    return extremes / max(1, sum(histogram)) > 0.85


def is_normal_map(image: Image.Image) -> bool:
    from PIL import ImageStat
    r, g, b = ImageStat.Stat(image.convert("RGB").resize((32, 32), Image.BILINEAR)).mean
    return b > 200 and abs(r - 128) < 24 and abs(g - 128) < 24


def renormalise(image: Image.Image) -> Image.Image:
    import numpy as np
    v = np.asarray(image.convert("RGB"), dtype=np.float32) / 127.5 - 1.0
    length = np.sqrt((v ** 2).sum(axis=2, keepdims=True))
    v = v / np.maximum(length, 1e-4)
    return Image.fromarray(np.clip((v + 1.0) * 127.5 + 0.5, 0, 255).astype(np.uint8), "RGB")


def keep_colours(enlarged: Image.Image, original: Image.Image) -> Image.Image:
    """Real-ESRGAN's detail with the original's colours.

    The model was trained on photographs and pulls the game's tints toward grey (rust,
    paint, skin lose their colour). The low frequencies of the result are replaced by
    those of the original enlarged plainly: the shapes stay sharp, the colours stay IOI's."""
    import numpy as np
    from PIL import ImageFilter
    radius = max(2.0, enlarged.width / original.width * 1.5)
    plain = original.convert("RGB").resize(enlarged.size, Image.LANCZOS)
    blur = ImageFilter.GaussianBlur(radius)
    detail = np.asarray(enlarged, dtype=np.float32) - np.asarray(enlarged.filter(blur), dtype=np.float32)
    base = np.asarray(plain.filter(blur), dtype=np.float32)
    return Image.fromarray(np.clip(base + detail + 0.5, 0, 255).astype(np.uint8), "RGB")


def margin_of(image: Image.Image) -> int:
    return max(4, min(32, min(image.size) // 8))


def wrap_pad(image: Image.Image, margin: int) -> Image.Image:
    """The picture surrounded by its own opposite edges, as the GPU sees a repeating texture."""
    w, h = image.size
    margin = min(margin, w, h)
    padded = Image.new(image.mode, (w + 2 * margin, h + 2 * margin))
    for dx in (-1, 0, 1):
        for dy in (-1, 0, 1):
            padded.paste(image, (margin + dx * w, margin + dy * h))
    return padded


def esrgan(sources: list[Path], work: Path) -> dict[str, Image.Image]:
    """Real-ESRGAN x4 on the colour (and the alpha) of every source, one run over a folder.

    Returns "<stem>" (colour) and "<stem>.a" (alpha, grey) pictures, padding removed."""
    inputs, outputs = work / "in", work / "out"
    inputs.mkdir()
    outputs.mkdir()
    margins = {}
    for source in sources:
        rgba = Image.open(source).convert("RGBA")
        margin = margins[source.stem] = min(margin_of(rgba), rgba.width, rgba.height)
        wrap_pad(rgba.convert("RGB"), margin).save(inputs / (source.stem + ".png"))
        if has_alpha(rgba):
            wrap_pad(rgba.getchannel("A").convert("RGB"), margin).save(inputs / (source.stem + ".a.png"))
    subprocess.run([str(ESRGAN), "-i", str(inputs), "-o", str(outputs), "-n", "realesrgan-x4plus", "-f", "png"],
                   check=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, cwd=ESRGAN.parent)
    result = {}
    for picture in outputs.glob("*.png"):
        stem = picture.stem
        margin = margins[stem[:-2] if stem.endswith(".a") else stem] * 4
        with Image.open(picture) as enlarged:
            box = (margin, margin, enlarged.width - margin, enlarged.height - margin)
            result[stem] = enlarged.convert("RGB").crop(box)
    return result


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--game", type=Path, default=GAME)
    parser.add_argument("--tint", action="store_true", help="test: Lanczos x2 tinted red instead of Real-ESRGAN")
    parser.add_argument("--max", type=int, default=1024, help="largest side of a replacement")
    parser.add_argument("--min", type=int, default=32, help="smaller textures are skipped")
    parser.add_argument("--only", nargs="*", default=[], help="hashes to process (default: all)")
    parser.add_argument("--force", action="store_true", help="redo replacements that already exist")
    parser.add_argument("--batch", type=int, default=40, help="textures per Real-ESRGAN run")
    args = parser.parse_args()

    dump = args.game / "Requiem" / "textures" / "dump"
    replace = args.game / "Requiem" / "textures" / "replace"
    replace.mkdir(parents=True, exist_ok=True)
    if not args.tint and not ESRGAN.exists():
        print(f"Real-ESRGAN not found: {ESRGAN}")
        return 1

    todo, skipped = [], 0
    for source in sorted(dump.glob("*.dds")):
        if args.only and source.stem not in args.only:
            continue
        if (replace / source.name).exists() and not args.force:
            continue
        try:
            with Image.open(source) as image:
                image.load()
                if max(image.size) < args.min:
                    skipped += 1
                    continue
        except Exception:
            skipped += 1
            continue
        todo.append(source)
    print(f"{len(todo)} texture(s) to process, {skipped} skipped (too small or unreadable)")

    written = 0
    total = 0
    normals = 0
    cutouts = 0
    for start in range(0, len(todo), args.batch):
        batch = todo[start:start + args.batch]
        with tempfile.TemporaryDirectory() as temp:
            colours = {} if args.tint else esrgan(batch, Path(temp))
            for source in batch:
                original = Image.open(source)
                original.load()
                rgba = original.convert("RGBA")
                scale = 2 if args.tint else 4
                size = (rgba.width * scale, rgba.height * scale)
                while max(size) > args.max and min(size) > 1:
                    size = (size[0] // 2, size[1] // 2)
                if args.tint:
                    colour = rgba.convert("RGB").resize(size, Image.LANCZOS)
                    colour = Image.blend(colour, Image.new("RGB", size, (255, 0, 0)), 0.45)
                else:
                    colour = keep_colours(colours[source.stem], rgba).resize(size, Image.LANCZOS)
                    if is_normal_map(rgba):
                        colour = renormalise(colour)
                        normals += 1
                alpha = has_alpha(rgba)
                cutout = alpha and is_cutout(rgba.getchannel("A"))
                result = colour.convert("RGBA")
                if alpha:
                    enlarged = colours.get(source.stem + ".a")
                    if enlarged is not None:
                        mask = enlarged.convert("L").resize(size, Image.LANCZOS)
                    else:
                        mask = rgba.getchannel("A").resize(size, Image.LANCZOS)
                    result.putalpha(mask)
                    cutouts += cutout
                data = encode_dds(result, alpha, cutout)
                (replace / source.name).write_bytes(data)
                written += 1
                total += len(data)
        print(f"  {min(start + args.batch, len(todo))}/{len(todo)}")
    print(f"{written} replacement(s) written to {replace} ({total / 1048576:.0f} MB), "
          f"{normals} normal map(s), {cutouts} cut-out(s)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
