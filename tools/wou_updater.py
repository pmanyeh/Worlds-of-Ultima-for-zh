#!/usr/bin/env python3
"""Cross-platform Update Checker & Safe In-Place Self-Updater for Worlds of Ultima zh-TW.

Design guarantees:
- Works with BOTH unified multi-version releases (e.g. v1.0.1..v1.0.4 assets under one
  GitHub Release tag) AND separate per-version release tags (v1.0.4, v1.1.0, ...).
- Verifies archive integrity via companion `.sha256` asset AND internal `SHA256SUMS.txt`.
- Strictly preserves user data: NEVER modifies `local/`, `config/local.json`,
  `config/user_settings.json`, or user-added custom fonts.
- Refuses in-place overwrite inside a developer `.git/` working tree or read-only folder
  (still allows checking for updates and opening the GitHub Releases download page).
- Uses an external handoff script (`apply_update.ps1` on Windows, `apply_update.sh` on
  macOS/Linux) so the running launcher process exits before replacing locked files, then
  automatically relaunches the updated launcher.
"""

from __future__ import annotations

import argparse
import hashlib
import json
import os
import re
import shutil
import ssl
import stat
import subprocess
import sys
import tarfile
import time
import urllib.error
import urllib.request
import zipfile
from dataclasses import asdict, dataclass
from pathlib import Path
from typing import Any, Callable

ROOT = Path(__file__).resolve().parent.parent

REPO_SLUG = "pmanyeh/Worlds-of-Ultima-for-zh"
RELEASES_API_URL = f"https://api.github.com/repos/{REPO_SLUG}/releases?per_page=10"
RELEASES_PAGE_URL = f"https://github.com/{REPO_SLUG}/releases"
USER_AGENT = "Worlds-of-Ultima-for-zh-Updater/1.0"

CACHE_TTL_SECONDS = 6 * 3600  # 6 hours for silent background startup checks

ASSET_RE = re.compile(
    r"^Worlds-of-Ultima-zhTW-(v\d+\.\d+\.\d+(?:-[0-9A-Za-z.]+)?)-(win64|macos-arm64|linux-x64)\.(zip|tar\.gz)$"
)
SEMVER_RE = re.compile(r"^v?(\d+)\.(\d+)\.(\d+)(?:-([0-9A-Za-z.]+))?$")
SHA256_HEX_RE = re.compile(r"\b([0-9a-fA-F]{64})\b")

PROTECTED_TOP_DIRS = frozenset({"local", ".git", "private", "upstream", "evidence", "build", "dist"})
PROTECTED_REL_FILES = frozenset({"config/local.json", "config/user_settings.json"})


@dataclass
class ReleaseCandidate:
    version: str
    platform: str
    tag_name: str
    release_name: str
    release_url: str
    release_notes: str
    published_at: str
    asset_name: str
    asset_url: str
    asset_size: int
    sha256_url: str = ""
    expected_sha256: str = ""

    def to_dict(self) -> dict[str, Any]:
        return asdict(self)

    @classmethod
    def from_dict(cls, data: dict[str, Any]) -> ReleaseCandidate:
        return cls(
            version=str(data.get("version", "")),
            platform=str(data.get("platform", "")),
            tag_name=str(data.get("tag_name", "")),
            release_name=str(data.get("release_name", "")),
            release_url=str(data.get("release_url", RELEASES_PAGE_URL)),
            release_notes=str(data.get("release_notes", "")),
            published_at=str(data.get("published_at", "")),
            asset_name=str(data.get("asset_name", "")),
            asset_url=str(data.get("asset_url", "")),
            asset_size=int(data.get("asset_size", 0) or 0),
            sha256_url=str(data.get("sha256_url", "")),
            expected_sha256=str(data.get("expected_sha256", "")),
        )


def detect_platform_key(plat: str | None = None) -> str:
    p = (plat or sys.platform).lower()
    if p == "win32" or p.startswith("win"):
        return "win64"
    if p == "darwin" or p.startswith("mac"):
        return "macos-arm64"
    return "linux-x64"


def parse_version(ver: str) -> tuple[int, int, int, int, tuple[tuple[int, int | str], ...]]:
    """Parse semver string into a comparable tuple (stable releases sort after prereleases)."""
    m = SEMVER_RE.match(ver.strip())
    if not m:
        return (0, 0, 0, 0, ())
    major, minor, patch = int(m.group(1)), int(m.group(2)), int(m.group(3))
    pre = m.group(4) or ""
    if not pre:
        return (major, minor, patch, 1, ())
    parts: list[tuple[int, int | str]] = []
    for tok in pre.split("."):
        if tok.isdigit():
            parts.append((0, int(tok)))
        else:
            parts.append((1, tok))
    return (major, minor, patch, 0, tuple(parts))


def is_newer_version(remote_ver: str, current_ver: str) -> bool:
    return parse_version(remote_ver) > parse_version(current_ver)


def sha256_file(path: Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as f:
        for chunk in iter(lambda: f.read(65536), b""):
            h.update(chunk)
    return h.hexdigest().lower()


def parse_sha256_text(text: str, filename: str = "") -> str:
    """Extract a 64-char hex SHA-256 digest from a `.sha256` file or release note text."""
    lines = [ln.strip() for ln in text.splitlines() if ln.strip()]
    if filename:
        for ln in lines:
            if filename in ln:
                m = SHA256_HEX_RE.search(ln)
                if m:
                    return m.group(1).lower()
    for ln in lines:
        m = SHA256_HEX_RE.search(ln)
        if m:
            return m.group(1).lower()
    return ""


def _is_ssl_cert_error(exc: BaseException) -> bool:
    if isinstance(exc, ssl.SSLError):
        return True
    if isinstance(exc, urllib.error.URLError) and isinstance(exc.reason, ssl.SSLError):
        return True
    return "CERTIFICATE_VERIFY_FAILED" in str(exc)


def http_get_bytes(url: str, *, timeout: int = 15, accept: str = "*/*") -> bytes:
    """Fetch bytes over HTTPS, falling back to system `curl` on Unix SSL CA store issues."""
    req = urllib.request.Request(
        url,
        headers={
            "User-Agent": USER_AGENT,
            "Accept": accept,
        },
    )
    try:
        with urllib.request.urlopen(req, timeout=timeout) as resp:
            return resp.read()
    except Exception as exc:
        if sys.platform != "win32" and _is_ssl_cert_error(exc) and shutil.which("curl"):
            proc = subprocess.run(
                [
                    "curl",
                    "-fsSL",
                    "--max-time",
                    str(timeout),
                    "-H",
                    f"User-Agent: {USER_AGENT}",
                    "-H",
                    f"Accept: {accept}",
                    url,
                ],
                capture_output=True,
                timeout=timeout + 5,
            )
            if proc.returncode == 0:
                return proc.stdout
            raise RuntimeError(f"curl failed (rc={proc.returncode}): {proc.stderr.decode('utf-8', 'ignore').strip()}")
        raise


def download_file(
    url: str,
    dest_path: Path,
    *,
    timeout: int = 120,
    progress_cb: Callable[[int, int], None] | None = None,
    cancel_check: Callable[[], bool] | None = None,
) -> Path:
    """Stream-download a file with optional progress reporting and cancellation."""
    dest_path.parent.mkdir(parents=True, exist_ok=True)
    part_path = dest_path.with_name(dest_path.name + ".part")
    if part_path.exists():
        part_path.unlink()

    req = urllib.request.Request(url, headers={"User-Agent": USER_AGENT})
    try:
        with urllib.request.urlopen(req, timeout=timeout) as resp, part_path.open("wb") as out:
            total_hdr = resp.headers.get("Content-Length")
            total = int(total_hdr) if (total_hdr and total_hdr.isdigit()) else 0
            done = 0
            while True:
                if cancel_check is not None and cancel_check():
                    raise InterruptedError("使用者已取消下載")
                chunk = resp.read(65536)
                if not chunk:
                    break
                out.write(chunk)
                done += len(chunk)
                if progress_cb is not None:
                    progress_cb(done, total)
        part_path.replace(dest_path)
        return dest_path
    except Exception as exc:
        part_path.unlink(missing_ok=True)
        if sys.platform != "win32" and _is_ssl_cert_error(exc) and shutil.which("curl"):
            proc = subprocess.run(
                [
                    "curl",
                    "-fsSL",
                    "--max-time",
                    str(timeout),
                    "-A",
                    USER_AGENT,
                    "-o",
                    str(part_path),
                    url,
                ],
                capture_output=True,
                timeout=timeout + 10,
            )
            if proc.returncode != 0:
                part_path.unlink(missing_ok=True)
                raise RuntimeError(
                    f"curl download failed (rc={proc.returncode}): {proc.stderr.decode('utf-8', 'ignore').strip()}"
                )
            sz = part_path.stat().st_size
            if progress_cb is not None:
                progress_cb(sz, sz)
            part_path.replace(dest_path)
            return dest_path
        raise


def select_latest_release_asset(
    releases: list[dict[str, Any]],
    platform_key: str,
) -> ReleaseCandidate | None:
    """Pick the highest-semver asset matching `platform_key` across all non-draft GitHub releases."""
    best: ReleaseCandidate | None = None
    best_key: tuple[Any, ...] | None = None

    for rel in releases:
        if not isinstance(rel, dict) or rel.get("draft"):
            continue
        assets = rel.get("assets") or []
        if not isinstance(assets, list):
            continue
        sha_map: dict[str, str] = {}
        for a in assets:
            if isinstance(a, dict) and str(a.get("name", "")).endswith(".sha256"):
                sha_map[str(a["name"])] = str(a.get("browser_download_url", ""))

        rel_body = str(rel.get("body") or "")
        rel_url = str(rel.get("html_url") or RELEASES_PAGE_URL)
        rel_tag = str(rel.get("tag_name") or "")
        rel_name = str(rel.get("name") or rel_tag)
        rel_pub = str(rel.get("published_at") or "")

        for a in assets:
            if not isinstance(a, dict):
                continue
            aname = str(a.get("name", ""))
            m = ASSET_RE.match(aname)
            if not m:
                continue
            ver, plat, _ext = m.group(1), m.group(2), m.group(3)
            if plat != platform_key:
                continue
            aurl = str(a.get("browser_download_url", ""))
            if not aurl:
                continue
            vkey = parse_version(ver)
            if best_key is None or vkey > best_key:
                best_key = vkey
                best = ReleaseCandidate(
                    version=ver,
                    platform=plat,
                    tag_name=rel_tag,
                    release_name=rel_name,
                    release_url=rel_url,
                    release_notes=rel_body,
                    published_at=rel_pub,
                    asset_name=aname,
                    asset_url=aurl,
                    asset_size=int(a.get("size", 0) or 0),
                    sha256_url=sha_map.get(aname + ".sha256", ""),
                    expected_sha256=parse_sha256_text(rel_body, filename=aname),
                )
    return best


def check_for_updates(
    current_version: str,
    *,
    platform_key: str | None = None,
    force: bool = False,
    cache_path: Path | None = None,
    api_url: str = RELEASES_API_URL,
    timeout: int = 12,
    fetcher: Callable[[str], bytes] | None = None,
) -> dict[str, Any]:
    """Query GitHub Releases (with local TTL cache) and compare against `current_version`."""
    plat = platform_key or detect_platform_key()
    cpath = cache_path if cache_path is not None else (ROOT / "local" / "update_cache.json")
    now = int(time.time())

    if not force and cpath.is_file():
        try:
            cached = json.loads(cpath.read_text(encoding="utf-8"))
            if (
                isinstance(cached, dict)
                and cached.get("platform") == plat
                and (now - int(cached.get("checked_at", 0))) < CACHE_TTL_SECONDS
                and isinstance(cached.get("candidate"), dict)
            ):
                cand = ReleaseCandidate.from_dict(cached["candidate"])
                return {
                    "ok": True,
                    "from_cache": True,
                    "current_version": current_version,
                    "platform": plat,
                    "update_available": is_newer_version(cand.version, current_version),
                    "candidate": cand,
                }
        except Exception:
            pass

    raw = (
        fetcher(api_url)
        if fetcher is not None
        else http_get_bytes(api_url, timeout=timeout, accept="application/vnd.github+json")
    )
    releases = json.loads(raw.decode("utf-8"))
    if not isinstance(releases, list):
        raise ValueError("GitHub Releases API 回傳格式異常")

    cand = select_latest_release_asset(releases, plat)
    if cand is None:
        return {
            "ok": True,
            "from_cache": False,
            "current_version": current_version,
            "platform": plat,
            "update_available": False,
            "candidate": None,
        }

    try:
        cpath.parent.mkdir(parents=True, exist_ok=True)
        cpath.write_text(
            json.dumps(
                {
                    "checked_at": now,
                    "platform": plat,
                    "candidate": cand.to_dict(),
                },
                indent=2,
                ensure_ascii=False,
            )
            + "\n",
            encoding="utf-8",
        )
    except OSError:
        pass

    return {
        "ok": True,
        "from_cache": False,
        "current_version": current_version,
        "platform": plat,
        "update_available": is_newer_version(cand.version, current_version),
        "candidate": cand,
    }


def can_self_update(root: Path = ROOT) -> tuple[bool, str]:
    """Return whether in-place self-update is safe in `root`."""
    if (root / ".git").exists():
        return (
            False,
            "偵測到 Git 開發者工作目錄（含 .git），為避免覆蓋本機原始碼，請改用 git pull 更新或手動下載。",
        )
    probe = root / ".wou_update_write_probe"
    try:
        probe.write_text("ok", encoding="ascii")
        probe.unlink(missing_ok=True)
    except OSError as exc:
        return (
            False,
            f"安裝資料夾目前無寫入權限（{exc}），無法自動覆蓋更新；請改用「開啟下載頁面」手動更新。",
        )
    return True, "可進行安全就地更新（完整保留 local/ 存檔與 config/ 個人設定）"


def _safe_extract_zip(archive_path: Path, dest_dir: Path) -> None:
    """Extract a ZIP archive safely, preserving Unix symlinks and executable permissions."""
    dest_resolved = dest_dir.resolve()
    with zipfile.ZipFile(archive_path, "r") as zf:
        for info in zf.infolist():
            name = info.filename
            if not name or name.startswith("/") or name.startswith("\\"):
                raise ValueError(f"Unsafe archive entry path: {name!r}")
            target = (dest_dir / name).resolve()
            if dest_resolved != target and dest_resolved not in target.parents:
                raise ValueError(f"Path traversal detected in archive: {name!r}")

            mode = info.external_attr >> 16
            if info.is_dir():
                target.mkdir(parents=True, exist_ok=True)
                continue

            target.parent.mkdir(parents=True, exist_ok=True)
            if sys.platform != "win32" and stat.S_ISLNK(mode):
                link_target = zf.read(info).decode("utf-8")
                if target.exists() or target.is_symlink():
                    target.unlink()
                os.symlink(link_target, target)
            else:
                with zf.open(info, "r") as src, target.open("wb") as out:
                    shutil.copyfileobj(src, out, length=65536)
                if sys.platform != "win32" and (mode & 0o777):
                    os.chmod(target, mode & 0o777)


def _safe_extract_tar_gz(archive_path: Path, dest_dir: Path) -> None:
    dest_resolved = dest_dir.resolve()
    with tarfile.open(archive_path, "r:gz") as tf:
        for member in tf.getmembers():
            name = member.name
            if not name or name.startswith("/") or ".." in Path(name).parts:
                raise ValueError(f"Unsafe tar entry path: {name!r}")
            target = (dest_dir / name).resolve()
            if dest_resolved != target and dest_resolved not in target.parents:
                raise ValueError(f"Path traversal detected in tar: {name!r}")
        try:
            tf.extractall(dest_dir, filter="tar")
        except TypeError:
            tf.extractall(dest_dir)


def parse_sha256sums(path: Path) -> dict[str, str]:
    """Parse `SHA256SUMS.txt` into {rel_posix_path: sha256_hex}."""
    out: dict[str, str] = {}
    if not path.is_file():
        return out
    for line in path.read_text(encoding="utf-8", errors="ignore").splitlines():
        line = line.strip()
        if not line:
            continue
        m = re.match(r"^([0-9a-fA-F]{64})\s+\*?(.+)$", line)
        if m:
            out[m.group(2).strip()] = m.group(1).lower()
    return out


def should_skip_python_copy(current_root: Path, staged_root: Path) -> bool:
    """Return True if bundled `python/` SHA256SUMS entries are identical and already installed."""
    cur_py = current_root / "python"
    new_py = staged_root / "python"
    if not cur_py.is_dir() or not new_py.is_dir():
        return False
    cur_sums = {k: v for k, v in parse_sha256sums(current_root / "SHA256SUMS.txt").items() if k.startswith("python/")}
    new_sums = {k: v for k, v in parse_sha256sums(staged_root / "SHA256SUMS.txt").items() if k.startswith("python/")}
    return bool(cur_sums) and cur_sums == new_sums


def verify_staged_package(staged_root: Path) -> None:
    """Verify key files inside an extracted release folder against its `SHA256SUMS.txt`."""
    sums_path = staged_root / "SHA256SUMS.txt"
    if not sums_path.is_file():
        raise ValueError("更新包缺少 SHA256SUMS.txt，拒絕套用")
    sums = parse_sha256sums(sums_path)
    required = [
        "tools/wou_launcher.py",
        "translations/se/wou_zhtw.woupack",
        "translations/md/wou_zhtw.woupack",
    ]
    for rel in required:
        fp = staged_root / rel
        if not fp.is_file():
            raise ValueError(f"更新包缺少必要檔案：{rel}")
        expected = sums.get(rel)
        if expected and sha256_file(fp) != expected:
            raise ValueError(f"更新包檔案校驗失敗：{rel}")


def download_and_stage_update(
    candidate: ReleaseCandidate,
    *,
    root: Path = ROOT,
    status_cb: Callable[[str], None] | None = None,
    progress_cb: Callable[[int, int], None] | None = None,
    cancel_check: Callable[[], bool] | None = None,
) -> Path:
    """Download, verify SHA-256, and extract `candidate` into `local/update_staging/<ver>/`."""
    stage_base = root / "local" / "update_staging" / candidate.version
    if stage_base.exists():
        shutil.rmtree(stage_base, ignore_errors=True)
    stage_base.mkdir(parents=True, exist_ok=True)

    # 1. Resolve expected SHA-256 (companion .sha256 preferred)
    expected_sha = candidate.expected_sha256.strip().lower()
    if candidate.sha256_url:
        if status_cb:
            status_cb("正在下載 SHA-256 校驗碼…")
        sha_raw = http_get_bytes(candidate.sha256_url, timeout=20).decode("utf-8", errors="ignore")
        parsed = parse_sha256_text(sha_raw, filename=candidate.asset_name)
        if parsed:
            expected_sha = parsed

    # 2. Download archive
    archive_path = stage_base / candidate.asset_name
    if status_cb:
        status_cb(f"正在下載 {candidate.asset_name}…")
    download_file(
        candidate.asset_url,
        archive_path,
        timeout=300,
        progress_cb=progress_cb,
        cancel_check=cancel_check,
    )

    if cancel_check and cancel_check():
        raise InterruptedError("使用者已取消更新")

    # 3. Verify archive SHA-256
    if status_cb:
        status_cb("正在驗證壓縮包 SHA-256 完整性…")
    actual_sha = sha256_file(archive_path)
    if expected_sha and actual_sha != expected_sha:
        archive_path.unlink(missing_ok=True)
        raise ValueError(
            f"壓縮包 SHA-256 驗證失敗！\n預期：{expected_sha}\n實際：{actual_sha}\n已中止更新。"
        )

    # 4. Extract archive
    if status_cb:
        status_cb("正在解壓縮更新檔案…")
    extract_dir = stage_base / "extracted"
    extract_dir.mkdir(parents=True, exist_ok=True)
    if candidate.asset_name.endswith(".tar.gz"):
        _safe_extract_tar_gz(archive_path, extract_dir)
    else:
        if sys.platform == "darwin" and shutil.which("unzip"):
            proc = subprocess.run(
                ["unzip", "-qo", str(archive_path), "-d", str(extract_dir)],
                capture_output=True,
                text=True,
                timeout=120,
            )
            if proc.returncode != 0:
                _safe_extract_zip(archive_path, extract_dir)
        else:
            _safe_extract_zip(archive_path, extract_dir)

    # Locate top-level package folder inside extracted/
    children = [p for p in extract_dir.iterdir() if p.is_dir()]
    if len(children) == 1 and (children[0] / "tools" / "wou_launcher.py").is_file():
        staged_root = children[0]
    elif (extract_dir / "tools" / "wou_launcher.py").is_file():
        staged_root = extract_dir
    else:
        raise ValueError("無法在解壓縮結果中找到有效的套件根目錄（缺少 tools/wou_launcher.py）")

    if status_cb:
        status_cb("正在檢查解壓後檔案完整性…")
    verify_staged_package(staged_root)
    return staged_root


def write_apply_script_windows(
    script_path: Path,
    *,
    launcher_pid: int,
    staged_root: Path,
    target_root: Path,
    version: str,
    skip_python: bool,
    relaunch: bool = True,
) -> Path:
    """Write a detached PowerShell script that applies staged update after launcher exits."""
    relaunch_bat = target_root / "開始遊玩_創世紀外傳繁中版.bat"
    result_file = target_root / "local" / "update_last_result.json"
    skip_flag = "$true" if skip_python else "$false"
    relaunch_flag = "$true" if relaunch else "$false"

    ps_code = f'''param()
$ErrorActionPreference = "Stop"
$LauncherPid = {int(launcher_pid)}
$StageDir    = "{str(staged_root.resolve())}"
$TargetDir   = "{str(target_root.resolve())}"
$Version     = "{version}"
$SkipPython  = {skip_flag}
$DoRelaunch  = {relaunch_flag}
$RelaunchBat = "{str(relaunch_bat.resolve())}"
$ResultFile  = "{str(result_file.resolve())}"

function Write-ResultJson($status, $msg) {{
    $parent = Split-Path -Parent $ResultFile
    if (!(Test-Path $parent)) {{ New-Item -ItemType Directory -Force -Path $parent | Out-Null }}
    $obj = [ordered]@{{
        status  = $status
        version = $Version
        message = $msg
        ts      = [int][double]::Parse((Get-Date -UFormat %s))
    }}
    $json = ($obj | ConvertTo-Json -Compress)
    $utf8 = New-Object System.Text.UTF8Encoding($false)
    [System.IO.File]::WriteAllText($ResultFile, $json + "`n", $utf8)
}}

try {{
    # Wait up to 15s for the launcher process to exit and release file locks
    if ($LauncherPid -gt 0) {{
        for ($i = 0; $i -lt 50; $i++) {{
            $p = Get-Process -Id $LauncherPid -ErrorAction SilentlyContinue
            if ($null -eq $p) {{ break }}
            Start-Sleep -Milliseconds 300
        }}
        Start-Sleep -Milliseconds 300
    }}

    $ProtectedTop = @("local", ".git", "private", "upstream", "evidence", "build", "dist")
    $ProtectedRel = @("config/local.json", "config/user_settings.json")

    $files = Get-ChildItem -Path $StageDir -Recurse -File
    foreach ($f in $files) {{
        $rel = $f.FullName.Substring($StageDir.Length).TrimStart('\\', '/')
        $relPosix = $rel -replace '\\\\', '/'
        $top = ($relPosix -split '/')[0].ToLowerInvariant()
        if ($ProtectedTop -contains $top) {{ continue }}
        if ($ProtectedRel -contains $relPosix.ToLowerInvariant()) {{ continue }}
        if ($SkipPython -and $top -eq "python") {{ continue }}

        $dst = Join-Path $TargetDir $rel
        $dstParent = Split-Path -Parent $dst
        if (!(Test-Path $dstParent)) {{
            New-Item -ItemType Directory -Force -Path $dstParent | Out-Null
        }}

        $copied = $false
        for ($try = 0; $try -lt 8; $try++) {{
            try {{
                Copy-Item -Path $f.FullName -Destination $dst -Force
                $copied = $true
                break
            }} catch {{
                Start-Sleep -Milliseconds 350
            }}
        }}
        if (!$copied) {{
            throw "無法覆寫檔案（可能仍被佔用）：$relPosix"
        }}
    }}

    Write-ResultJson "ok" "已成功更新至 $Version"
}} catch {{
    Write-ResultJson "error" $_.Exception.Message
}}

if ($DoRelaunch -and (Test-Path $RelaunchBat)) {{
    Start-Process -FilePath "cmd.exe" -ArgumentList @("/c", "`"$RelaunchBat`"") -WorkingDirectory $TargetDir -WindowStyle Hidden
}}
'''
    script_path.parent.mkdir(parents=True, exist_ok=True)
    # PowerShell 5.1 parses UTF-8 scripts with non-ASCII chars reliably when UTF-8 BOM is present
    script_path.write_text(ps_code, encoding="utf-8-sig")
    return script_path


def write_apply_script_unix(
    script_path: Path,
    *,
    launcher_pid: int,
    staged_root: Path,
    target_root: Path,
    version: str,
    skip_python: bool,
    relaunch: bool = True,
) -> Path:
    """Write a detached POSIX bash script that applies staged update after launcher exits."""
    is_mac = sys.platform == "darwin"
    relaunch_entry = target_root / (
        "開始遊玩_創世紀外傳繁中版.command" if is_mac else "開始遊玩_創世紀外傳繁中版.sh"
    )
    result_file = target_root / "local" / "update_last_result.json"

    def _sq(s: str) -> str:
        return "'" + s.replace("'", "'\"'\"'") + "'"

    sh_code = f"""#!/usr/bin/env bash
set -euo pipefail
LAUNCHER_PID={int(launcher_pid)}
STAGE_DIR={_sq(str(staged_root.resolve()))}
TARGET_DIR={_sq(str(target_root.resolve()))}
VERSION={_sq(version)}
SKIP_PYTHON={1 if skip_python else 0}
DO_RELAUNCH={1 if relaunch else 0}
RELAUNCH_ENTRY={_sq(str(relaunch_entry.resolve()))}
RESULT_FILE={_sq(str(result_file.resolve()))}

write_result() {{
    local st="$1"
    local msg="$2"
    mkdir -p "$(dirname "$RESULT_FILE")"
    printf '{{"status":"%s","version":"%s","message":"%s","ts":%s}}\\n' \\
        "$st" "$VERSION" "${{msg//\\"/\'}}" "$(date +%s)" >"$RESULT_FILE"
}}

if [[ "$LAUNCHER_PID" -gt 0 ]]; then
    for _ in $(seq 1 50); do
        if ! kill -0 "$LAUNCHER_PID" 2>/dev/null; then
            break
        fi
        sleep 0.3
    done
    sleep 0.3
fi

apply_all() {{
    cd "$STAGE_DIR"
    while IFS= read -r -d '' item; do
        rel="${{item#./}}"
        top="${{rel%%/*}}"
        case "$top" in
            local|.git|private|upstream|evidence|build|dist) continue ;;
        esac
        case "$rel" in
            config/local.json|config/user_settings.json) continue ;;
        esac
        if [[ "$SKIP_PYTHON" == "1" && "$top" == "python" ]]; then
            continue
        fi
        dst="$TARGET_DIR/$rel"
        mkdir -p "$(dirname "$dst")"
        if [[ -L "$item" ]]; then
            rm -f "$dst"
            cp -P "$item" "$dst"
        else
            cp -p "$item" "$dst"
        fi
    done < <(find . \\( -type f -o -type l \\) -print0)

    if [[ "$(uname -s)" == "Darwin" ]]; then
        xattr -dr com.apple.quarantine "$TARGET_DIR" 2>/dev/null || true
    fi
    chmod +x "$TARGET_DIR"/開始遊玩_創世紀外傳繁中版.* 2>/dev/null || true
    chmod +x "$TARGET_DIR"/scripts/*.sh "$TARGET_DIR"/scripts/*.command 2>/dev/null || true
    [[ -f "$TARGET_DIR/dosbox-x/dosbox-x" ]] && chmod +x "$TARGET_DIR/dosbox-x/dosbox-x" || true
}}

if apply_all; then
    write_result "ok" "已成功更新至 $VERSION"
else
    write_result "error" "更新檔案複製過程發生錯誤"
fi

if [[ "$DO_RELAUNCH" == "1" && -x "$RELAUNCH_ENTRY" ]]; then
    nohup bash "$RELAUNCH_ENTRY" >/dev/null 2>&1 &
fi
"""
    script_path.parent.mkdir(parents=True, exist_ok=True)
    script_path.write_text(sh_code, encoding="utf-8", newline="\n")
    if sys.platform != "win32":
        script_path.chmod(0o755)
    return script_path


def launch_detached_apply(
    staged_root: Path,
    version: str,
    *,
    root: Path = ROOT,
    launcher_pid: int | None = None,
    relaunch: bool = True,
) -> Path:
    """Spawn the detached platform apply script and return its path."""
    pid = os.getpid() if launcher_pid is None else launcher_pid
    skip_py = should_skip_python_copy(root, staged_root)
    staging_parent = root / "local" / "update_staging"

    if sys.platform == "win32":
        script = write_apply_script_windows(
            staging_parent / "apply_update.ps1",
            launcher_pid=pid,
            staged_root=staged_root,
            target_root=root,
            version=version,
            skip_python=skip_py,
            relaunch=relaunch,
        )
        creationflags = getattr(subprocess, "DETACHED_PROCESS", 0) | getattr(
            subprocess, "CREATE_NEW_PROCESS_GROUP", 0
        ) | getattr(subprocess, "CREATE_NO_WINDOW", 0)
        subprocess.Popen(
            [
                "powershell",
                "-NoProfile",
                "-ExecutionPolicy",
                "Bypass",
                "-WindowStyle",
                "Hidden",
                "-File",
                str(script),
            ],
            cwd=str(staging_parent),
            creationflags=creationflags,
            close_fds=True,
        )
        return script

    script = write_apply_script_unix(
        staging_parent / "apply_update.sh",
        launcher_pid=pid,
        staged_root=staged_root,
        target_root=root,
        version=version,
        skip_python=skip_py,
        relaunch=relaunch,
    )
    subprocess.Popen(
        ["bash", str(script)],
        cwd=str(staging_parent),
        stdout=subprocess.DEVNULL,
        stderr=subprocess.DEVNULL,
        start_new_session=True,
        close_fds=True,
    )
    return script


def consume_last_update_result(root: Path = ROOT) -> dict[str, Any] | None:
    """Read and clear `local/update_last_result.json`, and clean up old staging files."""
    res_path = root / "local" / "update_last_result.json"
    result: dict[str, Any] | None = None
    if res_path.is_file():
        try:
            data = json.loads(res_path.read_text(encoding="utf-8"))
            if isinstance(data, dict):
                result = data
        except Exception:
            result = None
        try:
            res_path.unlink(missing_ok=True)
        except OSError:
            pass
    staging = root / "local" / "update_staging"
    if result is not None and staging.is_dir():
        shutil.rmtree(staging, ignore_errors=True)
    return result


def format_size_mb(num_bytes: int) -> str:
    if num_bytes <= 0:
        return "未知大小"
    return f"{num_bytes / (1024 * 1024):.1f} MB"


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(description="Worlds of Ultima zh-TW update checker CLI")
    ap.add_argument("--current", default="v1.0.4", help="Current launcher version")
    ap.add_argument("--platform", default="", help="Override platform key (win64/macos-arm64/linux-x64)")
    ap.add_argument("--force", action="store_true", help="Bypass local cache and query GitHub live")
    args = ap.parse_args(argv)

    info = check_for_updates(
        args.current,
        platform_key=args.platform or None,
        force=args.force,
    )
    cand = info.get("candidate")
    printable = dict(info)
    printable["candidate"] = cand.to_dict() if isinstance(cand, ReleaseCandidate) else None
    print(json.dumps(printable, indent=2, ensure_ascii=False))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
