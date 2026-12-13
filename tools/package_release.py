#!/usr/bin/env python3
"""Clean-room release packager for Worlds of Ultima Traditional Chinese (zh-TW).

Assembles a redistributable folder + ZIP archive under `dist/` (gitignored)
containing ONLY compliant first-party translation packs, scripts, GPLv2 runtime
source patch, and documentation — strictly excluding original GOG game assets,
private/ corpus files, screenshots, and unverified third-party binaries.
"""

from __future__ import annotations

import argparse
import hashlib
import json
import os
import shutil
import sys
import tarfile
import time
import zipfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent

FORBIDDEN_NAMES = {
    "GAME.EXE",
    "SAVAGE.EXE",
    "MARTIAN.EXE",
    "TALK.LZC",
    "LOOK.LZC",
    "MDTEXT.LZC",
    "SCENETXT.LZC",
    "OBJLIST",
    "OBJBLK",
    "local.json",
}

FORBIDDEN_EXTS = {".lzc", ".ovl", ".u6", ".sav"}

COMMON_REQUIRED_FILES = [
    "README.md",
    "NOTICE.md",
    "config/local.example.json",
    "config/user_settings.example.json",
    "docs/RELEASE_CHECKLIST.md",
    "docs/authority/AUTHORITY_STYLE_GUIDE.md",
    "docs/licenses/OFL-1.1-jf-openhuninn.txt",
    "translations/manifest.json",
    "translations/glossary/authority_glossary.json",
    "translations/se/wou_zhtw.woupack",
    "translations/se/input_aliases.json",
    "translations/md/wou_zhtw.woupack",
    "translations/md/input_aliases.json",
    "tools/wou_launcher.py",
    "tools/wou_updater.py",
    "runtime/dosboxx/wou_zh.h",
    "runtime/dosboxx/wou_zh_core.h",
    "runtime/dosboxx/wou_zh_core.cpp",
    "runtime/dosboxx/wou_zh_dosbox.cpp",
    "runtime/dosboxx/apply_patch.py",
]

WINDOWS_LAUNCHER_FILES = [
    "開始遊玩_創世紀外傳繁中版.bat",
    "scripts/launch_wou_zhtw.bat",
    "scripts/play_wou_zhtw.ps1",
    "scripts/play_se_zhtw.bat",
    "scripts/play_md_zhtw.bat",
]

MACOS_LAUNCHER_FILES = [
    "開始遊玩_創世紀外傳繁中版.command",
    "scripts/play_wou_zhtw.sh",
    "scripts/play_se_zhtw.command",
    "scripts/play_md_zhtw.command",
]

LINUX_LAUNCHER_FILES = [
    "開始遊玩_創世紀外傳繁中版.sh",
    "scripts/play_wou_zhtw.sh",
    "scripts/play_se_zhtw.sh",
    "scripts/play_md_zhtw.sh",
]

UNIX_EXEC_SUFFIXES = {".sh", ".command", ".dylib", ".so"}


def sha256_file(path: Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as f:
        for chunk in iter(lambda: f.read(65536), b""):
            h.update(chunk)
    return h.hexdigest()


def audit_staging(stage_dir: Path) -> list[str]:
    violations: list[str] = []
    for p in stage_dir.rglob("*"):
        if not (p.is_symlink() or p.is_file()):
            continue
        rel = p.relative_to(stage_dir).as_posix()
        if p.name.upper() in FORBIDDEN_NAMES or p.name in FORBIDDEN_NAMES:
            violations.append(f"Forbidden file name: {rel}")
        if p.suffix.lower() in FORBIDDEN_EXTS:
            violations.append(f"Forbidden extension: {rel}")
        if rel.startswith(("private/", "local/", "evidence/", "upstream/")):
            violations.append(f"Forbidden private/local prefix: {rel}")
    return violations


def resolve_font_path(explicit_font: str) -> Path:
    candidates: list[Path] = []
    if explicit_font:
        candidates.append(Path(explicit_font))
    candidates.append(ROOT / "fonts" / "jf-openhuninn-2.1.ttf")
    local_cfg = ROOT / "config" / "local.json"
    if local_cfg.is_file():
        try:
            data = json.loads(local_cfg.read_text(encoding="utf-8"))
            fp = data.get("font_path")
            if fp:
                candidates.append(Path(fp))
        except Exception:
            pass
    for c in candidates:
        if c.is_file():
            return c
    raise FileNotFoundError(
        "Could not locate jf-openhuninn-2.1.ttf (checked --font, fonts/, and config/local.json)"
    )


def _is_macos_platform(platform: str) -> bool:
    return platform.lower().startswith("macos")


def _is_linux_platform(platform: str) -> bool:
    return platform.lower().startswith("linux")


def _is_unix_exec(src: Path, arcname: str) -> bool:
    name_low = src.name.lower()
    return (
        src.suffix.lower() in UNIX_EXEC_SUFFIXES
        or ".so." in name_low
        or arcname.endswith("/dosbox-x/dosbox-x")
        or "/python/bin/" in arcname
        or bool(src.stat().st_mode & 0o111)
    )


def _normalize_lf(path: Path) -> None:
    data = path.read_bytes()
    if b"\r\n" in data:
        path.write_bytes(data.replace(b"\r\n", b"\n"))


def _write_zip_entry(zf: zipfile.ZipFile, src: Path, arcname: str, is_unix: bool) -> None:
    if src.is_symlink():
        zi = zipfile.ZipInfo(arcname)
        zi.create_system = 3  # Unix
        zi.compress_type = zipfile.ZIP_DEFLATED
        zi.external_attr = 0o120777 << 16  # symlink
        zf.writestr(zi, os.readlink(src))
        return
    if not is_unix:
        zf.write(src, arcname=arcname)
        return
    zi = zipfile.ZipInfo(arcname)
    st = src.stat()
    zi.date_time = time.localtime(st.st_mtime)[:6]
    zi.compress_type = zipfile.ZIP_DEFLATED
    zi.create_system = 3  # Unix
    mode = 0o100755 if _is_unix_exec(src, arcname) else 0o100644
    zi.external_attr = mode << 16
    zf.writestr(zi, src.read_bytes())


def _write_tar_gz(stage_dir: Path, pkg_name: str, out_path: Path) -> None:
    if out_path.exists():
        out_path.unlink()
    with tarfile.open(out_path, "w:gz") as tf:
        for p in sorted(stage_dir.rglob("*")):
            if not (p.is_symlink() or p.is_file()):
                continue
            arc = f"{pkg_name}/{p.relative_to(stage_dir).as_posix()}"
            if p.is_symlink():
                ti = tarfile.TarInfo(name=arc)
                ti.type = tarfile.SYMTYPE
                ti.linkname = os.readlink(p)
                ti.mode = 0o777
                tf.addfile(ti)
            else:
                ti = tf.gettarinfo(str(p), arcname=arc)
                ti.uid = 0
                ti.gid = 0
                ti.uname = ""
                ti.gname = ""
                ti.mode = 0o755 if _is_unix_exec(p, arc) else 0o644
                with p.open("rb") as f:
                    tf.addfile(ti, fileobj=f)


def verify_dosbox_binary(bin_path: Path, *, allow_stale: bool = False) -> None:
    """Guard against accidentally shipping an unpatched or stale dosbox-x binary."""
    raw = bin_path.read_bytes()
    for marker in (b"WOU_ZH_ENABLED", b"WOU_ZH_GAMEPAD"):
        if marker not in raw:
            raise RuntimeError(
                f"DOSBox-X binary at {bin_path} is missing expected runtime marker {marker!r}. "
                "Please re-run runtime/dosboxx/apply_patch.py and rebuild dosbox-x before packaging."
            )
    if not allow_stale:
        src_dir = ROOT / "runtime" / "dosboxx"
        newest_src = max(
            (p.stat().st_mtime for p in src_dir.glob("wou_zh*.*") if p.is_file()),
            default=0.0,
        )
        bin_mtime = bin_path.stat().st_mtime
        if bin_mtime + 2.0 < newest_src:
            raise RuntimeError(
                f"DOSBox-X binary at {bin_path} is older than runtime/dosboxx/wou_zh* sources. "
                "Please re-run runtime/dosboxx/apply_patch.py and rebuild dosbox-x "
                "(or pass --allow-stale-dosbox to override)."
            )


def build_release(
    version: str,
    include_dosbox: bool,
    include_font: bool,
    explicit_font: str = "",
    platform: str = "",
    dosbox_dir: str = "",
    include_python: bool = False,
    python_dir: str = "",
    allow_stale_dosbox: bool = False,
) -> dict:
    is_macos = _is_macos_platform(platform)
    is_linux = _is_linux_platform(platform)
    is_unix = is_macos or is_linux
    plat_suffix = f"-{platform}" if platform else ""
    pkg_name = f"Worlds-of-Ultima-zhTW-{version}{plat_suffix}"
    dist_root = ROOT / "dist"
    stage_dir = dist_root / pkg_name
    archive_path = dist_root / (f"{pkg_name}.tar.gz" if is_linux else f"{pkg_name}.zip")

    if stage_dir.exists():
        shutil.rmtree(stage_dir)
    stage_dir.mkdir(parents=True, exist_ok=True)

    required_files = list(COMMON_REQUIRED_FILES)
    if is_macos:
        required_files.extend(MACOS_LAUNCHER_FILES)
    elif is_linux:
        required_files.extend(LINUX_LAUNCHER_FILES)
    elif platform.lower().startswith("win"):
        required_files.extend(WINDOWS_LAUNCHER_FILES)
    else:
        required_files.extend(WINDOWS_LAUNCHER_FILES)
        required_files.extend(MACOS_LAUNCHER_FILES)
        required_files.extend(LINUX_LAUNCHER_FILES)

    missing = [rel for rel in required_files if not (ROOT / rel).exists()]
    if missing:
        raise FileNotFoundError(f"Missing required release files: {missing}")

    copied: list[str] = []
    for rel in required_files:
        src = ROOT / rel
        dst = stage_dir / rel
        dst.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(src, dst)
        if dst.suffix.lower() in {".sh", ".command"}:
            _normalize_lf(dst)
        copied.append(rel)

    if include_dosbox:
        if is_unix:
            default_sub = "macos-dosbox" if is_macos else "linux-dosbox"
            src_dir = Path(dosbox_dir) if dosbox_dir else (ROOT / "build" / default_sub)
            bin_src = src_dir / "dosbox-x"
            if not bin_src.is_file():
                raise FileNotFoundError(f"Patched Unix dosbox-x binary not found at {bin_src}")
            verify_dosbox_binary(bin_src, allow_stale=allow_stale_dosbox)
            dst_dosbox = stage_dir / "dosbox-x"
            dst_dosbox.mkdir(parents=True, exist_ok=True)
            shutil.copy2(bin_src, dst_dosbox / "dosbox-x")
            copied.append("dosbox-x/dosbox-x")
            libs_src = src_dir / "libs"
            if libs_src.is_dir():
                dst_libs = dst_dosbox / "libs"
                dst_libs.mkdir(parents=True, exist_ok=True)
                for lib in sorted(libs_src.iterdir()):
                    if lib.is_dir():
                        continue
                    if is_macos and not lib.name.endswith(".dylib"):
                        continue
                    if is_linux and (".so" not in lib.name):
                        continue
                    shutil.copy2(lib, dst_libs / lib.name, follow_symlinks=False)
                    copied.append(f"dosbox-x/libs/{lib.name}")
            copying_src = src_dir / "COPYING"
            if not copying_src.is_file():
                copying_src = ROOT / "build" / "dosbox-x-wou" / "COPYING"
            if copying_src.is_file():
                shutil.copy2(copying_src, dst_dosbox / "COPYING")
                copied.append("dosbox-x/COPYING")
        else:
            exe_src = (
                (Path(dosbox_dir) / "dosbox-x.exe")
                if dosbox_dir
                else (ROOT / "build" / "dosbox-x-wou" / "bin" / "x64" / "Release" / "dosbox-x.exe")
            )
            copying_src = (
                (Path(dosbox_dir) / "COPYING")
                if (dosbox_dir and (Path(dosbox_dir) / "COPYING").is_file())
                else (ROOT / "build" / "dosbox-x-wou" / "COPYING")
            )
            if not exe_src.exists():
                raise FileNotFoundError(f"Patched dosbox-x.exe not found at {exe_src}")
            verify_dosbox_binary(exe_src, allow_stale=allow_stale_dosbox)
            dst_exe = stage_dir / "dosbox-x" / "dosbox-x.exe"
            dst_exe.parent.mkdir(parents=True, exist_ok=True)
            shutil.copy2(exe_src, dst_exe)
            copied.append("dosbox-x/dosbox-x.exe")
            if copying_src.exists():
                shutil.copy2(copying_src, stage_dir / "dosbox-x" / "COPYING")
                copied.append("dosbox-x/COPYING")

    if include_font:
        font_src = resolve_font_path(explicit_font)
        ofl_src = ROOT / "docs" / "licenses" / "OFL-1.1-jf-openhuninn.txt"
        dst_font = stage_dir / "fonts" / "jf-openhuninn-2.1.ttf"
        dst_font.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(font_src, dst_font)
        copied.append("fonts/jf-openhuninn-2.1.ttf")
        shutil.copy2(ofl_src, stage_dir / "fonts" / "OFL-1.1-jf-openhuninn.txt")
        copied.append("fonts/OFL-1.1-jf-openhuninn.txt")

    if include_python:
        plat_key = "macos-arm64" if is_macos else ("linux-x64" if is_linux else "win64")
        py_src = Path(python_dir) if python_dir else (ROOT / "build" / f"portable-python-{plat_key}")
        req_bin = (py_src / "bin" / "python3") if is_unix else (py_src / "pythonw.exe")
        if not (req_bin.is_file() or req_bin.is_symlink()):
            raise FileNotFoundError(
                f"Portable Python runtime not found at {py_src} (missing {req_bin.name}). "
                f"Run: python tools/fetch_portable_python.py --platform {plat_key}"
            )
        shutil.copytree(py_src, stage_dir / "python", symlinks=True)
        copied.append("python/")

    violations = audit_staging(stage_dir)
    if violations:
        shutil.rmtree(stage_dir)
        raise RuntimeError(f"Release staging audit FAILED: {violations}")

    # Emit SHA256SUMS.txt (regular files only; symlinks are preserved in the archive)
    sums_lines: list[str] = []
    for p in sorted(stage_dir.rglob("*")):
        if not p.is_symlink() and p.is_file():
            rel = p.relative_to(stage_dir).as_posix()
            sums_lines.append(f"{sha256_file(p)}  {rel}")
    (stage_dir / "SHA256SUMS.txt").write_text("\n".join(sums_lines) + "\n", encoding="utf-8")

    if is_linux:
        _write_tar_gz(stage_dir, pkg_name, archive_path)
    else:
        if archive_path.exists():
            archive_path.unlink()
        with zipfile.ZipFile(archive_path, "w", compression=zipfile.ZIP_DEFLATED) as zf:
            for p in sorted(stage_dir.rglob("*")):
                if p.is_symlink() or p.is_file():
                    arc = f"{pkg_name}/{p.relative_to(stage_dir).as_posix()}"
                    _write_zip_entry(zf, p, arc, is_unix=is_unix)

    archive_sha = sha256_file(archive_path)
    archive_bytes = archive_path.stat().st_size
    return {
        "status": "PASS",
        "version": version,
        "platform": platform,
        "include_dosbox": include_dosbox,
        "include_font": include_font,
        "include_python": include_python,
        "file_count": len(sums_lines) + 1,
        "stage_dir": stage_dir.as_posix(),
        "archive_path": archive_path.as_posix(),
        "zip_path": archive_path.as_posix(),
        "zip_sha256": archive_sha,
        "zip_bytes": archive_bytes,
    }


def main() -> int:
    ap = argparse.ArgumentParser(description="Package Worlds of Ultima zh-TW release archive")
    ap.add_argument("--version", default="v1.0.0-beta.1")
    ap.add_argument("--include-dosbox", action="store_true",
                    help="Bundle patched dosbox-x binary + GPLv2 COPYING")
    ap.add_argument("--include-font", action="store_true",
                    help="Bundle SIL OFL 1.1 jf-openhuninn-2.1.ttf + license text")
    ap.add_argument("--include-python", action="store_true",
                    help="Bundle portable Python 3.12 + Tk runtime for zero-dependency GUI launcher")
    ap.add_argument("--no-python", action="store_true",
                    help="Omit bundled portable Python even when --out-of-the-box is set")
    ap.add_argument("--font", default="",
                    help="Explicit path to jf-openhuninn-2.1.ttf when using --include-font")
    ap.add_argument("--dosbox-dir", default="",
                    help="Explicit directory containing built dosbox-x binary (and libs/ on macOS)")
    ap.add_argument("--python-dir", default="",
                    help="Explicit directory containing prepared portable Python runtime")
    ap.add_argument("--out-of-the-box", action="store_true",
                    help="Shorthand for --include-dosbox --include-font --include-python (ready-to-play ZIP)")
    ap.add_argument("--platform", default="",
                    help="Platform suffix (e.g. win64, macos-arm64); defaults to win64 with --out-of-the-box")
    ap.add_argument("--allow-stale-dosbox", action="store_true",
                    help="Bypass mtime freshness check when packaging a prebuilt dosbox-x binary")
    args = ap.parse_args()

    inc_dosbox = args.include_dosbox or args.out_of_the_box
    inc_font = args.include_font or args.out_of_the_box
    inc_python = (args.include_python or args.out_of_the_box) and (not args.no_python)
    platform = args.platform.strip() or ("win64" if inc_dosbox else "")
    res = build_release(
        args.version,
        inc_dosbox,
        inc_font,
        args.font,
        platform=platform,
        dosbox_dir=args.dosbox_dir,
        include_python=inc_python,
        python_dir=args.python_dir,
        allow_stale_dosbox=args.allow_stale_dosbox,
    )
    print(json.dumps(res, indent=2, ensure_ascii=False))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
