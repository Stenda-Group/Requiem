"""HD replacements for the textures Requiem dumped.

Reads Requiem\\textures\\dump\\<hash>.dds (written by the game with [Textures] dump=1),
enlarges each picture and writes Requiem\\textures\\replace\\<hash>.dds, which Requiem
binds in place of the game's texture from the next start.

    python tools\\textures_hd.py                     # Real-ESRGAN x4 (realesrgan-ncnn-vulkan)
    python tools\\textures_hd.py --tint              # test: Lanczos x2 tinted red, to see what is replaced
    python tools\\textures_hd.py --upgrade           # redo those made under a lower --max
    python tools\\textures_hd.py --max 2048 --min 32 --only 1a2b3c… --force

- Colour goes through Real-ESRGAN (realesrgan-x4plus). Alpha goes through it too, on its
  own as a grey picture, so cut-outs (foliage, fences, hair) get sharp edges instead of
  a blurred Lanczos outline.
- Most of the game's textures repeat (walls, floors, cloth): each picture is padded with
  its own opposite edges before the upscale and cropped after, so the enlarged texture
  still tiles without a seam.
- The colours stay the original's: Real-ESRGAN's detail is kept, its low frequencies
  (where it greys the game's tints) are replaced by those of the plain enlargement.
- Fine grain (grass, gravel, plaster, detail maps) that Real-ESRGAN wiped as noise is
  put back from the plain enlargement, measured texture by texture.
- Normal maps (bluish pictures centred on 128, 128, 255) are renormalised after the
  upscale: Real-ESRGAN treats them as colours and shortens the vectors.
- Mip levels are each computed from the full picture, and for cut-outs the alpha of
  every level is rescaled to keep the coverage of the first one: without it, foliage
  and fences thin out and vanish in the distance (the alpha test keeps fewer pixels
  as the averages fall under the threshold).
- Output: DXT1 when the picture is opaque, DXT5 otherwise, with every mip level.
  The blocks are encoded here, not by Pillow: each 4 x 4 block's colours are fitted
  along their principal axis, then the two end colours are refined by least squares
  (cluster fit). Same size and same cost in game, about 2 dB better than Pillow's
  encoder (a third less compression error), measured on the game's own textures.
  --max caps the size (2048 by default). Requiem keeps the replacements in video memory
  only, so their size no longer weighs on the game's 2 GB of address space.
- Textures too small to gain anything (--min, 32 px by default), thin ones (a side under
  16 px: gradients and lookup tables, which are data) and formats Pillow does not read
  (A8, palettes) are skipped.
- Every Real-ESRGAN output is checked against its input: the program sometimes writes a
  black picture without an error. A failed one is redone alone, then enlarged plainly.
- A replacement already present is kept unless --force is given; --upgrade redoes only
  those smaller than --max now allows (made under an older, lower cap).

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

import numpy as np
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


# --- Block compression (BC1 = DXT1 colour, BC3 = DXT5 alpha) -------------------------

BC1_WEIGHTS = np.array([[1.0, 0.0], [0.0, 1.0], [2 / 3, 1 / 3], [1 / 3, 2 / 3]])


def to_blocks(pixels: np.ndarray) -> np.ndarray:
    """(H, W, C) with H and W multiples of 4 -> (blocks, 16, C), in row order."""
    h, w, c = pixels.shape
    return pixels.reshape(h // 4, 4, w // 4, 4, c).transpose(0, 2, 1, 3, 4).reshape(-1, 16, c)


def quantise_565(colour: np.ndarray) -> np.ndarray:
    """0..255 floats -> the 5:6:5 integers of the colour."""
    r = np.clip(np.round(colour[..., 0] * 31 / 255), 0, 31)
    g = np.clip(np.round(colour[..., 1] * 63 / 255), 0, 63)
    b = np.clip(np.round(colour[..., 2] * 31 / 255), 0, 31)
    return np.stack([r, g, b], -1)


def expand_565(q: np.ndarray) -> np.ndarray:
    return q * np.array([255 / 31, 255 / 63, 255 / 31])


def bc1_palette(e0: np.ndarray, e1: np.ndarray) -> np.ndarray:
    return np.stack([e0, e1, (2 * e0 + e1) / 3, (e0 + 2 * e1) / 3], 1)


def nearest(pixels: np.ndarray, palette: np.ndarray) -> tuple[np.ndarray, np.ndarray]:
    """Index of the nearest palette entry for each pixel, and each block's squared error."""
    distance = ((pixels[:, :, None, :] - palette[:, None, :, :]) ** 2).sum(-1)
    index = distance.argmin(-1)
    return index, np.take_along_axis(distance, index[..., None], -1)[..., 0].sum(-1)


def encode_bc1(pixels: np.ndarray) -> np.ndarray:
    """(blocks, 16, 3) 0..255 -> (blocks, 8) bytes, four-colour mode only."""
    pixels = pixels.astype(np.float64)
    mean = pixels.mean(1, keepdims=True)
    centred = pixels - mean
    covariance = np.einsum("nki,nkj->nij", centred, centred)
    # Principal axis by power iteration, from the grey diagonal.
    axis = np.full((len(pixels), 3), 1 / np.sqrt(3))
    for _ in range(8):
        axis = np.einsum("nij,nj->ni", covariance, axis)
        axis /= np.linalg.norm(axis, axis=1, keepdims=True) + 1e-9
    along = np.einsum("nki,ni->nk", centred, axis)
    q0 = quantise_565(mean[:, 0] + axis * along.max(1, keepdims=True))
    q1 = quantise_565(mean[:, 0] + axis * along.min(1, keepdims=True))
    index, error = nearest(pixels, bc1_palette(expand_565(q0), expand_565(q1)))
    for _ in range(3):
        # Least squares: the two end colours that best fit the chosen indices.
        a = BC1_WEIGHTS[index]
        ata = np.einsum("nki,nkj->nij", a, a) + np.eye(2) * 1e-6
        solution = np.linalg.solve(ata, np.einsum("nki,nkj->nij", a, pixels))
        n0 = quantise_565(np.clip(solution[:, 0], 0, 255))
        n1 = quantise_565(np.clip(solution[:, 1], 0, 255))
        new_index, new_error = nearest(pixels, bc1_palette(expand_565(n0), expand_565(n1)))
        better = new_error < error
        q0 = np.where(better[:, None], n0, q0)
        q1 = np.where(better[:, None], n1, q1)
        index = np.where(better[:, None], new_index, index)
        error = np.where(better, new_error, error)
    c0 = (q0[:, 0].astype(np.uint32) << 11) | (q0[:, 1].astype(np.uint32) << 5) | q0[:, 2].astype(np.uint32)
    c1 = (q1[:, 0].astype(np.uint32) << 11) | (q1[:, 1].astype(np.uint32) << 5) | q1[:, 2].astype(np.uint32)
    # Four-colour mode needs c0 > c1: swap the ends (and their indices) where it is not so.
    swap = c0 < c1
    c0, c1 = np.where(swap, c1, c0), np.where(swap, c0, c1)
    index = np.where(swap[:, None], np.array([1, 0, 3, 2])[index], index)
    # Equal ends: every index 0 (both modes then read the same colour).
    index = np.where((c0 == c1)[:, None], 0, index)
    bits = (index.astype(np.uint32) << (2 * np.arange(16, dtype=np.uint32))).sum(1, dtype=np.uint64).astype(np.uint32)
    out = np.zeros((len(pixels), 8), np.uint8)
    out[:, 0], out[:, 1] = c0 & 0xFF, c0 >> 8
    out[:, 2], out[:, 3] = c1 & 0xFF, c1 >> 8
    for i in range(4):
        out[:, 4 + i] = (bits >> (8 * i)) & 0xFF
    return out


def encode_bc3_alpha(alpha: np.ndarray) -> np.ndarray:
    """(blocks, 16) 0..255 -> (blocks, 8) bytes: eight-value mode between the block's extremes."""
    alpha = alpha.astype(np.float64)
    a0 = alpha.max(1)
    a1 = alpha.min(1)
    steps = np.arange(1, 7) / 7
    palette = np.concatenate([a0[:, None], a1[:, None], a0[:, None] * (1 - steps) + a1[:, None] * steps], 1)
    index = np.abs(alpha[:, :, None] - palette[:, None, :]).argmin(-1)
    index = np.where((a0 == a1)[:, None], 0, index)
    bits = (index.astype(np.uint64) << (3 * np.arange(16, dtype=np.uint64))).sum(1, dtype=np.uint64)
    out = np.zeros((len(alpha), 8), np.uint8)
    out[:, 0] = a0.astype(np.uint8)
    out[:, 1] = a1.astype(np.uint8)
    for i in range(6):
        out[:, 2 + i] = ((bits >> np.uint64(8 * i)) & np.uint64(0xFF)).astype(np.uint8)
    return out


def encode_level(level: Image.Image, alpha: bool) -> bytes:
    """One mip level, as DXT1 (opaque) or DXT5 blocks; sizes under 4 are padded by repetition."""
    pixels = np.asarray(level.convert("RGBA"))
    h, w = pixels.shape[:2]
    padded = np.pad(pixels, ((0, (-h) % 4), (0, (-w) % 4), (0, 0)), mode="edge")
    blocks = to_blocks(padded)
    colour = encode_bc1(blocks[..., :3])
    if not alpha:
        return colour.tobytes()
    return np.concatenate([encode_bc3_alpha(blocks[..., 3]), colour], 1).tobytes()


def dds_header(width: int, height: int, levels: int, alpha: bool) -> bytes:
    DDSD = 0x1 | 0x2 | 0x4 | 0x1000 | 0x80000 | DDSD_MIPMAPCOUNT  # caps, height, width, pixel format, linear size
    block = 16 if alpha else 8
    linear = max(1, (width + 3) // 4) * max(1, (height + 3) // 4) * block
    header = struct.pack("<4sIIIIIII", b"DDS ", 124, DDSD, height, width, linear, 0, levels)
    header += b"\0" * 44
    header += struct.pack("<II4sIIIII", 32, 0x4, b"DXT5" if alpha else b"DXT1", 0, 0, 0, 0, 0)  # DDPF_FOURCC
    header += struct.pack("<IIIII", 0x1000 | DDSCAPS_COMPLEX | DDSCAPS_MIPMAP, 0, 0, 0, 0)
    assert len(header) == 128
    return header


def encode_dds(image: Image.Image, alpha: bool, cutout: bool = False) -> bytes:
    """Every mip level of "image" in one DXT1/DXT5 DDS file."""
    levels = []
    level = image
    target = coverage(image.getchannel("A")) if cutout else 0.0
    while True:
        levels.append(encode_level(level, alpha))
        if level.width == 1 and level.height == 1:
            break
        # From the full picture each time: halving the previous level piles up the blur.
        level = image.resize((max(1, level.width // 2), max(1, level.height // 2)), Image.LANCZOS,
                             reducing_gap=3.0)
        if cutout:
            level = keep_coverage(level, target)
    return dds_header(image.width, image.height, len(levels), alpha) + b"".join(levels)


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


def high_frequencies(image: Image.Image) -> float:
    import numpy as np
    from PIL import ImageFilter
    a = np.asarray(image, dtype=np.float32)
    return float(np.abs(a - np.asarray(image.filter(ImageFilter.GaussianBlur(1.0)), dtype=np.float32)).mean())


def restore_grain(enlarged: Image.Image, original: Image.Image) -> Image.Image:
    """The original's fine grain, put back where Real-ESRGAN wiped it.

    The model takes fine grain for noise: grass, gravel, plaster, cloth and the detail
    maps came out as flat paint (about one channel in seven). Brought back to the
    source's size, the result is compared with the source; when it kept less than 70 %
    of its high frequencies, those of the plain enlargement are added back, the more so
    the more were lost."""
    import numpy as np
    from PIL import ImageFilter
    original = original.convert(enlarged.mode)
    before = high_frequencies(original)
    if before < 1.5:
        return enlarged
    ratio = high_frequencies(enlarged.resize(original.size, Image.BOX)) / before
    if ratio >= 0.7:
        return enlarged
    plain = original.resize(enlarged.size, Image.LANCZOS)
    blur = ImageFilter.GaussianBlur(enlarged.width / original.width)
    grain = np.asarray(plain, dtype=np.float32) - np.asarray(plain.filter(blur), dtype=np.float32)
    weight = min(1.0, (0.85 - ratio) / 0.85 * 1.2)
    result = np.asarray(enlarged, dtype=np.float32) + grain * weight
    return Image.fromarray(np.clip(result + 0.5, 0, 255).astype(np.uint8), enlarged.mode)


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
    run_esrgan(inputs, outputs)
    # Real-ESRGAN sometimes writes a black picture without any error (seen on a run of 2,500
    # textures: the alpha of hundreds of them came out at 0 and the game drew noise). Each
    # output is checked against its input; a failed one is redone alone, then given up
    # (the caller falls back to a plain enlargement).
    failed = [p for p in inputs.glob("*.png") if not valid(p, outputs / p.name)]
    if failed:
        retry_in, retry_out = work / "retry_in", work / "retry_out"
        retry_in.mkdir()
        retry_out.mkdir()
        for picture in failed:
            picture.replace(retry_in / picture.name)
            (outputs / picture.name).unlink(missing_ok=True)
            single = retry_in / "one"
            single.mkdir(exist_ok=True)
            (retry_in / picture.name).replace(single / picture.name)
            run_esrgan(single, retry_out)
            if valid(single / picture.name, retry_out / picture.name):
                (retry_out / picture.name).replace(outputs / picture.name)
            else:
                print(f"    Real-ESRGAN failed on {picture.name}: plain enlargement")
            (single / picture.name).unlink()
    result = {}
    for picture in outputs.glob("*.png"):
        stem = picture.stem
        margin = margins[stem[:-2] if stem.endswith(".a") else stem] * 4
        with Image.open(picture) as enlarged:
            box = (margin, margin, enlarged.width - margin, enlarged.height - margin)
            result[stem] = enlarged.convert("RGB").crop(box)
    return result


def run_esrgan(inputs: Path, outputs: Path) -> None:
    subprocess.run([str(ESRGAN), "-i", str(inputs), "-o", str(outputs), "-n", "realesrgan-x4plus", "-f", "png"],
                   check=False, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, cwd=ESRGAN.parent)


def valid(source: Path, enlarged: Path) -> bool:
    """The enlarged picture exists and, brought back to the source's size, looks like it."""
    if not enlarged.exists():
        return False
    from PIL import ImageChops, ImageStat
    with Image.open(source) as a, Image.open(enlarged) as b:
        small = b.convert("RGB").resize(a.size, Image.BOX)
        difference = ImageStat.Stat(ImageChops.difference(a.convert("RGB"), small)).mean
    return max(difference) < 24


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--game", type=Path, default=GAME)
    parser.add_argument("--tint", action="store_true", help="test: Lanczos x2 tinted red instead of Real-ESRGAN")
    parser.add_argument("--max", type=int, default=2048, help="largest side of a replacement")
    parser.add_argument("--min", type=int, default=32, help="smaller textures are skipped")
    parser.add_argument("--only", nargs="*", default=[], help="hashes to process (default: all)")
    parser.add_argument("--force", action="store_true", help="redo replacements that already exist")
    parser.add_argument("--upgrade", action="store_true",
                        help="redo the replacements smaller than --max now allows")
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
        existing = replace / source.name
        try:
            with Image.open(source) as image:
                image.load()
                if existing.exists() and not args.force:
                    if not args.upgrade:
                        continue
                    with existing.open("rb") as file:
                        height, width = struct.unpack_from("<II", file.read(20), 12)
                    if max(width, height) >= min(args.max, max(image.size) * 4):
                        continue
                # Gradients and lookup tables (1 x 256 ramps…) are data, not pictures.
                if max(image.size) < args.min or min(image.size) < 16:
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
                elif source.stem not in colours:
                    colour = rgba.convert("RGB").resize(size, Image.LANCZOS)
                else:
                    colour = restore_grain(keep_colours(colours[source.stem], rgba), rgba.convert("RGB"))
                    colour = colour.resize(size, Image.LANCZOS)
                    if is_normal_map(rgba):
                        colour = renormalise(colour)
                        normals += 1
                alpha = has_alpha(rgba)
                cutout = alpha and is_cutout(rgba.getchannel("A"))
                result = colour.convert("RGBA")
                if alpha:
                    enlarged = colours.get(source.stem + ".a")
                    if enlarged is not None:
                        mask = enlarged.convert("L")
                        if not cutout:
                            mask = restore_grain(mask, rgba.getchannel("A"))
                        mask = mask.resize(size, Image.LANCZOS)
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
