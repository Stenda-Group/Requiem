"""Publishes the HD texture pack that the launcher downloads.

    python tools/publish_textures.py --tag textures-1 [--source <folder>] [--dry-run]

- the source is the game's Requiem\\textures\\replace (or --source): "<16 hex digits>.dds" files;
- they go into ZIP parts of about 400 MB, "requiem-textures-<k>of<n>.zip" (written to dist/),
  so that an interrupted download resumes part by part;
- the release is tagged "textures-<n>" and marked as a pre-release: it is never the "latest"
  Requiem release, and tools/publish.py never deletes it;
- the SHA-256 of each part goes in the notes, where the launcher reads it (launcher/src/TexturePack.cs).

The GitHub token comes from `git credential fill`; it is never printed.
"""
import argparse
import hashlib
import pathlib
import re
import sys
import zipfile

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
from publish import OWNER, REPO, ROOT, api  # noqa: E402

GAME = pathlib.Path(r"C:\Program Files (x86)\Steam\steamapps\common\Hitman Blood Money")
PART_BYTES = 400 * 1024 * 1024
NAME = re.compile(r"^[0-9a-f]{16}\.dds$")


def parts(files):
    group, size = [], 0
    for f in files:
        if group and size + f.stat().st_size > PART_BYTES:
            yield group
            group, size = [], 0
        group.append(f)
        size += f.stat().st_size
    if group:
        yield group


def main():
    p = argparse.ArgumentParser()
    p.add_argument("--tag", required=True, help="textures-<n>")
    p.add_argument("--source", default=str(GAME / "Requiem" / "textures" / "replace"))
    p.add_argument("--dry-run", action="store_true")
    a = p.parse_args()
    if not re.fullmatch(r"textures-\d+", a.tag):
        sys.exit("the tag must be textures-<n>")

    files = sorted(f for f in pathlib.Path(a.source).iterdir() if NAME.match(f.name))
    if not files:
        sys.exit(f"no texture in {a.source}")
    groups = list(parts(files))
    out = ROOT / "dist" / a.tag
    out.mkdir(parents=True, exist_ok=True)
    archives = []
    for k, group in enumerate(groups, 1):
        path = out / f"requiem-textures-{k}of{len(groups)}.zip"
        with zipfile.ZipFile(path, "w", zipfile.ZIP_DEFLATED, compresslevel=6) as z:
            for f in group:
                z.write(f, f.name)
        sha = hashlib.sha256(path.read_bytes()).hexdigest()
        archives.append((path, sha))
        print(f"{path.name}: {len(group)} textures, {path.stat().st_size // (1024 * 1024)} MB, SHA-256 {sha}")

    total = sum(f.stat().st_size for f in files)
    notes = (f"HD texture pack for Requiem: {len(files)} textures ({total / 1e9:.1f} GB unpacked), "
             f"in {len(groups)} parts. The launcher (Requiem.exe) downloads and installs it.\n\n## Checksums\n\n"
             + "\n\n".join(f"`{p.name}` — SHA-256 `{s}`" for p, s in archives) + "\n")
    if a.dry_run:
        print(notes)
        return

    code, _ = api("GET", f"/repos/{OWNER}/{REPO}/releases/tags/{a.tag}")
    if code == 200:
        sys.exit(f"release {a.tag} already exists: use the next number")
    code, rel = api("POST", f"/repos/{OWNER}/{REPO}/releases",
                    {"tag_name": a.tag, "target_commitish": "main", "name": f"HD textures {a.tag.split('-')[1]}",
                     "body": notes, "draft": False, "prerelease": True})
    if code != 201:
        sys.exit(f"release not created ({code}): {rel}")
    for path, _ in archives:
        upload = rel["upload_url"].split("{")[0] + "?name=" + path.name
        code, asset = api("POST", upload, data=path.read_bytes(), content_type="application/zip")
        if code != 201:
            sys.exit(f"{path.name} not uploaded ({code}): {asset}")
        print(f"uploaded {path.name}")
    print(f"published {rel['html_url']}")


if __name__ == "__main__":
    main()
