#!/usr/bin/env python3
"""Fetch, verify, trim, and smoke-test a portable Python 3.12 + Tk runtime.

Platform sources:
- win64: Official python.org CPython 3.12.10 MSI components (`core`, `exe`,
  `lib`, `tcltk`, `ucrt`) extracted via `msiexec /a` (no system install).
  Every shipped `.exe`, `.dll`, and `.pyd` carries a valid Authenticode
  signature from the Python Software Foundation / Microsoft, preventing
  Windows Defender false positives caused by unsigned third-party builds.
- macos-arm64: Pinned, SHA-256-verified `astral-sh/python-build-standalone`
  CPython 3.12.16 archive (ad-hoc signed in CI alongside `dosbox-x`).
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

WIN_OFFICIAL_VERSION = "3.12.10"
WIN_OFFICIAL_BASE_URL = f"https://www.python.org/ftp/python/{WIN_OFFICIAL_VERSION}/amd64"
WIN_OFFICIAL_MSIS: tuple[tuple[str, str], ...] = (
    ("core.msi", "0075fe3c252b2af487443a7fbf666c8055e2d111ce7a75de7df0a5d45efb8794"),
    ("exe.msi", "64bef9bfc893cce8c697020fd4564a4e62c7f06e8f4b8ac3c5dfec37bdc56458"),
    ("lib.msi", "699b862a3a0330114f8ddae9b92e394b4ee93341ba90e19710982cae62cd4079"),
    ("tcltk.msi", "55c96ffad69b1c834aa52e11b9ce41637a178ba6ad6607e83956044834276e2a"),
    ("ucrt.msi", "d5e66901416db2a5709bdfb9a7da7c511a68d490c0b6029e06b6b4091ced9616"),
)

PBS_RELEASE = "20261124"
PBS_VERSION = "3.12.16"
PBS_ARCHIVES: dict[str, dict[str, str]] = {
    "macos-arm64": {
        "filename": f"cpython-{PBS_VERSION}+{PBS_RELEASE}-aarch64-apple-darwin-install_only_stripped.tar.gz",
        "url": (
            f"https://github.com/astral-sh/python-build-standalone/releases/download/"
            f"{PBS_RELEASE}/"
            f"cpython-{PBS_VERSION}%2B{PBS_RELEASE}-aarch64-apple-darwin-install_only_stripped.tar.gz"
        ),
        "sha256": "9d6d9d0d85feda3f9cb4eb3e048f0fed21ed280feda087927eaa4fbc7124826f",
    },
    "linux-x64": {
        "filename": f"cpython-{PBS_VERSION}+{PBS_RELEASE}-x86_64-unknown-linux-gnu-install_only_stripped.tar.gz",
        "url": (
            f"https://github.com/astral-sh/python-build-standalone/releases/download/"
            f"{PBS_RELEASE}/"
            f"cpython-{PBS_VERSION}%2B{PBS_RELEASE}-x86_64-unknown-linux-gnu-install_only_stripped.tar.gz"
        ),
        "sha256": "7e1adaea26c959d13aa1120be1ae62a1ea1bb52adcb382679fffe9217e22adff",
    },
}

# Standard-library subpackages and files never needed by wou_launcher.py or play_wou_zhtw.sh.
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


def _license_summary(platform: str) -> str:
    if platform == "win64":
        return f"""Bundled Portable Python Runtime Notices (Windows x64)
=====================================================

This directory contains a trimmed, redistributable CPython {WIN_OFFICIAL_VERSION} runtime
extracted directly from official python.org Windows x64 installer components
(signed by the Python Software Foundation), bundled so the Worlds of Ultima
Traditional Chinese Launcher runs out of the box without requiring a separate
Python installation.

Upstream components & licenses:
- Python {WIN_OFFICIAL_VERSION}: Python Software Foundation License Version 2 (PSF-2.0)
  https://docs.python.org/3/license.html (also see LICENSE.txt in this directory)
- Tcl/Tk: Tcl/Tk License (BSD-style)
  https://www.tcl-lang.org/software/tcltk/license.html
"""
    plat_label = "macOS arm64" if platform == "macos-arm64" else "Linux x86_64"
    return f"""Bundled Portable Python Runtime Notices ({plat_label})
=====================================================

This directory contains a trimmed, redistributable CPython {PBS_VERSION} runtime
sourced from astral-sh/python-build-standalone (release {PBS_RELEASE}), bundled so
the Worlds of Ultima Traditional Chinese Launcher runs out of the box without
requiring a separate Python or Tcl/Tk installation.

Upstream components & licenses:
- Python {PBS_VERSION}: Python Software Foundation License Version 2 (PSF-2.0)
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


def download_verified_file(url: str, filename: str, expected_sha256: str, cache_dir: Path) -> Path:
    cache_dir.mkdir(parents=True, exist_ok=True)
    archive_path = cache_dir / filename
    expected = expected_sha256.lower()

    if archive_path.is_file():
        actual = sha256_file(archive_path)
        if actual == expected:
            print(f"[CACHE] Verified {filename} ({actual[:12]}...)")
            return archive_path
        print(f"[CACHE] SHA-256 mismatch for cached {filename}; re-downloading...")
        archive_path.unlink()

    print(f"[DOWNLOAD] {url}")
    tmp_path = archive_path.with_suffix(archive_path.suffix + ".part")
    if tmp_path.exists():
        tmp_path.unlink()
    req = urllib.request.Request(url, headers={"User-Agent": "Worlds-of-Ultima-for-zh/1.0"})
    with urllib.request.urlopen(req, timeout=120) as resp, tmp_path.open("wb") as out:
        shutil.copyfileobj(resp, out, length=1024 * 1024)
    actual = sha256_file(tmp_path)
    if actual != expected:
        tmp_path.unlink(missing_ok=True)
        raise RuntimeError(f"SHA-256 mismatch for {filename}: expected {expected}, got {actual}")
    tmp_path.replace(archive_path)
    print(f"[OK] Verified SHA-256: {actual}")
    return archive_path


def prepare_win64_official(output_dir: Path, cache_dir: Path) -> None:
    if sys.platform != "win32":
        raise RuntimeError("Preparing official python.org Windows MSI runtime requires Windows (msiexec).")
    if output_dir.exists():
        shutil.rmtree(output_dir)
    output_dir.mkdir(parents=True, exist_ok=True)
    abs_out = output_dir.resolve()
    win_cache = cache_dir / f"python-org-{WIN_OFFICIAL_VERSION}-amd64"

    for msi_name, expected_sha in WIN_OFFICIAL_MSIS:
        msi_path = download_verified_file(
            f"{WIN_OFFICIAL_BASE_URL}/{msi_name}",
            msi_name,
            expected_sha,
            win_cache,
        )
        print(f"[MSI] Extracting {msi_name} ...")
        proc = subprocess.run(
            ["msiexec", "/a", str(msi_path.resolve()), "/qn", f"TARGETDIR={abs_out}"],
            capture_output=True,
            text=True,
            timeout=120,
        )
        if proc.returncode != 0:
            raise RuntimeError(
                f"msiexec /a failed for {msi_name} (rc={proc.returncode}): {proc.stderr or proc.stdout}"
            )
    # Remove administrative-install MSI copies written into TARGETDIR root
    for leftover_msi in output_dir.glob("*.msi"):
        leftover_msi.unlink(missing_ok=True)


def prepare_unix_pbs(platform: str, output_dir: Path, cache_dir: Path) -> None:
    spec = PBS_ARCHIVES[platform]
    archive_path = download_verified_file(
        spec["url"],
        spec["filename"],
        spec["sha256"],
        cache_dir,
    )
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
    if platform == "linux-x64":
        return sys.platform.startswith("linux")
    return False


def install_pillow(output_dir: Path, platform: str) -> None:
    if platform == "win64":
        # Install wheel directly into site-packages without needing pip inside the MSI extract
        target = output_dir / "Lib" / "site-packages"
        target.mkdir(parents=True, exist_ok=True)
        cmd = [
            sys.executable,
            "-m",
            "pip",
            "install",
            "--no-cache-dir",
            "--only-binary=:all:",
            "--disable-pip-version-check",
            "--python-version",
            "3.12",
            "--platform",
            "win_amd64",
            "--implementation",
            "cp",
            "--target",
            str(target),
            "pillow",
        ]
    else:
        py_exe = python_executable(output_dir, platform)
        if not py_exe.is_file():
            raise FileNotFoundError(f"Bundled python executable not found: {py_exe}")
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
    env = os.environ.copy()
    env.pop("PYTHONPATH", None)
    env.pop("PYTHONHOME", None)
    print(f"[PIP] Installing Pillow into {output_dir} ...")
    subprocess.run(cmd, env=env, check=True)


def _rm_path(p: Path) -> None:
    if p.is_symlink() or p.is_file():
        p.unlink(missing_ok=True)
    elif p.is_dir():
        shutil.rmtree(p, ignore_errors=True)


def trim_runtime(output_dir: Path, platform: str) -> None:
    for rel in ("include", "libs", "share/man", "share/doc", "lib/pkgconfig", "Doc", "Tools"):
        _rm_path(output_dir / rel)

    if platform == "win64":
        stdlib = output_dir / "Lib"
        site_packages = stdlib / "site-packages"
        tcl_root = output_dir / "tcl"
        # Remove unused, unsigned legacy Tcl/Tix build helpers so 100% of shipped
        # Windows binaries carry valid PSF/Microsoft Authenticode signatures.
        for p in list(output_dir.glob("*.msi")):
            _rm_path(p)
        for pat in ("**/tix*", "**/*nmakehlp.exe"):
            for p in list(output_dir.glob(pat)):
                _rm_path(p)
        _rm_path(output_dir / "Scripts")
    else:
        stdlib = output_dir / "lib" / "python3.12"
        site_packages = stdlib / "site-packages"
        tcl_root = output_dir / "lib"
        for p in (output_dir / "lib").glob("*.a"):
            _rm_path(p)
        for p in stdlib.glob("config-3.12-*"):
            _rm_path(p)
        bin_dir = output_dir / "bin"
        if bin_dir.is_dir():
            for item in list(bin_dir.iterdir()):
                if item.name not in {"python", "python3", "python3.12"}:
                    _rm_path(item)

    if stdlib.is_dir():
        for name in TRIM_STDLIB_NAMES:
            _rm_path(stdlib / name)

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

    if tcl_root.is_dir():
        for demo in list(tcl_root.glob("**/demos")):
            _rm_path(demo)

    for p in list(output_dir.rglob("__pycache__")):
        _rm_path(p)
    for ext in ("*.pyc", "*.pyo", "*.pdb", "*.lib"):
        for p in list(output_dir.rglob(ext)):
            _rm_path(p)

    (output_dir / "THIRD_PARTY_LICENSES.txt").write_text(_license_summary(platform), encoding="utf-8")


def verify_win64_signatures(output_dir: Path) -> int:
    """Verify every .exe/.dll/.pyd in win64 portable Python has a Valid Authenticode signature."""
    ps_script = (
        "$root = $env:WOU_SIGN_ROOT; "
        "if (-not $root -or -not (Test-Path $root)) { Write-Error 'Invalid WOU_SIGN_ROOT'; exit 2 }; "
        "$bins = Get-ChildItem -Path $root -Recurse -Include *.exe,*.dll,*.pyd; "
        "$bad = @(); "
        "foreach ($b in $bins) { "
        "  $sig = Get-AuthenticodeSignature $b.FullName; "
        "  if ($sig.Status -ne 'Valid') { $bad += \"$($b.FullName): $($sig.Status)\" } "
        "}; "
        "Write-Output \"CHECKED=$($bins.Count)\"; "
        "if ($bad.Count -gt 0) { $bad | ForEach-Object { Write-Error $_ }; exit 1 }"
    )
    env = os.environ.copy()
    env["WOU_SIGN_ROOT"] = str(output_dir.resolve())
    proc = subprocess.run(
        ["powershell", "-NoProfile", "-Command", ps_script],
        env=env,
        capture_output=True,
        text=True,
        timeout=120,
    )
    if proc.returncode != 0:
        raise RuntimeError(
            f"Windows Authenticode signature check FAILED:\n{proc.stdout}\n{proc.stderr}"
        )
    checked = 0
    for line in proc.stdout.splitlines():
        if line.startswith("CHECKED="):
            checked = int(line.split("=", 1)[1].strip())
    print(f"[SIGN] Verified Valid Authenticode signatures on all {checked} Windows binaries.")
    return checked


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
    ap.add_argument("--platform", required=True, choices=("win64", "macos-arm64", "linux-x64"))
    ap.add_argument("--output", default="", help="Output directory (default: build/portable-python-<platform>)")
    ap.add_argument("--cache-dir", default="", help="Cache directory for downloaded archives")
    ap.add_argument("--with-pillow", action="store_true", help="Install Pillow (default on macos-arm64/linux-x64; off on win64 to keep 100% signed binaries)")
    ap.add_argument("--no-pillow", action="store_true", help="Skip installing Pillow")
    ap.add_argument("--no-trim", action="store_true", help="Skip trimming unused stdlib modules")
    ap.add_argument("--skip-smoke", action="store_true", help="Skip native runtime smoke test")
    args = ap.parse_args()

    out_dir = Path(args.output) if args.output else (ROOT / "build" / f"portable-python-{args.platform}")
    cache_dir = Path(args.cache_dir) if args.cache_dir else (ROOT / "build" / ".cache" / "portable-python")

    if args.platform == "win64":
        prepare_win64_official(out_dir, cache_dir)
        py_ver = WIN_OFFICIAL_VERSION
        source = f"python.org official signed MSI ({WIN_OFFICIAL_VERSION})"
    else:
        prepare_unix_pbs(args.platform, out_dir, cache_dir)
        py_ver = PBS_VERSION
        source = f"python-build-standalone ({PBS_RELEASE})"

    # Default: macos-arm64 & linux-x64 install Pillow; win64 stays 100% PSF/Microsoft-signed unless --with-pillow is requested
    want_pillow = (not args.no_pillow) if args.platform in ("macos-arm64", "linux-x64") else (args.with_pillow and not args.no_pillow)
    native = is_native_platform(args.platform)
    if want_pillow:
        if native:
            install_pillow(out_dir, args.platform)
        else:
            print(f"[WARN] Skipping Pillow install (host platform != {args.platform})")
            want_pillow = False

    if not args.no_trim:
        trim_runtime(out_dir, args.platform)

    signed_count = 0
    if args.platform == "win64" and native and not want_pillow:
        signed_count = verify_win64_signatures(out_dir)

    if not args.skip_smoke and native:
        smoke_test(out_dir, args.platform, expect_pillow=want_pillow)

    files, total_bytes = dir_stats(out_dir)
    print(
        json.dumps(
            {
                "status": "PASS",
                "platform": args.platform,
                "source": source,
                "python_version": py_ver,
                "output": out_dir.as_posix(),
                "pillow": want_pillow,
                "signed_binaries_verified": signed_count,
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
