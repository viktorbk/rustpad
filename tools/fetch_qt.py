"""Download selected Qt packages straight from Qt's public online repository.

aqtinstall 3.3.0 does not understand the per-architecture repository layout Qt
uses for Windows desktop packages from 6.11 on, so this script reads the
repository index (Updates.xml) itself, downloads the requested archives,
checks each one against the SHA-256 published on download.qt.io and extracts it.

Requires py7zr (pip install py7zr).

The archives hold the bare Qt prefix (bin/, lib/, include/ ...), so --out must be
the final per-architecture directory, for example <root>/6.12.1/wasm_singlethread.

Examples:
  python fetch_qt.py --repo all_os/wasm/qt6_6121/qt6_6121_wasm_singlethread --list
  python fetch_qt.py --repo all_os/wasm/qt6_6121/qt6_6121_wasm_singlethread \
      --package "^qt\\.qt6\\.6121\\.wasm_singlethread$" --archive "^qtbase-" \
      --out D:/toolchain/qt/6.12.1/wasm_singlethread --cache D:/toolchain/qt/_downloads
"""

from __future__ import annotations

import argparse
import hashlib
import re
import sys
import urllib.request
import xml.etree.ElementTree as ET
from pathlib import Path

BASE = "https://download.qt.io/online/qtsdkrepository"
USER_AGENT = "fetch_qt/1.0"


def fetch(url: str) -> bytes:
    request = urllib.request.Request(url, headers={"User-Agent": USER_AGENT})
    with urllib.request.urlopen(request, timeout=120) as response:
        return response.read()


def published_sha256(url: str) -> str:
    return fetch(url + ".sha256").decode("ascii").split()[0].lower()


def download_verified(url: str, target: Path) -> None:
    """Download url to target and fail unless it matches the published SHA-256."""
    expected = published_sha256(url)
    if target.exists() and hashlib.sha256(target.read_bytes()).hexdigest() == expected:
        print(f"  cached   {target.name}")
        return
    digest = hashlib.sha256()
    request = urllib.request.Request(url, headers={"User-Agent": USER_AGENT})
    with urllib.request.urlopen(request, timeout=600) as response, open(target, "wb") as out:
        while chunk := response.read(1 << 20):
            digest.update(chunk)
            out.write(chunk)
    if digest.hexdigest() != expected:
        target.unlink(missing_ok=True)
        raise SystemExit(f"SHA-256 mismatch for {url}")
    print(f"  verified {target.name} ({target.stat().st_size / 1e6:.1f} MB)")


def load_packages(repo: str) -> list[dict[str, object]]:
    index_url = f"{BASE}/{repo}/Updates.xml"
    data = fetch(index_url)
    if hashlib.sha256(data).hexdigest() != published_sha256(index_url):
        raise SystemExit(f"SHA-256 mismatch for {index_url}")
    packages = []
    for node in ET.fromstring(data).iter("PackageUpdate"):
        archives = [a.strip() for a in (node.findtext("DownloadableArchives") or "").split(",") if a.strip()]
        packages.append({"name": node.findtext("Name"), "version": node.findtext("Version"), "archives": archives})
    return packages


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--repo", required=True, help="repository folder below online/qtsdkrepository")
    parser.add_argument("--package", default=".*", help="regex matched against package names")
    parser.add_argument("--archive", default=".*", help="regex matched against archive file names")
    parser.add_argument("--out", help="directory to extract into (the per-architecture Qt prefix)")
    parser.add_argument("--cache", help="directory for downloaded archives (default: <out>/_downloads)")
    parser.add_argument("--list", action="store_true", help="only print matching packages and archives")
    args = parser.parse_args()

    package_re, archive_re = re.compile(args.package), re.compile(args.archive)
    selected = [p for p in load_packages(args.repo) if p["archives"] and package_re.search(str(p["name"]))]
    if not selected:
        raise SystemExit("no package matches")

    if args.list:
        for package in selected:
            print(f"{package['name']}  {package['version']}")
            for archive in package["archives"]:
                if archive_re.search(archive):
                    print(f"    {archive}")
        return 0

    if not args.out:
        raise SystemExit("--out is required unless --list is given")
    import py7zr  # imported late so --list works without it

    out_dir = Path(args.out)
    cache_dir = Path(args.cache) if args.cache else out_dir / "_downloads"
    out_dir.mkdir(parents=True, exist_ok=True)
    cache_dir.mkdir(parents=True, exist_ok=True)
    for package in selected:
        for archive in package["archives"]:
            if not archive_re.search(archive):
                continue
            url = f"{BASE}/{args.repo}/{package['name']}/{package['version']}{archive}"
            target = cache_dir / archive
            print(f"{package['name']}: {archive}")
            download_verified(url, target)
            with py7zr.SevenZipFile(target) as seven_zip:
                seven_zip.extractall(out_dir)
    return 0


if __name__ == "__main__":
    sys.exit(main())
