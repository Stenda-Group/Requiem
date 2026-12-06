"""Publishes the HD textures on GitHub, as a host for the launcher's download.

    python tools/publish_textures.py --tag textures-<n> [--dry-run]

- the textures are the ones made on this PC, in the game's Requiem\\textures folder
  (replace\\*.dds and generated.txt): only those the manifest lists, and only when none is
  left to make with the current recipe ("Requiem.exe --hd check", from build\\launcher): a
  pack made before a recipe change shows as missing in every player's launcher (it
  happened with textures-1, made before the grain fix);
- GitHub refuses a release file over 2 GiB: they go in two zips of about the same size,
  each one complete on its own (requiem-hd-textures-1.zip, -2.zip), laid out as the
  Requiem folder (textures/replace/...). generated.txt, which tells the launcher the
  textures are made, is in the LAST zip: extract them in order;
- the release is a pre-release that is never "latest": neither the launcher nor the
  in-game update (both read /releases/latest) sees it, and publish.py never deletes a
  "textures-<n>" release;
- the SHA-256 of each zip is in the notes.

The GitHub token comes from `git credential fill` (publish.py); it is never printed.
"""
import argparse
import hashlib
import os
import pathlib
import subprocess
import sys
import urllib.request
import zipfile

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
import publish  # noqa: E402

GAME = pathlib.Path(r"C:\Program Files (x86)\Steam\steamapps\common\Hitman Blood Money")
TEXTURES = GAME / "Requiem" / "textures"
DIST = publish.ROOT / "dist"
PARTS = 2


def check():
    exe = publish.BUILD / "launcher" / "Requiem.exe"
    r = subprocess.run([str(exe), "--hd", "check", str(GAME)], capture_output=True, text=True)
    print("check:", r.stdout.strip())
    if r.returncode != 0:
        sys.exit("textures are still to make with the current recipe: Requiem.exe --hd generate first")


def build():
    lines = (TEXTURES / "generated.txt").read_text(encoding="utf-8").splitlines()[1:]
    files = sorted(TEXTURES / "replace" / (h + ".dds") for h in {l.split(" ")[0] for l in lines if l.strip()})
    absent = [f.name for f in files if not f.exists()]
    if absent:
        sys.exit(f"{len(absent)} textures of the manifest are missing, {absent[0]} the first")
    total = sum(f.stat().st_size for f in files)
    groups, current, size = [], [], 0
    for f in files:
        if len(groups) < PARTS - 1 and size >= total * (len(groups) + 1) / PARTS:
            groups.append(current)
            current = []
        current.append(f)
        size += f.stat().st_size
    groups.append(current)
    paths = []
    for i, group in enumerate(groups, 1):
        path = DIST / f"requiem-hd-textures-{i}.zip"
        part = path.with_suffix(".part")
        with zipfile.ZipFile(part, "w", zipfile.ZIP_DEFLATED, compresslevel=6, allowZip64=True) as z:
            for f in group:
                z.write(f, "textures/replace/" + f.name)
            if i == len(groups):
                z.write(TEXTURES / "generated.txt", "textures/generated.txt")
        os.replace(part, path)
        with zipfile.ZipFile(path) as z:
            if z.testzip() is not None:
                sys.exit(f"{path.name}: damaged")
        print(f"{path.name}: {len(group)} textures, {path.stat().st_size >> 20} MB")
        if path.stat().st_size >= 2 ** 31:
            sys.exit(f"{path.name} is over 2 GiB: raise PARTS")
        paths.append(path)
    return paths, len(files)


def sha256(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for block in iter(lambda: f.read(1 << 20), b""):
            h.update(block)
    return h.hexdigest()


def upload(url, path):
    # Streamed from the file: a zip of more than a gigabyte is not read into memory.
    with open(path, "rb") as f:
        req = urllib.request.Request(url, data=f, method="POST")
        req.add_header("Authorization", "Bearer " + publish.token())
        req.add_header("Accept", "application/vnd.github+json")
        req.add_header("User-Agent", "requiem-publish")
        req.add_header("Content-Type", "application/zip")
        req.add_header("Content-Length", str(path.stat().st_size))
        with urllib.request.urlopen(req, timeout=3600) as r:
            return r.status


def main():
    p = argparse.ArgumentParser()
    p.add_argument("--tag", required=True, help="textures-<n>, one more than the last")
    p.add_argument("--dry-run", action="store_true")
    a = p.parse_args()
    DIST.mkdir(exist_ok=True)
    check()
    paths, count = build()
    lines = [f"`{x.name}` — SHA-256 `{sha256(x)}`" for x in paths]
    notes = (f"The HD textures made by Requiem ({count} of them), where the launcher downloads them from.\n\n"
             "Not a Requiem release: Requiem itself is in the releases marked *Latest*. "
             "To install by hand, extract the zips in order into the game's `Requiem` folder.\n\n"
             "## Checksums\n\n" + "\n\n".join(lines) + "\n")
    print(notes)
    if a.dry_run:
        return
    code, _ = publish.api("GET", f"/repos/{publish.OWNER}/{publish.REPO}/releases/tags/{a.tag}")
    if code == 200:
        sys.exit(f"release {a.tag} already exists: choose another tag")
    code, rel = publish.api("POST", f"/repos/{publish.OWNER}/{publish.REPO}/releases",
                            {"tag_name": a.tag, "target_commitish": "main", "name": f"HD textures ({a.tag})",
                             "body": notes, "draft": False, "prerelease": True, "make_latest": "false"})
    if code != 201:
        sys.exit(f"release not created ({code}): {rel}")
    for path in paths:
        status = upload(rel["upload_url"].split("{")[0] + "?name=" + path.name, path)
        if status != 201:
            sys.exit(f"{path.name} not uploaded ({status})")
        print(f"{path.name} uploaded")
    print(f"published {rel['html_url']}")


if __name__ == "__main__":
    main()
