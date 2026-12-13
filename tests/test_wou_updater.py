"""Unit and end-to-end tests for tools/wou_updater.py and launcher update integration."""

from __future__ import annotations

import hashlib
import json
import shutil
import subprocess
import sys
import tempfile
import unittest
import zipfile
from pathlib import Path
from unittest import mock

from tools import wou_launcher as wl
from tools import wou_updater as wu


def _sample_releases_payload() -> list[dict]:
    return [
        {
            "tag_name": "v9.9.9-draft",
            "name": "Draft Release",
            "draft": True,
            "html_url": "https://example.invalid/draft",
            "body": "Should be ignored",
            "published_at": "2026-12-13T00:00:00Z",
            "assets": [
                {
                    "name": "Worlds-of-Ultima-zhTW-v9.9.9-win64.zip",
                    "browser_download_url": "https://example.invalid/draft.zip",
                    "size": 1234,
                }
            ],
        },
        {
            "tag_name": "v1.0.0-beta.1",
            "name": "Unified Release",
            "draft": False,
            "html_url": "https://github.com/pmanyeh/Worlds-of-Ultima-for-zh/releases/tag/v1.0.0-beta.1",
            "body": "Release notes for v1.0.4",
            "published_at": "2026-12-13T12:00:00Z",
            "assets": [
                {
                    "name": "Worlds-of-Ultima-zhTW-v1.0.3-win64.zip",
                    "browser_download_url": "https://example.invalid/v1.0.3-win64.zip",
                    "size": 28000000,
                },
                {
                    "name": "Worlds-of-Ultima-zhTW-v1.0.4-win64.zip",
                    "browser_download_url": "https://example.invalid/v1.0.4-win64.zip",
                    "size": 28500000,
                },
                {
                    "name": "Worlds-of-Ultima-zhTW-v1.0.4-win64.zip.sha256",
                    "browser_download_url": "https://example.invalid/v1.0.4-win64.zip.sha256",
                    "size": 106,
                },
                {
                    "name": "Worlds-of-Ultima-zhTW-v1.0.4-macos-arm64.zip",
                    "browser_download_url": "https://example.invalid/v1.0.4-macos-arm64.zip",
                    "size": 39200000,
                },
                {
                    "name": "Worlds-of-Ultima-zhTW-v1.0.4-linux-x64.tar.gz",
                    "browser_download_url": "https://example.invalid/v1.0.4-linux-x64.tar.gz",
                    "size": 50700000,
                },
            ],
        },
    ]


class TestWouUpdater(unittest.TestCase):
    def test_semver_comparison(self) -> None:
        self.assertTrue(wu.is_newer_version("v1.0.4", "v1.0.3"))
        self.assertTrue(wu.is_newer_version("v1.0.10", "v1.0.9"))
        self.assertTrue(wu.is_newer_version("v1.0.0", "v1.0.0-beta.1"))
        self.assertTrue(wu.is_newer_version("v1.0.0-beta.2", "v1.0.0-beta.1"))
        self.assertFalse(wu.is_newer_version("v1.0.4", "v1.0.4"))
        self.assertFalse(wu.is_newer_version("v1.0.3", "v1.0.4"))

    def test_select_latest_asset_across_unified_and_separate_releases(self) -> None:
        rels = _sample_releases_payload()
        win = wu.select_latest_release_asset(rels, "win64")
        self.assertIsNotNone(win)
        assert win is not None
        self.assertEqual(win.version, "v1.0.4")
        self.assertEqual(win.asset_name, "Worlds-of-Ultima-zhTW-v1.0.4-win64.zip")
        self.assertTrue(win.sha256_url.endswith(".sha256"))

        mac = wu.select_latest_release_asset(rels, "macos-arm64")
        self.assertIsNotNone(mac)
        assert mac is not None
        self.assertEqual(mac.version, "v1.0.4")

        lin = wu.select_latest_release_asset(rels, "linux-x64")
        self.assertIsNotNone(lin)
        assert lin is not None
        self.assertEqual(lin.asset_name, "Worlds-of-Ultima-zhTW-v1.0.4-linux-x64.tar.gz")

        # Separate per-version release tag supersedes unified release
        rels.append(
            {
                "tag_name": "v1.1.0",
                "name": "v1.1.0",
                "draft": False,
                "html_url": "https://example.invalid/v1.1.0",
                "body": "New tag release",
                "published_at": "2027-01-01T00:00:00Z",
                "assets": [
                    {
                        "name": "Worlds-of-Ultima-zhTW-v1.1.0-win64.zip",
                        "browser_download_url": "https://example.invalid/v1.1.0-win64.zip",
                        "size": 29000000,
                    }
                ],
            }
        )
        win2 = wu.select_latest_release_asset(rels, "win64")
        self.assertIsNotNone(win2)
        assert win2 is not None
        self.assertEqual(win2.version, "v1.1.0")
        self.assertEqual(win2.tag_name, "v1.1.0")

    def test_check_for_updates_uses_ttl_cache_unless_forced(self) -> None:
        raw = json.dumps(_sample_releases_payload()).encode("utf-8")
        calls = {"n": 0}

        def _fetch(_url: str) -> bytes:
            calls["n"] += 1
            return raw

        with tempfile.TemporaryDirectory() as td:
            cpath = Path(td) / "update_cache.json"
            r1 = wu.check_for_updates(
                "v1.0.3",
                platform_key="win64",
                force=False,
                cache_path=cpath,
                fetcher=_fetch,
            )
            self.assertTrue(r1["update_available"])
            self.assertFalse(r1["from_cache"])
            self.assertEqual(calls["n"], 1)

            r2 = wu.check_for_updates(
                "v1.0.3",
                platform_key="win64",
                force=False,
                cache_path=cpath,
                fetcher=_fetch,
            )
            self.assertTrue(r2["update_available"])
            self.assertTrue(r2["from_cache"])
            self.assertEqual(calls["n"], 1)

            r3 = wu.check_for_updates(
                "v1.0.4",
                platform_key="win64",
                force=True,
                cache_path=cpath,
                fetcher=_fetch,
            )
            self.assertFalse(r3["update_available"])
            self.assertFalse(r3["from_cache"])
            self.assertEqual(calls["n"], 2)

    def test_can_self_update_blocks_git_repo_and_allows_clean_dir(self) -> None:
        with tempfile.TemporaryDirectory() as td:
            root = Path(td)
            ok, _ = wu.can_self_update(root)
            self.assertTrue(ok)

            (root / ".git").mkdir()
            ok2, msg2 = wu.can_self_update(root)
            self.assertFalse(ok2)
            self.assertIn(".git", msg2)

    def test_download_and_stage_verifies_sha256_and_rejects_tamper(self) -> None:
        with tempfile.TemporaryDirectory() as td:
            root = Path(td) / "install"
            root.mkdir()
            zip_path = Path(td) / "Worlds-of-Ultima-zhTW-v1.0.4-win64.zip"

            pkg_prefix = "Worlds-of-Ultima-zhTW-v1.0.4-win64"
            files = {
                "tools/wou_launcher.py": b"# v1.0.4 launcher\n",
                "translations/se/wou_zhtw.woupack": b"SE_PACK_V104",
                "translations/md/wou_zhtw.woupack": b"MD_PACK_V104",
            }
            sums_lines = [f"{hashlib.sha256(b).hexdigest()}  {rel}" for rel, b in files.items()]
            with zipfile.ZipFile(zip_path, "w") as zf:
                for rel, data in files.items():
                    zf.writestr(f"{pkg_prefix}/{rel}", data)
                zf.writestr(f"{pkg_prefix}/SHA256SUMS.txt", "\n".join(sums_lines) + "\n")

            good_sha = wu.sha256_file(zip_path)
            cand = wu.ReleaseCandidate(
                version="v1.0.4",
                platform="win64",
                tag_name="v1.0.0-beta.1",
                release_name="Test",
                release_url="https://example.invalid",
                release_notes="",
                published_at="",
                asset_name=zip_path.name,
                asset_url="https://example.invalid/pkg.zip",
                asset_size=zip_path.stat().st_size,
                sha256_url="https://example.invalid/pkg.zip.sha256",
            )

            def _fake_download(_url: str, dest: Path, **_kw) -> Path:
                shutil.copy2(zip_path, dest)
                return dest

            # 1. Valid SHA-256 passes
            with mock.patch.object(wu, "http_get_bytes", return_value=f"{good_sha}  {zip_path.name}\n".encode()), \
                 mock.patch.object(wu, "download_file", side_effect=_fake_download):
                staged = wu.download_and_stage_update(cand, root=root)
                self.assertEqual((staged / "tools" / "wou_launcher.py").read_bytes(), b"# v1.0.4 launcher\n")

            # 2. Mismatched SHA-256 raises ValueError
            bad_sha = "0" * 64
            with mock.patch.object(wu, "http_get_bytes", return_value=f"{bad_sha}  {zip_path.name}\n".encode()), \
                 mock.patch.object(wu, "download_file", side_effect=_fake_download):
                with self.assertRaises(ValueError):
                    wu.download_and_stage_update(cand, root=root)

    def test_safe_extract_zip_blocks_path_traversal(self) -> None:
        with tempfile.TemporaryDirectory() as td:
            zp = Path(td) / "evil.zip"
            with zipfile.ZipFile(zp, "w") as zf:
                zf.writestr("../escape.txt", b"evil")
            with self.assertRaises(ValueError):
                wu._safe_extract_zip(zp, Path(td) / "out")

    def test_auto_check_updates_setting_persists(self) -> None:
        with tempfile.TemporaryDirectory() as td:
            user_p = Path(td) / "user_settings.json"
            local_p = Path(td) / "local.json"
            self.assertTrue(wl.load_auto_check_updates(user_p))
            cfg = wl.load_settings(user_cfg_path=user_p, local_cfg_path=local_p)
            wl.save_settings(cfg, user_cfg_path=user_p, auto_check_updates=False)
            self.assertFalse(wl.load_auto_check_updates(user_p))
            # Saving per-game settings later preserves auto_check_updates=False
            wl.save_settings(cfg, user_cfg_path=user_p)
            self.assertFalse(wl.load_auto_check_updates(user_p))

    @unittest.skipUnless(sys.platform == "win32", "Windows PowerShell apply_update.ps1 test")
    def test_windows_apply_script_updates_files_and_preserves_user_data(self) -> None:
        with tempfile.TemporaryDirectory() as td:
            root = Path(td) / "install"
            staged = root / "local" / "update_staging" / "v1.0.4" / "extracted" / "pkg"
            (root / "tools").mkdir(parents=True)
            (root / "translations" / "se").mkdir(parents=True)
            (root / "python").mkdir(parents=True)
            (root / "fonts").mkdir(parents=True)
            (root / "config").mkdir(parents=True)
            (root / "local" / "play" / "se" / "SAVAGE" / "SAVEGAME").mkdir(parents=True)

            # Existing installation files + precious user data
            (root / "tools" / "wou_launcher.py").write_text("# v1.0.3", encoding="utf-8")
            (root / "translations" / "se" / "wou_zhtw.woupack").write_bytes(b"OLD_PACK")
            (root / "python" / "pythonw.exe").write_bytes(b"ORIG_PY")
            (root / "fonts" / "custom_user.ttf").write_bytes(b"USER_FONT")
            (root / "config" / "local.json").write_text('{"gog_se_dir":"C:/SE"}', encoding="utf-8")
            (root / "config" / "user_settings.json").write_text('{"schema_version":2}', encoding="utf-8")
            (root / "local" / "play" / "se" / "SAVAGE" / "SAVEGAME" / "OBJLIST").write_bytes(b"MY_SAVE")
            (root / "local" / "play" / "se" / "user_override.conf").write_text("[midi]\n", encoding="utf-8")

            # Staged v1.0.4 files (even including decoy protected files that MUST be skipped!)
            (staged / "tools").mkdir(parents=True)
            (staged / "translations" / "se").mkdir(parents=True)
            (staged / "python").mkdir(parents=True)
            (staged / "config").mkdir(parents=True)
            (staged / "local" / "play" / "se" / "SAVAGE" / "SAVEGAME").mkdir(parents=True)

            (staged / "tools" / "wou_launcher.py").write_text("# v1.0.4", encoding="utf-8")
            (staged / "tools" / "wou_updater.py").write_text("# new module", encoding="utf-8")
            (staged / "translations" / "se" / "wou_zhtw.woupack").write_bytes(b"NEW_PACK_104")
            (staged / "python" / "pythonw.exe").write_bytes(b"NEW_PY_SHOULD_SKIP")
            (staged / "config" / "user_settings.json").write_text("SHOULD_NOT_OVERWRITE", encoding="utf-8")
            (staged / "local" / "play" / "se" / "SAVAGE" / "SAVEGAME" / "OBJLIST").write_bytes(b"BAD_OVERWRITE")

            # Write matching python/ SHA256SUMS so should_skip_python_copy returns True
            py_sha = hashlib.sha256(b"ORIG_PY").hexdigest()
            (root / "SHA256SUMS.txt").write_text(f"{py_sha}  python/pythonw.exe\n", encoding="utf-8")
            (staged / "SHA256SUMS.txt").write_text(f"{py_sha}  python/pythonw.exe\n", encoding="utf-8")
            self.assertTrue(wu.should_skip_python_copy(root, staged))

            script = wu.write_apply_script_windows(
                root / "local" / "update_staging" / "apply_update.ps1",
                launcher_pid=0,
                staged_root=staged,
                target_root=root,
                version="v1.0.4",
                skip_python=True,
                relaunch=False,
            )
            proc = subprocess.run(
                [
                    "powershell",
                    "-NoProfile",
                    "-ExecutionPolicy",
                    "Bypass",
                    "-File",
                    str(script),
                ],
                capture_output=True,
                text=True,
                timeout=30,
            )
            self.assertEqual(proc.returncode, 0, msg=proc.stdout + proc.stderr)

            # Program files updated
            self.assertEqual((root / "tools" / "wou_launcher.py").read_text(encoding="utf-8"), "# v1.0.4")
            self.assertEqual((root / "tools" / "wou_updater.py").read_text(encoding="utf-8"), "# new module")
            self.assertEqual((root / "translations" / "se" / "wou_zhtw.woupack").read_bytes(), b"NEW_PACK_104")

            # Unchanged python/ skipped
            self.assertEqual((root / "python" / "pythonw.exe").read_bytes(), b"ORIG_PY")

            # User data strictly preserved
            self.assertEqual((root / "fonts" / "custom_user.ttf").read_bytes(), b"USER_FONT")
            self.assertEqual((root / "config" / "local.json").read_text(encoding="utf-8"), '{"gog_se_dir":"C:/SE"}')
            self.assertEqual((root / "config" / "user_settings.json").read_text(encoding="utf-8"), '{"schema_version":2}')
            self.assertEqual(
                (root / "local" / "play" / "se" / "SAVAGE" / "SAVEGAME" / "OBJLIST").read_bytes(),
                b"MY_SAVE",
            )
            self.assertEqual(
                (root / "local" / "play" / "se" / "user_override.conf").read_text(encoding="utf-8"),
                "[midi]\n",
            )

            # Result marker written and cleaned up by consume_last_update_result()
            res = wu.consume_last_update_result(root)
            self.assertIsNotNone(res)
            assert res is not None
            self.assertEqual(res["status"], "ok")
            self.assertEqual(res["version"], "v1.0.4")
            self.assertFalse((root / "local" / "update_staging").exists())
            self.assertIsNone(wu.consume_last_update_result(root))


if __name__ == "__main__":
    unittest.main()
