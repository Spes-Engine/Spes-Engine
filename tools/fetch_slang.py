#!/usr/bin/env python3
"""Download and extract a pinned Slang release (for shader compilation/tests).

Prints the absolute path to the slangc executable on stdout.
"""
from __future__ import annotations

import argparse
import hashlib
import os
import pathlib
import platform
import shutil
import stat
import sys
import tarfile
import urllib.request
import zipfile

# Pinned Slang release (update version + hashes together).
SLANG_VERSION = "2026.24.2"
SLANG_TAG = f"v{SLANG_VERSION}"
_RELEASE = f"https://github.com/shader-slang/slang/releases/download/{SLANG_TAG}"

PACKAGES = {
    ("Windows", "AMD64"): {
        "name": f"slang-{SLANG_VERSION}-windows-x86_64.zip",
        "url": f"{_RELEASE}/slang-{SLANG_VERSION}-windows-x86_64.zip",
        "sha256": "fb138ece3d9d67ecd34006a19cd08e60e089e3bbe2fab6949f6ae7f09bada757",
        "slangc": "bin/slangc.exe",
    },
    ("Linux", "x86_64"): {
        "name": f"slang-{SLANG_VERSION}-linux-x86_64.tar.gz",
        "url": f"{_RELEASE}/slang-{SLANG_VERSION}-linux-x86_64.tar.gz",
        "sha256": "3f44ec49175057f46ec4391d632c0ee32088e44c84b621694f744684cf39bafc",
        "slangc": "bin/slangc",
    },
}


def sha256_file(path: pathlib.Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as f:
        for chunk in iter(lambda: f.read(1024 * 1024), b""):
            h.update(chunk)
    return h.hexdigest()


def download(url: str, dest: pathlib.Path) -> None:
    dest.parent.mkdir(parents=True, exist_ok=True)
    tmp = dest.with_suffix(dest.suffix + ".tmp")
    req = urllib.request.Request(url, headers={"User-Agent": "spes-engine-fetch-slang"})
    with urllib.request.urlopen(req) as resp, tmp.open("wb") as out:
        shutil.copyfileobj(resp, out)
    tmp.replace(dest)


def extract(archive: pathlib.Path, out_dir: pathlib.Path) -> None:
    if out_dir.exists():
        shutil.rmtree(out_dir)
    out_dir.mkdir(parents=True, exist_ok=True)
    if archive.name.endswith(".zip"):
        with zipfile.ZipFile(archive) as z:
            z.extractall(out_dir)
    else:
        with tarfile.open(archive, "r:*") as t:
            t.extractall(out_dir, filter="data")


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--dir", default=os.environ.get("SPES_SLANG_DIR", ""), help="Install/cache directory")
    args = parser.parse_args()

    system = platform.system()
    machine = platform.machine()
    key = (system, machine)
    pkg = PACKAGES.get(key)
    if pkg is None:
        print(f"unsupported platform: {system} {machine}", file=sys.stderr)
        return 2

    base = pathlib.Path(args.dir) if args.dir else pathlib.Path.home() / ".cache" / "spes-slang"
    install_dir = base / SLANG_VERSION / pkg["name"].replace(".zip", "").replace(".tar.gz", "")
    slangc = install_dir / pkg["slangc"]
    if slangc.exists():
        print(slangc)
        return 0

    archive = base / "downloads" / pkg["name"]
    if not archive.exists() or sha256_file(archive) != pkg["sha256"]:
        print(f"Downloading Slang {SLANG_VERSION} ({pkg['name']})...", file=sys.stderr)
        download(pkg["url"], archive)
    actual = sha256_file(archive)
    if actual != pkg["sha256"]:
        print(f"SHA-256 mismatch for {archive}: {actual} != {pkg['sha256']}", file=sys.stderr)
        return 1

    print(f"Extracting {archive.name}...", file=sys.stderr)
    extract(archive, install_dir)
    if not slangc.exists():
        # Some archives may nest; search.
        found = list(install_dir.rglob(pathlib.Path(pkg["slangc"]).name))
        if not found:
            print(f"slangc not found after extract: {slangc}", file=sys.stderr)
            return 1
        slangc = found[0]
    if system != "Windows":
        mode = slangc.stat().st_mode
        slangc.chmod(mode | stat.S_IXUSR | stat.S_IXGRP | stat.S_IXOTH)
    print(slangc)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
