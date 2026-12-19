"""Publishes a Requiem release on GitHub.

    python tools/publish.py --notes-file notes.md [--dry-run]

- the version comes from VERSION (0.2.0 -> tag v0.2.0); the commit must already be pushed;
- the release carries three files:
    Requiem.dll and nvCPL.dll, on their own: what the in-game update downloads;
    requiem-v0.2.0.zip, the game folder layout, for a first install by hand and for the
    launcher's installs and updates (Requiem.exe, nvCPL.dll, Requiem/Requiem.dll,
    Requiem/mods/ExampleMod.dll, the SDK header, the third-party licences);
- the SHA-256 of each is appended to the notes, where the in-game update reads it:
  a file whose checksum does not match is never installed;
- only the three most recent releases are kept: older ones are deleted with their tags
  (never a "textures-<n>" release, from the time HD textures were a pack).

The GitHub token comes from `git credential fill`; it is never printed.
Build first (tools\\build.cmd).
"""
import argparse
import hashlib
import json
import pathlib
import subprocess
import sys
import urllib.error
import urllib.request
import zipfile

ROOT = pathlib.Path(__file__).resolve().parent.parent
BUILD = ROOT / "build"
OWNER, REPO = "Stenda-Group", "Requiem"
KEEP = 3


def token():
    r = subprocess.run(["git", "credential", "fill"], input="protocol=https\nhost=github.com\n\n",
                       capture_output=True, text=True, check=True)
    fields = dict(l.split("=", 1) for l in r.stdout.splitlines() if "=" in l)
    return fields["password"]


def api(method, url, body=None, data=None, content_type=None):
    if not url.startswith("http"):
        url = "https://api.github.com" + url
    if body is not None:
        data, content_type = json.dumps(body).encode(), "application/json"
    req = urllib.request.Request(url, data=data, method=method)
    req.add_header("Authorization", "Bearer " + token())
    req.add_header("Accept", "application/vnd.github+json")
    req.add_header("User-Agent", "requiem-publish")
    if content_type:
        req.add_header("Content-Type", content_type)
    try:
        with urllib.request.urlopen(req) as r:
            text = r.read().decode()
            return r.status, json.loads(text) if text else None
    except urllib.error.HTTPError as e:
        text = e.read().decode()
        try:
            return e.code, json.loads(text)
        except ValueError:
            return e.code, text


def build_archive(version, nexus=False):
    """nexus: the Nexus Mods copy (tools\\build_nexus.cmd), from build-nexus, without the launcher:
    Nexus forbids a mod that downloads files, and the launcher installs and updates from GitHub."""
    dist = ROOT / "dist"
    dist.mkdir(exist_ok=True)
    build = ROOT / "build-nexus" if nexus else BUILD
    out = dist / (f"requiem-v{version}-nexus.zip" if nexus else f"requiem-v{version}.zip")
    deps = build / "_deps"
    files = {
        "Requiem.exe": BUILD / "launcher" / "Requiem.exe",
        "nvCPL.dll": build / "nvCPL.dll",
        "Requiem/Requiem.dll": build / "Requiem.dll",
        "Requiem/mods/ExampleMod.dll": build / "ExampleMod.dll",
        "Requiem/sdk/RequiemMod.h": ROOT / "sdk" / "RequiemMod.h",
        "Requiem/licences/MinHook.txt": deps / "minhook-src" / "LICENSE.txt",
        "Requiem/licences/DearImGui.txt": deps / "imgui-src" / "LICENSE.txt",
        "Requiem/licences/nlohmann-json.txt": deps / "json-src" / "LICENSE.MIT",
        "Requiem/audio/dsound.dll": build / "audio" / "dsound.dll",
        "Requiem/audio/dsoal-aldrv.dll": build / "audio" / "dsoal-aldrv.dll",
        "Requiem/licences/DSOAL.txt": build / "audio" / "DSOAL.txt",
        "Requiem/licences/OpenAL-Soft.txt": build / "audio" / "OpenAL-Soft.txt",
    }
    if nexus:
        del files["Requiem.exe"]
    for src in files.values():
        if not src.exists():
            sys.exit(f"missing {src}: build first (tools\\build.cmd)")
    with zipfile.ZipFile(out, "w", zipfile.ZIP_DEFLATED) as z:
        for name, src in files.items():
            z.write(src, name)
    return out


def main():
    p = argparse.ArgumentParser()
    p.add_argument("--notes-file")
    p.add_argument("--dry-run", action="store_true")
    p.add_argument("--nexus", action="store_true", help="only build the Nexus Mods archive")
    a = p.parse_args()

    version = (ROOT / "VERSION").read_text(encoding="utf-8").strip()
    if a.nexus:
        out = build_archive(version, nexus=True)
        print(f"{out.name} ({out.stat().st_size // 1024} KB), SHA-256 {hashlib.sha256(out.read_bytes()).hexdigest()}")
        return
    if not a.notes_file:
        p.error("--notes-file is required")
    tag = "v" + version
    notes = pathlib.Path(a.notes_file).read_text(encoding="utf-8")
    archive = build_archive(version)
    assets = [(BUILD / "Requiem.dll", "application/octet-stream"),
              (BUILD / "nvCPL.dll", "application/octet-stream"),
              (archive, "application/zip")]
    # The checksums go at the end of the notes: the in-game update checks the DLLs
    # against them, and anyone can check the archive.
    lines = []
    for path, _ in assets:
        sha = hashlib.sha256(path.read_bytes()).hexdigest()
        lines.append(f"`{path.name}` — SHA-256 `{sha}`")
        print(f"{path.name} ({path.stat().st_size // 1024} KB), SHA-256 {sha}")
    notes = notes.rstrip() + "\n\n## Checksums\n\n" + "\n\n".join(lines) + "\n"
    if a.dry_run:
        print(notes)
        return

    code, _ = api("GET", f"/repos/{OWNER}/{REPO}/releases/tags/{tag}")
    if code == 200:
        sys.exit(f"release {tag} already exists: bump VERSION")
    code, rel = api("POST", f"/repos/{OWNER}/{REPO}/releases",
                    {"tag_name": tag, "target_commitish": "main", "name": f"Requiem {tag}", "body": notes,
                     "draft": False, "prerelease": False})
    if code != 201:
        sys.exit(f"release not created ({code}): {rel}")
    for path, content_type in assets:
        upload = rel["upload_url"].split("{")[0] + "?name=" + path.name
        code, asset = api("POST", upload, data=path.read_bytes(), content_type=content_type)
        if code != 201:
            sys.exit(f"{path.name} not uploaded ({code}): {asset}")
    print(f"published {rel['html_url']}")

    # Keep the three most recent releases.
    code, releases = api("GET", f"/repos/{OWNER}/{REPO}/releases?per_page=100")
    releases = sorted((r for r in releases if not r["tag_name"].startswith("textures-")),
                      key=lambda r: r["created_at"], reverse=True)
    for old in releases[KEEP:]:
        api("DELETE", f"/repos/{OWNER}/{REPO}/releases/{old['id']}")
        api("DELETE", f"/repos/{OWNER}/{REPO}/git/refs/tags/{old['tag_name']}")
        print(f"deleted old release {old['tag_name']}")


if __name__ == "__main__":
    main()
