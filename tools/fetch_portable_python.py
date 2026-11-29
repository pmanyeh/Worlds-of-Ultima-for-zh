#!/usr/bin/env python3
"""Fetch, verify, trim, and smoke-test a portable Python 3.12 + Tk runtime.

Uses pinned, SHA-256-verified `astral-sh/python-build-standalone` archives so
end-user release packages (Windows x64 and macOS arm64) can launch
`tools/wou_launcher.py` out of the box without requiring system Python or
Homebrew python-tk.
"""

from __future__ import annotations

import argparse
import hashlib
import json
import os
import shutil
import subprocess
import sys
import tarfile
import urllib.request
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent

PORTABLE_PYTHON_RELEASE = "20261124"
PORTABLE_PYTHON_VERSION = "3.12.16"

ARCHIVES: dict[str, dict[str, str]] = {
    "win64": {
        "filename": f"cpython-{PORTABLE_PYTHON_VERSION}+{PORTABLE_PYTHON_RELEASE}-x86_64-pc-windows-msvc-install_only_stripped.tar.gz",
        "url": (
            f"https://github.com/astral-sh/python-build-standalone/releases/download/"
            f"{PORTABLE_PYTHON_RELEASE}/"
            f"cpython-{PORTABLE_PYTHON_VERSION}%2B{PORTABLE_PYTHON_RELEASE}-x86_64-pc-windows-msvc-install_only_stripped.tar.gz"
        ),
        "sha256": "96694b50dcfde13d56e40346ddaa552a9cd650290e9b933cecf83c1d82226960",
    },
    "macos-arm64": {
        "filename": f"cpython-{PORTABLE_PYTHON_VERSION}+{PORTABLE_PYTHON_RELEASE}-aarch64-apple-darwin-install_only_stripped.tar.gz",
        "url": (
            f"https://github.com/astral-sh/python-build-standalone/releases/download/"
            f"{PORTABLE_PYTHON_RELEASE}/"
            f"cpython-{PORTABLE_PYTHON_VERSION}%2B{PORTABLE_PYTHON_RELEASE}-aarch64-apple-darwin-install_only_stripped.tar.gz"
        ),
        "sha256": "9d6d9d0d85feda3f9cb4eb3e048f0fed21ed280feda087927eaa4fbc7124826f",
    },
}

# Standard-library subpackages and files that are never needed by wou_launcher.py
# or play_wou_zhtw.sh (kept conservative so tkinter, json, hashlib, pathlib,
# subprocess, threading, webbrowser, urllib, ssl, and Pillow remain intact).
TRIM_STDLIB_NAMES = (
    "test",
    "tests",
    "idlelib",
    "turtledemo",
    "lib2to3",
    "ensurepip",
    "venv",
    "pydoc_data",
    "unittest",
    "sqlite3",
    "xmlrpc",
    "pydoc.py",
    "turtle.py",
    "doctest.py",
    "pdb.py",
    "profile.py",
    "cProfile.py",
    "pstats.py",
    "trace.py",
    "timeit.py",
)

LICENSE_SUMMARY = f"""Bundled Portable Python Runtime Notices
=======================================

This directory contains a trimmed, redistributable CPython {PORTABLE_PYTHON_VERSION} runtime
sourced from astral-sh/python-build-standalone (release {PORTABLE_PYTHON_RELEASE}), bundled so
the Worlds of Ultima Traditional Chinese Launcher runs out of the box without
requiring a separate Python or Tcl/Tk installation.

Upstream components & licenses:
- Python {PORTABLE_PYTHON_VERSION}: Python Software Foundation License Version 2 (PSF-2.0)
  https://docs.python.org/3/license.html
- python-build-standalone: MPL-2.0 / upstream component licenses
  https://github.com/astral-sh/python-build-standalone
- Tcl/Tk: Tcl/Tk License (BSD-style)
  https://www.tcl-lang.org/software/tcltk/license.html
- Pillow (if installed in site-packages): MIT-CMU License
  https://github.com/python-pillow/Pillow/blob/main/LICENSE
"""


def sha256_file(path: Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as f:
        for chunk in iter(lambda: f.read(1024 * 1024), b""):
            h.update(chunk)
    return h.hexdigest().lower()


def download_verified(platform: str, cache_dir: Path) -> Path:
    spec = ARCHIVES[platform]
    cache_dir.mkdir(parents=True, exist_ok=True)
    archive_path = cache_dir / spec["filename"]
    expected = spec["sha256"].lower()

    if archive_path.is_file():
        actual = sha256_file(archive_path)
        if actual == expected:
            print(f"[CACHE] Verified {archive_path.name} ({actual[:12]}...)")
            return archive_path
        print(f"[CACHE] SHA-256 mismatch for cached {archive_path.name}; re-downloading...")
        archive_path.unlink()

    print(f"[DOWNLOAD] {spec['url']}")
    tmp_path = archive_path.with_suffix(".part")
    if tmp_path.exists():
        tmp_path.unlink()
    req = urllib.request.Request(spec["url"], headers={"User-Agent": "Worlds-of-Ultima-for-zh/1.0"})
    with urllib.request.urlopen(req, timeout=120) as resp, tmp_path.open("wb") as out:
        shutil.copyfileobj(resp, out, length=1024 * 1024)
    actual = sha256_file(tmp_path)
    if actual != expected:
        tmp_path.unlink(missing_ok=True)
        raise RuntimeError(
            f"SHA-256 mismatch for {spec['filename']}: expected {expected}, got {actual}"
        )
    tmp_path.replace(archive_path)
    print(f"[OK] Verified SHA-256: {actual}")
    return archive_path


def extract_archive(archive_path: Path, output_dir: Path) -> None:
    if output_dir.exists():
        shutil.rmtree(output_dir)
    stage_parent = output_dir.parent / f".{output_dir.name}.extract_tmp"
    if stage_parent.exists():
        shutil.rmtree(stage_parent)
    stage_parent.mkdir(parents=True, exist_ok=True)

    try:
        with tarfile.open(archive_path, "r:gz") as tf:
            try:
                tf.extractall(stage_parent, filter="tar")
            except TypeError:
                tf.extractall(stage_parent)

        extracted_py = stage_parent / "python"
        if not extracted_py.is_dir():
            raise RuntimeError(f"Expected top-level 'python/' directory inside {archive_path.name}")
        output_dir.parent.mkdir(parents=True, exist_ok=True)
        shutil.move(str(extracted_py), str(output_dir))
    finally:
        if stage_parent.exists():
            shutil.rmtree(stage_parent, ignore_errors=True)


def python_executable(output_dir: Path, platform: str) -> Path:
    if platform == "win64":
        return output_dir / "python.exe"
    return output_dir / "bin" / "python3"


def is_native_platform(platform: str) -> bool:
    if platform == "win64":
        return sys.platform == "win32"
    if platform == "macos-arm64":
        return sys.platform == "darwin"
    return False


def install_pillow(output_dir: Path, platform: str) -> None:
    py_exe = python_executable(output_dir, platform)
    if not py_exe.is_file():
        raise FileNotFoundError(f"Bundled python executable not found: {py_exe}")
    env = os.environ.copy()
    env.pop("PYTHONPATH", None)
    env.pop("PYTHONHOME", None)
    cmd = [
        str(py_exe),
        "-m",
        "pip",
        "install",
        "--no-cache-dir",
        "--only-binary=:all:",
        "--disable-pip-version-check",
        "pillow",
    ]
    print(f"[PIP] Installing Pillow into {output_dir} ...")
    subprocess.run(cmd, env=env, check=True)


def _rm_path(p: Path) -> None:
    if p.is_symlink() or p.is_file():
        p.unlink(missing_ok=True)
    elif p.is_dir():
        shutil.rmtree(p, ignore_errors=True)


def trim_runtime(output_dir: Path, platform: str) -> None:
    # Remove C headers, static libs, manpages, and docs not required at runtime
    for rel in ("include", "libs", "share/man", "share/doc", "lib/pkgconfig"):
        _rm_path(output_dir / rel)

    if platform == "win64":
        stdlib = output_dir / "Lib"
        site_packages = stdlib / "site-packages"
        tcl_root = output_dir / "tcl"
    else:
        stdlib = output_dir / "lib" / "python3.12"
        site_packages = stdlib / "site-packages"
        tcl_root = output_dir / "lib"
        for p in (output_dir / "lib").glob("*.a"):
            _rm_path(p)
        for p in stdlib.glob("config-3.12-*"):
            _rm_path(p)
        # Remove unused CLI helpers under bin/ (keep python3 / python3.12)
        bin_dir = output_dir / "bin"
        if bin_dir.is_dir():
            for item in list(bin_dir.iterdir()):
                if item.name not in {"python", "python3", "python3.12"}:
                    _rm_path(item)

    if stdlib.is_dir():
        for name in TRIM_STDLIB_NAMES:
            _rm_path(stdlib / name)

    # Remove pip/wheel/setuptools/packaging leftovers after optional Pillow install
    if site_packages.is_dir():
        for pat in (
            "pip",
            "pip-*",
            "wheel",
            "wheel-*",
            "setuptools",
            "setuptools-*",
            "pkg_resources",
            "_distutils_hack",
            "distutils-precedence.pth",
        ):
            for match in list(site_packages.glob(pat)):
                _rm_path(match)

    # Remove Tk/Tcl demo folders (keep msgs/ and core scripts intact)
    if tcl_root.is_dir():
        for demo in list(tcl_root.glob("**/demos")):
            _rm_path(demo)

    # Remove Windows Scripts/ (pip.exe etc.)
    if platform == "win64":
        _rm_path(output_dir / "Scripts")

    # Strip caches, debug symbols, and static libraries
    for p in list(output_dir.rglob("__pycache__")):
        _rm_path(p)
    for ext in ("*.pyc", "*.pyo", "*.pdb", "*.lib"):
        for p in list(output_dir.rglob(ext)):
            _rm_path(p)

    # Write bundled license notice
    (output_dir / "THIRD_PARTY_LICENSES.txt").write_text(LICENSE_SUMMARY, encoding="utf-8")


def dir_stats(root: Path) -> tuple[int, int]:
    count = 0
    total = 0
    for p in root.rglob("*"):
        if p.is_symlink():
            count += 1
        elif p.is_file():
            count += 1
            total += p.stat().st_size
    return count, total


def smoke_test(output_dir: Path, platform: str, expect_pillow: bool) -> None:
    py_exe = python_executable(output_dir, platform)
    if platform == "win64":
        pyw_exe = output_dir / "pythonw.exe"
        if not pyw_exe.is_file():
            raise RuntimeError(f"Expected pythonw.exe missing in {output_dir}")

    # Run with clean isolated environment (no host Python on PATH)
    env: dict[str, str] = {}
    if platform == "win64":
        for k in ("SYSTEMROOT", "WINDIR", "TEMP", "TMP", "USERPROFILE", "HOMEDRIVE", "HOMEPATH"):
            if k in os.environ:
                env[k] = os.environ[k]
        env["PATH"] = os.environ.get("SYSTEMROOT", r"C:\Windows") + r"\System32"
    else:
        env["HOME"] = os.environ.get("HOME", "/tmp")
        env["PATH"] = "/usr/bin:/bin"

    check_code = (
        "import json, hashlib, pathlib, subprocess, threading, webbrowser, tkinter, tkinter.ttk; "
        "print('PY', __import__('sys').version.split()[0], 'TK', tkinter.TkVersion); "
    )
    if expect_pillow:
        check_code += "from PIL import Image, ImageDraw, ImageFont, ImageTk; print('PIL', __import__('PIL').__version__)"

    proc = subprocess.run(
        [str(py_exe), "-c", check_code],
        env=env,
        capture_output=True,
        text=True,
        timeout=30,
    )
    if proc.returncode != 0:
        raise RuntimeError(
            f"Portable Python smoke test failed (rc={proc.returncode}):\n"
            f"STDOUT:\n{proc.stdout}\nSTDERR:\n{proc.stderr}"
        )
    print(f"[SMOKE] {proc.stdout.strip()}")


def main() -> int:
    ap = argparse.ArgumentParser(description="Fetch and trim portable Python 3.12 + Tk runtime")
    ap.add_argument("--platform", required=True, choices=sorted(ARCHIVES.keys()))
    ap.add_argument("--output", default="", help="Output directory (default: build/portable-python-<platform>)")
    ap.add_argument("--cache-dir", default="", help="Cache directory for downloaded archives")
    ap.add_argument("--no-pillow", action="store_true", help="Skip installing Pillow for live TTF preview")
    ap.add_argument("--no-trim", action="store_true", help="Skip trimming unused stdlib modules")
    ap.add_argument("--skip-smoke", action="store_true", help="Skip native runtime smoke test")
    args = ap.parse_args()

    out_dir = Path(args.output) if args.output else (ROOT / "build" / f"portable-python-{args.platform}")
    cache_dir = Path(args.cache_dir) if args.cache_dir else (ROOT / "build" / ".cache" / "portable-python")

    archive_path = download_verified(args.platform, cache_dir)
    extract_archive(archive_path, out_dir)

    want_pillow = not args.no_pillow
    native = is_native_platform(args.platform)
    if want_pillow:
        if native:
            install_pillow(out_dir, args.platform)
        else:
            print(f"[WARN] Skipping Pillow install (host platform != {args.platform})")
            want_pillow = False

    if not args.no_trim:
        trim_runtime(out_dir, args.platform)

    if not args.skip_smoke and native:
        smoke_test(out_dir, args.platform, expect_pillow=want_pillow)

    files, total_bytes = dir_stats(out_dir)
    print(
        json.dumps(
            {
                "status": "PASS",
                "platform": args.platform,
                "python_version": PORTABLE_PYTHON_VERSION,
                "release": PORTABLE_PYTHON_RELEASE,
                "output": out_dir.as_posix(),
                "pillow": want_pillow,
                "file_count": files,
                "uncompressed_mb": round(total_bytes / (1024 * 1024), 2),
            },
            indent=2,
            ensure_ascii=False,
        )
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
