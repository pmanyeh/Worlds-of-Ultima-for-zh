"""Unit tests for the Worlds of Ultima Front-Page Launcher & Per-Game Settings."""

from __future__ import annotations

import hashlib
import json
import shutil
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path
from unittest import mock

from tools import wou_launcher as wl


class TestWouLauncherSettings(unittest.TestCase):
    def test_v2_per_game_roundtrip_independent(self) -> None:
        with tempfile.TemporaryDirectory() as td:
            user_p = Path(td) / "user_settings.json"
            local_p = Path(td) / "local.json"
            local_p.write_text(
                json.dumps(
                    {
                        "gog_se_dir": "C:/Games/SE",
                        "gog_md_dir": "C:/Games/MD",
                        "font_path": "C:/Fonts/test.ttf",
                    }
                ),
                encoding="utf-8",
            )

            cfg = wl.load_settings(user_cfg_path=user_p, local_cfg_path=local_p)
            self.assertEqual(cfg["se"]["game_dir"], "C:/Games/SE")
            self.assertEqual(cfg["md"]["game_dir"], "C:/Games/MD")
            self.assertTrue(cfg["se"]["u7_drag"])
            self.assertTrue(cfg["md"]["u7_autowalk"])

            # Mutate SE and MD independently
            cfg["se"]["u7_drag"] = False
            cfg["se"]["u7_autowalk"] = False
            cfg["se"]["scale"] = "3x"
            cfg["se"]["cheat_debug_keys"] = True
            cfg["md"]["u7_drag"] = True
            cfg["md"]["u7_dblclick"] = False
            cfg["md"]["title_font_path"] = "C:/Fonts/serif.ttf"
            cfg["md"]["backup_saves"] = True
            cfg["md"]["cheat_god_mode"] = True
            cfg["md"]["cheat_noclip"] = True

            wl.save_settings(cfg, user_cfg_path=user_p)
            reloaded = wl.load_settings(user_cfg_path=user_p, local_cfg_path=local_p)

            self.assertFalse(reloaded["se"]["u7_drag"])
            self.assertFalse(reloaded["se"]["u7_autowalk"])
            self.assertEqual(reloaded["se"]["scale"], "3x")
            self.assertTrue(reloaded["se"]["cheat_debug_keys"])
            self.assertFalse(reloaded["se"]["cheat_god_mode"])
            self.assertTrue(reloaded["md"]["u7_drag"])
            self.assertFalse(reloaded["md"]["u7_dblclick"])
            self.assertEqual(reloaded["md"]["title_font_path"], "C:/Fonts/serif.ttf")
            self.assertTrue(reloaded["md"]["backup_saves"])
            self.assertFalse(reloaded["md"]["cheat_debug_keys"])
            self.assertTrue(reloaded["md"]["cheat_god_mode"])
            self.assertTrue(reloaded["md"]["cheat_noclip"])

    def test_v1_flat_settings_backward_compat(self) -> None:
        with tempfile.TemporaryDirectory() as td:
            user_p = Path(td) / "user_settings.json"
            local_p = Path(td) / "local.json"
            user_p.write_text(
                json.dumps(
                    {
                        "scale": "2x",
                        "fullscreen": True,
                        "control_scheme": "classic",
                        "hud_labels": False,
                    }
                ),
                encoding="utf-8",
            )
            cfg = wl.load_settings(user_cfg_path=user_p, local_cfg_path=local_p)
            for gid in ("se", "md"):
                self.assertEqual(cfg[gid]["scale"], "2x")
                self.assertTrue(cfg[gid]["fullscreen"])
                self.assertEqual(cfg[gid]["control_scheme"], "classic")
                self.assertFalse(cfg[gid]["hud_labels"])

    def test_build_launch_command_flags(self) -> None:
        cfg = dict(wl.DEFAULT_GAME_SETTINGS)
        cfg["game_dir"] = "C:/GOG/MD"
        cfg["font_path"] = "C:/Fonts/huninn.ttf"
        cfg["title_font_path"] = "C:/Fonts/NotoSerifTC-VF.ttf"
        cfg["scale"] = "5x"
        cfg["fullscreen"] = True
        cfg["u7_drag"] = False
        cfg["u7_autowalk"] = True
        cfg["u7_dblclick"] = False
        cfg["hover_tooltip"] = False
        cfg["combat_hud"] = False
        cfg["context_menu"] = False
        cfg["quick_heal"] = False
        cfg["gamepad_enabled"] = False
        cfg["direct_game"] = True
        cfg["backup_saves"] = True
        cfg["music_device"] = "mt32"
        cfg["mt32_rom_dir"] = "C:/MT32 ROMs"
        cfg["midi_config"] = "1 delaysysex"
        cfg["cheat_debug_keys"] = True
        cfg["cheat_god_mode"] = True
        cfg["cheat_noclip"] = False

        cmd = wl.build_launch_command("md", cfg, platform="win32")
        joined = " ".join(cmd)
        self.assertIn("-Game md", joined)
        self.assertIn("-Scale 5x", joined)
        self.assertIn("-Fullscreen", joined)
        self.assertIn("-U7Drag:0", joined)
        self.assertIn("-U7AutoWalk:1", joined)
        self.assertIn("-U7DblClick:0", joined)
        self.assertIn("-HoverTooltip:0", joined)
        self.assertIn("-CombatHud:0", joined)
        self.assertIn("-ContextMenu:0", joined)
        self.assertIn("-QuickHeal:0", joined)
        self.assertIn("-GamepadEnabled:0", joined)
        self.assertIn("-CheatDebugKeys:1", joined)
        self.assertIn("-CheatGodMode:1", joined)
        self.assertIn("-CheatNoClip:0", joined)
        self.assertIn("-DirectGame", joined)
        self.assertIn("-BackupSaves", joined)
        self.assertIn("-MusicDevice mt32", joined)
        self.assertIn("-Mt32RomDir C:/MT32 ROMs", joined)
        self.assertIn("-MidiConfig 1 delaysysex", joined)
        self.assertIn("-TitleFontPath C:/Fonts/NotoSerifTC-VF.ttf", joined)

        # macOS / POSIX launch command parity
        mac_cmd = wl.build_launch_command("md", cfg, platform="darwin")
        mac_joined = " ".join(mac_cmd)
        self.assertEqual(mac_cmd[0], "bash")
        self.assertTrue(mac_cmd[1].endswith("play_wou_zhtw.sh"))
        self.assertIn("--game md", mac_joined)
        self.assertIn("--scale 5x", mac_joined)
        self.assertIn("--fullscreen", mac_joined)
        self.assertIn("--u7-drag 0", mac_joined)
        self.assertIn("--u7-autowalk 1", mac_joined)
        self.assertIn("--u7-dblclick 0", mac_joined)
        self.assertIn("--hover-tooltip 0", mac_joined)
        self.assertIn("--combat-hud 0", mac_joined)
        self.assertIn("--context-menu 0", mac_joined)
        self.assertIn("--quick-heal 0", mac_joined)
        self.assertIn("--gamepad-enabled 0", mac_joined)
        self.assertIn("--cheat-debug-keys 1", mac_joined)
        self.assertIn("--cheat-god-mode 1", mac_joined)
        self.assertIn("--cheat-noclip 0", mac_joined)
        self.assertIn("--direct-game", mac_joined)
        self.assertIn("--backup-saves", mac_joined)
        self.assertIn("--music-device mt32", mac_joined)
        self.assertIn("--mt32-rom-dir C:/MT32 ROMs", mac_joined)
        self.assertIn("--midi-config 1 delaysysex", mac_joined)
        self.assertIn("--title-font-path C:/Fonts/NotoSerifTC-VF.ttf", mac_joined)

    def test_backup_and_reset_savegame(self) -> None:
        with tempfile.TemporaryDirectory() as td:
            root = Path(td)
            gog_dir = root / "gog_md"
            gog_save = gog_dir / "MARTIAN" / "SAVEGAME"
            gog_save.mkdir(parents=True)
            (gog_save / "OBJLIST").write_bytes(b"FRESH_INITIAL_OBJLIST")

            work_dir = root / "play_md"
            cur_save = work_dir / "MARTIAN" / "SAVEGAME"
            cur_save.mkdir(parents=True)
            (cur_save / "OBJLIST").write_bytes(b"PLAYER_PROGRESS_SAVE")
            topics_p = work_dir / "discovered_topics.txt"
            topics_p.write_text("tools\t工具\n", encoding="utf-8")

            backup_dir, dst_save = wl.backup_and_reset_savegame("md", gog_dir, work_root=work_dir)
            self.assertIsNotNone(backup_dir)
            assert backup_dir is not None
            self.assertTrue((backup_dir / "SAVEGAME" / "OBJLIST").is_file())
            self.assertEqual((backup_dir / "SAVEGAME" / "OBJLIST").read_bytes(), b"PLAYER_PROGRESS_SAVE")
            self.assertEqual((backup_dir / "discovered_topics.txt").read_text(encoding="utf-8"), "tools\t工具\n")

            self.assertEqual((dst_save / "OBJLIST").read_bytes(), b"FRESH_INITIAL_OBJLIST")
            self.assertFalse(topics_p.exists())
            # GOG original must remain completely untouched
            self.assertEqual((gog_save / "OBJLIST").read_bytes(), b"FRESH_INITIAL_OBJLIST")

            # Also verify fallback to SAVEGAME_INIT when GOG path is offline/missing
            init_save = work_dir / "SAVEGAME_INIT"
            init_save.mkdir(parents=True)
            (init_save / "OBJLIST").write_bytes(b"INIT_FALLBACK_OBJLIST")
            (cur_save / "OBJLIST").write_bytes(b"SECOND_RUN_SAVE")
            b2, dst2 = wl.backup_and_reset_savegame("md", root / "offline_missing_gog", work_root=work_dir)
            self.assertIsNotNone(b2)
            self.assertEqual((dst2 / "OBJLIST").read_bytes(), b"INIT_FALLBACK_OBJLIST")

    def test_macos_app_game_dir_picks_matching_gog_bundle(self) -> None:
        # GOG macOS installs embed the DOS game under Contents/Resources/game/<SUBDIR>;
        # each game must resolve to its own bundle and ignore unrelated .app bundles.
        with tempfile.TemporaryDirectory() as td:
            apps = Path(td) / "Applications"
            se_game = apps / "Worlds of Ultima™  The Savage Empire.app" / "Contents" / "Resources" / "game"
            (se_game / "SAVAGE").mkdir(parents=True)
            (se_game / "SAVAGE" / "GAME.EXE").write_bytes(b"x")
            other = apps / "Ultima™ 8 Gold Edition.app" / "Contents" / "Resources" / "game" / "ULTIMA8"
            other.mkdir(parents=True)

            self.assertEqual(wl.macos_app_game_dir("se", (apps,)), str(se_game))
            self.assertEqual(wl.macos_app_game_dir("md", (apps,)), "")
            self.assertEqual(wl.macos_app_game_dir("se", (Path(td) / "missing",)), "")

            # Also verify case-insensitive matching inside .app bundle
            md_game = apps / "Martian Dreams.app" / "Contents" / "Resources" / "game"
            (md_game / "martian").mkdir(parents=True)
            (md_game / "martian" / "game.exe").write_bytes(b"y")
            self.assertEqual(wl.macos_app_game_dir("md", (apps,)), str(md_game))

    def test_macos_app_bundle_path_expansion_in_launch_command(self) -> None:
        for raw in ("/Applications/Savage Empire.app", "/Applications/Savage Empire.app/"):
            cfg = dict(wl.DEFAULT_GAME_SETTINGS)
            cfg["game_dir"] = raw
            cmd = wl.build_launch_command("se", cfg, platform="darwin")
            idx = cmd.index("--game-dir")
            self.assertEqual(
                Path(cmd[idx + 1]),
                Path("/Applications/Savage Empire.app") / "Contents" / "Resources" / "game",
            )

    def test_linux_launch_command_uses_posix_play_script(self) -> None:
        cfg = dict(wl.DEFAULT_GAME_SETTINGS)
        cfg["game_dir"] = "/home/user/GOG Games/The Savage Empire"
        cfg["scale"] = "4x"
        cfg["gamepad_enabled"] = True
        cmd = wl.build_launch_command("se", cfg, platform="linux")
        self.assertEqual(cmd[0], "bash")
        self.assertTrue(cmd[1].endswith("play_wou_zhtw.sh"))
        self.assertIn("--game", cmd)
        self.assertIn("--game-dir", cmd)
        self.assertEqual(cmd[cmd.index("--game-dir") + 1], "/home/user/GOG Games/The Savage Empire")

    def test_probe_game_dir_verifies_both_game_and_launch_exes(self) -> None:
        good_game = b"SYNTH_SE_GAME_EXE"
        good_launch = b"SYNTH_SE_SAVAGE_EXE"
        bad_bytes = b"MODIFIED_BINARY"
        good_game_sha = hashlib.sha256(good_game).hexdigest()
        good_launch_sha = hashlib.sha256(good_launch).hexdigest()

        with tempfile.TemporaryDirectory() as td:
            root = Path(td)
            gog_dir = root / "gog_se"
            sub = gog_dir / "SAVAGE"
            sub.mkdir(parents=True)
            work_root = root / "isolated_se"

            with mock.patch.dict(
                wl.GAME_META["se"],
                {"game_sha256": good_game_sha, "launch_sha256": good_launch_sha},
            ):
                # 1. Both match -> verified
                (sub / "GAME.EXE").write_bytes(good_game)
                (sub / "SAVAGE.EXE").write_bytes(good_launch)
                ready, msg, _ = wl.probe_game_dir("se", str(gog_dir), work_root=work_root)
                self.assertTrue(ready)
                self.assertIn("已驗證", msg)

                # 2. GAME.EXE matches, SAVAGE.EXE mismatches -> NOT verified
                (sub / "SAVAGE.EXE").write_bytes(bad_bytes)
                ready, msg, _ = wl.probe_game_dir("se", str(gog_dir), work_root=work_root)
                self.assertTrue(ready)
                self.assertIn("SAVAGE.EXE", msg)
                self.assertNotIn("已驗證", msg)

                # 3. GAME.EXE matches, SAVAGE.EXE missing -> NOT verified
                (sub / "SAVAGE.EXE").unlink()
                ready, msg, _ = wl.probe_game_dir("se", str(gog_dir), work_root=work_root)
                self.assertTrue(ready)
                self.assertIn("缺少 SAVAGE.EXE", msg)
                self.assertNotIn("已驗證", msg)

                # 4. SAVAGE.EXE matches, GAME.EXE mismatches -> NOT verified
                (sub / "SAVAGE.EXE").write_bytes(good_launch)
                (sub / "GAME.EXE").write_bytes(bad_bytes)
                ready, msg, _ = wl.probe_game_dir("se", str(gog_dir), work_root=work_root)
                self.assertTrue(ready)
                self.assertIn("GAME.EXE", msg)
                self.assertNotIn("已驗證", msg)

                # 5. Isolated work copy fallback also requires both EXEs to match
                wsub = work_root / "SAVAGE"
                wsub.mkdir(parents=True)
                (wsub / "GAME.EXE").write_bytes(good_game)
                (wsub / "SAVAGE.EXE").write_bytes(bad_bytes)
                ready, _msg, _ = wl.probe_game_dir("se", "", work_root=work_root)
                self.assertFalse(ready)

                (wsub / "SAVAGE.EXE").write_bytes(good_launch)
                ready, msg, _ = wl.probe_game_dir("se", "", work_root=work_root)
                self.assertTrue(ready)
                self.assertIn("已驗證", msg)

    @unittest.skipUnless(sys.platform == "win32", "PowerShell launcher test runs on Windows")
    def test_ps1_refreshes_stale_work_copy_and_preserves_savegame(self) -> None:
        good_game = b"SYNTH_GOG_SE_GAME_EXE"
        good_launch = b"SYNTH_GOG_SE_SAVAGE_EXE"
        stale_game = b"STALE_OLD_GAME_EXE"
        stale_launch = b"STALE_OLD_SAVAGE_EXE"
        good_game_sha = hashlib.sha256(good_game).hexdigest()
        good_launch_sha = hashlib.sha256(good_launch).hexdigest()

        orig_ps1 = (wl.ROOT / "scripts" / "play_wou_zhtw.ps1").read_text(encoding="utf-8")
        patched_ps1 = orig_ps1.replace(wl.GAME_META["se"]["game_sha256"], good_game_sha).replace(
            wl.GAME_META["se"]["launch_sha256"], good_launch_sha
        )

        with tempfile.TemporaryDirectory() as td:
            tmp_root = Path(td)
            scripts_dir = tmp_root / "scripts"
            scripts_dir.mkdir(parents=True)
            ps1_path = scripts_dir / "play_wou_zhtw.ps1"
            ps1_path.write_text(patched_ps1, encoding="utf-8")

            fake_font = tmp_root / "fake.ttf"
            fake_font.write_bytes(b"TTF")
            fake_dosbox = tmp_root / "fake_dosbox.cmd"
            fake_dosbox.write_text("@echo off\r\nexit /b 0\r\n", encoding="ascii")

            gog_dir = tmp_root / "gog_se"
            gog_sub = gog_dir / "SAVAGE"
            (gog_sub / "SAVEGAME").mkdir(parents=True)
            (gog_sub / "GAME.EXE").write_bytes(good_game)
            (gog_sub / "SAVAGE.EXE").write_bytes(good_launch)
            (gog_sub / "DATA.BIN").write_bytes(b"FRESH_GOG_DATA")
            (gog_sub / "SAVEGAME" / "OBJLIST").write_bytes(b"INITIAL_GOG_SAVE")

            # Case 1 (Issue #2): stale isolated work copy with mismatched SAVAGE.EXE & GAME.EXE
            work_dir = tmp_root / "work_stale"
            work_sub = work_dir / "SAVAGE"
            (work_sub / "SAVEGAME").mkdir(parents=True)
            (work_sub / "GAME.EXE").write_bytes(stale_game)
            (work_sub / "SAVAGE.EXE").write_bytes(stale_launch)
            (work_sub / "DATA.BIN").write_bytes(b"STALE_DATA")
            (work_sub / "SAVEGAME" / "OBJLIST").write_bytes(b"PLAYER_SAVE_MUST_SURVIVE")

            proc = subprocess.run(
                [
                    "powershell",
                    "-NoProfile",
                    "-ExecutionPolicy",
                    "Bypass",
                    "-File",
                    str(ps1_path),
                    "-Game",
                    "se",
                    "-Mode",
                    "zh",
                    "-GameDir",
                    str(gog_dir),
                    "-FontPath",
                    str(fake_font),
                    "-DosboxExe",
                    str(fake_dosbox),
                    "-WorkDir",
                    str(work_dir),
                ],
                capture_output=True,
                text=True,
            )
            self.assertEqual(proc.returncode, 0, msg=proc.stdout + proc.stderr)
            self.assertIn("[SYNC]", proc.stdout)
            self.assertEqual((work_sub / "SAVAGE.EXE").read_bytes(), good_launch)
            self.assertEqual((work_sub / "GAME.EXE").read_bytes(), good_game)
            self.assertEqual((work_sub / "DATA.BIN").read_bytes(), b"FRESH_GOG_DATA")
            self.assertEqual((work_sub / "SAVEGAME" / "OBJLIST").read_bytes(), b"PLAYER_SAVE_MUST_SURVIVE")
            self.assertFalse((work_sub / "SAVAGE").exists())

            # Case 2: pre-existing SAVAGE/SAVEGAME without EXEs must NOT create nested SAVAGE/SAVAGE
            work_pre = tmp_root / "work_preexisting_save"
            work_pre_sub = work_pre / "SAVAGE"
            (work_pre_sub / "SAVEGAME").mkdir(parents=True)
            (work_pre_sub / "SAVEGAME" / "OBJLIST").write_bytes(b"PRE_SAVE")

            proc2 = subprocess.run(
                [
                    "powershell",
                    "-NoProfile",
                    "-ExecutionPolicy",
                    "Bypass",
                    "-File",
                    str(ps1_path),
                    "-Game",
                    "se",
                    "-Mode",
                    "zh",
                    "-GameDir",
                    str(gog_dir),
                    "-FontPath",
                    str(fake_font),
                    "-DosboxExe",
                    str(fake_dosbox),
                    "-WorkDir",
                    str(work_pre),
                ],
                capture_output=True,
                text=True,
            )
            self.assertEqual(proc2.returncode, 0, msg=proc2.stdout + proc2.stderr)
            self.assertEqual((work_pre_sub / "GAME.EXE").read_bytes(), good_game)
            self.assertEqual((work_pre_sub / "SAVAGE.EXE").read_bytes(), good_launch)
            self.assertEqual((work_pre_sub / "SAVEGAME" / "OBJLIST").read_bytes(), b"PRE_SAVE")
            self.assertFalse((work_pre_sub / "SAVAGE").exists())

            # Case 3: SAVAGE.EXE valid, GAME.EXE mismatched, and no valid GOG dir -> must REJECT (code 6) with Path
            work_half = tmp_root / "work_half_bad"
            work_half_sub = work_half / "SAVAGE"
            work_half_sub.mkdir(parents=True)
            (work_half_sub / "SAVAGE.EXE").write_bytes(good_launch)
            (work_half_sub / "GAME.EXE").write_bytes(stale_game)

            proc3 = subprocess.run(
                [
                    "powershell",
                    "-NoProfile",
                    "-ExecutionPolicy",
                    "Bypass",
                    "-File",
                    str(ps1_path),
                    "-Game",
                    "se",
                    "-Mode",
                    "zh",
                    "-GameDir",
                    str(tmp_root / "missing_gog"),
                    "-FontPath",
                    str(fake_font),
                    "-DosboxExe",
                    str(fake_dosbox),
                    "-WorkDir",
                    str(work_half),
                ],
                capture_output=True,
                text=True,
            )
            self.assertEqual(proc3.returncode, 6, msg=proc3.stdout + proc3.stderr)
            self.assertIn("GAME.EXE", proc3.stdout)
            self.assertIn("Path    :", proc3.stdout)
            self.assertIn(str(work_half_sub / "GAME.EXE"), proc3.stdout)

    @unittest.skipUnless(sys.platform != "win32" and shutil.which("bash"), "POSIX bash launcher test runs on Unix")
    def test_sh_refreshes_stale_work_copy_and_preserves_savegame(self) -> None:
        good_game = b"SYNTH_GOG_SE_GAME_EXE"
        good_launch = b"SYNTH_GOG_SE_SAVAGE_EXE"
        stale_game = b"STALE_OLD_GAME_EXE"
        stale_launch = b"STALE_OLD_SAVAGE_EXE"
        good_game_sha = hashlib.sha256(good_game).hexdigest()
        good_launch_sha = hashlib.sha256(good_launch).hexdigest()

        orig_sh = (wl.ROOT / "scripts" / "play_wou_zhtw.sh").read_text(encoding="utf-8")
        patched_sh = orig_sh.replace(wl.GAME_META["se"]["game_sha256"], good_game_sha).replace(
            wl.GAME_META["se"]["launch_sha256"], good_launch_sha
        )

        with tempfile.TemporaryDirectory() as td:
            tmp_root = Path(td)
            scripts_dir = tmp_root / "scripts"
            scripts_dir.mkdir(parents=True)
            sh_path = scripts_dir / "play_wou_zhtw.sh"
            sh_path.write_text(patched_sh, encoding="utf-8", newline="\n")

            fake_font = tmp_root / "fake.ttf"
            fake_font.write_bytes(b"TTF")
            fake_dosbox = tmp_root / "fake_dosbox.sh"
            fake_dosbox.write_text("#!/usr/bin/env bash\nexit 0\n", encoding="utf-8", newline="\n")
            fake_dosbox.chmod(0o755)

            gog_dir = tmp_root / "gog_se"
            gog_sub = gog_dir / "SAVAGE"
            (gog_sub / "SAVEGAME").mkdir(parents=True)
            (gog_sub / "GAME.EXE").write_bytes(good_game)
            (gog_sub / "SAVAGE.EXE").write_bytes(good_launch)
            (gog_sub / "DATA.BIN").write_bytes(b"FRESH_GOG_DATA")
            (gog_sub / "SAVEGAME" / "OBJLIST").write_bytes(b"INITIAL_GOG_SAVE")

            work_dir = tmp_root / "work_stale"
            work_sub = work_dir / "SAVAGE"
            (work_sub / "SAVEGAME").mkdir(parents=True)
            (work_sub / "GAME.EXE").write_bytes(stale_game)
            (work_sub / "SAVAGE.EXE").write_bytes(stale_launch)
            (work_sub / "SAVEGAME" / "OBJLIST").write_bytes(b"PLAYER_SAVE_MUST_SURVIVE")

            proc = subprocess.run(
                [
                    "bash",
                    str(sh_path),
                    "--game",
                    "se",
                    "--mode",
                    "zh",
                    "--game-dir",
                    str(gog_dir),
                    "--font-path",
                    str(fake_font),
                    "--dosbox-exe",
                    str(fake_dosbox),
                    "--work-dir",
                    str(work_dir),
                ],
                capture_output=True,
                text=True,
            )
            self.assertEqual(proc.returncode, 0, msg=proc.stdout + proc.stderr)
            self.assertIn("[SYNC]", proc.stdout)
            self.assertEqual((work_sub / "SAVAGE.EXE").read_bytes(), good_launch)
            self.assertEqual((work_sub / "GAME.EXE").read_bytes(), good_game)
            self.assertEqual((work_sub / "DATA.BIN").read_bytes(), b"FRESH_GOG_DATA")
            self.assertEqual((work_sub / "SAVEGAME" / "OBJLIST").read_bytes(), b"PLAYER_SAVE_MUST_SURVIVE")

            # Half-bad (SAVAGE.EXE ok, GAME.EXE stale) without valid GOG dir must reject with exit 6
            work_half = tmp_root / "work_half_bad"
            work_half_sub = work_half / "SAVAGE"
            work_half_sub.mkdir(parents=True)
            (work_half_sub / "SAVAGE.EXE").write_bytes(good_launch)
            (work_half_sub / "GAME.EXE").write_bytes(stale_game)

            proc2 = subprocess.run(
                [
                    "bash",
                    str(sh_path),
                    "--game",
                    "se",
                    "--mode",
                    "zh",
                    "--game-dir",
                    str(tmp_root / "missing_gog"),
                    "--font-path",
                    str(fake_font),
                    "--dosbox-exe",
                    str(fake_dosbox),
                    "--work-dir",
                    str(work_half),
                ],
                capture_output=True,
                text=True,
            )
            self.assertEqual(proc2.returncode, 6, msg=proc2.stdout + proc2.stderr)
            self.assertIn("GAME.EXE", proc2.stderr)
            self.assertIn("Path    :", proc2.stderr)

    def test_probe_mt32_rom_dir_and_override_conf(self) -> None:
        with tempfile.TemporaryDirectory() as td:
            root = Path(td)
            ok, msg = wl.probe_mt32_rom_dir("")
            self.assertFalse(ok)
            self.assertIn("尚未指定", msg)

            rom_dir = root / "MT32 ROM"
            rom_dir.mkdir()
            (rom_dir / "mt32_control.rom").write_bytes(b"CTRL")
            ok, _ = wl.probe_mt32_rom_dir(str(rom_dir))
            self.assertFalse(ok)

            (rom_dir / "MT32_PCM.ROM").write_bytes(b"PCM")
            ok, msg = wl.probe_mt32_rom_dir(str(rom_dir))
            self.assertTrue(ok)
            self.assertIn("MT-32", msg)

            (rom_dir / "CM32L_CONTROL.ROM").write_bytes(b"CCTRL")
            (rom_dir / "cm32l_pcm.rom").write_bytes(b"CPCM")
            ok, msg = wl.probe_mt32_rom_dir(str(rom_dir))
            self.assertTrue(ok)
            self.assertIn("CM-32L", msg)

            # ensure_user_override_conf creates template once and never overwrites user edits
            wdir = root / "play_se"
            conf = wl.ensure_user_override_conf("se", work_root=wdir)
            self.assertTrue(conf.is_file())
            self.assertIn("user_override.conf", conf.name)
            conf.write_text("[midi]\nmididevice=mt32\n", encoding="utf-8")
            conf2 = wl.ensure_user_override_conf("se", work_root=wdir)
            self.assertEqual(conf2.read_text(encoding="utf-8"), "[midi]\nmididevice=mt32\n")

            # Summary badge reflects MT-32 selection
            cfg = dict(wl.DEFAULT_GAME_SETTINGS)
            self.assertNotIn("MT-32", wl.summarize_game_cfg(cfg))
            cfg["music_device"] = "mt32"
            self.assertIn("MT-32", wl.summarize_game_cfg(cfg))

    @unittest.skipUnless(sys.platform == "win32", "PowerShell MT-32 launcher test runs on Windows")
    def test_ps1_mt32_config_and_user_override_conf(self) -> None:
        good_game = b"SYNTH_GOG_SE_GAME_EXE_MT32"
        good_launch = b"SYNTH_GOG_SE_SAVAGE_EXE_MT32"
        good_game_sha = hashlib.sha256(good_game).hexdigest()
        good_launch_sha = hashlib.sha256(good_launch).hexdigest()

        orig_ps1 = (wl.ROOT / "scripts" / "play_wou_zhtw.ps1").read_text(encoding="utf-8")
        patched_ps1 = orig_ps1.replace(wl.GAME_META["se"]["game_sha256"], good_game_sha).replace(
            wl.GAME_META["se"]["launch_sha256"], good_launch_sha
        )

        with tempfile.TemporaryDirectory() as td:
            tmp_root = Path(td)
            scripts_dir = tmp_root / "scripts"
            scripts_dir.mkdir(parents=True)
            ps1_path = scripts_dir / "play_wou_zhtw.ps1"
            ps1_path.write_text(patched_ps1, encoding="utf-8")

            fake_font = tmp_root / "fake.ttf"
            fake_font.write_bytes(b"TTF")
            args_log = tmp_root / "dosbox_args.txt"
            fake_dosbox = tmp_root / "fake_dosbox.cmd"
            fake_dosbox.write_text(f"@echo off\r\necho %* > \"{args_log}\"\r\nexit /b 0\r\n", encoding="ascii")

            gog_dir = tmp_root / "gog_se"
            gog_sub = gog_dir / "SAVAGE"
            (gog_sub / "SAVEGAME").mkdir(parents=True)
            (gog_sub / "GAME.EXE").write_bytes(good_game)
            (gog_sub / "SAVAGE.EXE").write_bytes(good_launch)
            (gog_sub / "CONFIG.SE").write_bytes(b"v m a388 \r\n")

            rom_dir = tmp_root / "My MT32 ROMs"
            rom_dir.mkdir()
            (rom_dir / "MT32_CONTROL.ROM").write_bytes(b"CTRL")
            (rom_dir / "MT32_PCM.ROM").write_bytes(b"PCM")

            work_dir = tmp_root / "work_se"
            work_dir.mkdir(parents=True)
            override_conf = work_dir / "user_override.conf"
            override_conf.write_text("[mixer]\nrate=48000\n", encoding="utf-8")

            proc = subprocess.run(
                [
                    "powershell",
                    "-NoProfile",
                    "-ExecutionPolicy",
                    "Bypass",
                    "-File",
                    str(ps1_path),
                    "-Game",
                    "se",
                    "-Mode",
                    "zh",
                    "-MusicDevice",
                    "mt32",
                    "-Mt32RomDir",
                    str(rom_dir),
                    "-GameDir",
                    str(gog_dir),
                    "-FontPath",
                    str(fake_font),
                    "-DosboxExe",
                    str(fake_dosbox),
                    "-WorkDir",
                    str(work_dir),
                ],
                capture_output=True,
                text=True,
            )
            self.assertEqual(proc.returncode, 0, msg=proc.stdout + proc.stderr)

            conf_bytes = (work_dir / "play_se_zh_4x.conf").read_bytes()
            self.assertFalse(conf_bytes.startswith(b"\xef\xbb\xbf"), "Generated .conf must not have UTF-8 BOM")
            conf_text = conf_bytes.decode("utf-8")
            self.assertIn("mpu401=intelligent", conf_text)
            self.assertIn("int33 hide host cursor when polling=true", conf_text)
            self.assertIn("mididevice=mt32", conf_text)
            self.assertIn(f"mt32.romdir={rom_dir}", conf_text)
            self.assertIn("mt32.thread=true", conf_text)
            self.assertIn("user_override.conf", conf_text)

            # Isolated CONFIG.SE switched to Roland; GOG original untouched!
            self.assertEqual((work_dir / "SAVAGE" / "CONFIG.SE").read_bytes(), b"v m r330 \r\n")
            self.assertEqual((gog_sub / "CONFIG.SE").read_bytes(), b"v m a388 \r\n")

            # Both base .conf and user_override.conf passed to DOSBox-X, and override preserved
            logged = args_log.read_text(encoding="utf-8")
            self.assertIn("play_se_zh_4x.conf", logged)
            self.assertIn("user_override.conf", logged)
            self.assertEqual(override_conf.read_text(encoding="utf-8"), "[mixer]\nrate=48000\n")

            # Switching back to AdLib restores isolated CONFIG.SE to AdLib
            proc2 = subprocess.run(
                [
                    "powershell",
                    "-NoProfile",
                    "-ExecutionPolicy",
                    "Bypass",
                    "-File",
                    str(ps1_path),
                    "-Game",
                    "se",
                    "-Mode",
                    "zh",
                    "-MusicDevice",
                    "adlib",
                    "-GameDir",
                    str(gog_dir),
                    "-FontPath",
                    str(fake_font),
                    "-DosboxExe",
                    str(fake_dosbox),
                    "-WorkDir",
                    str(work_dir),
                ],
                capture_output=True,
                text=True,
            )
            self.assertEqual(proc2.returncode, 0, msg=proc2.stdout + proc2.stderr)
            self.assertEqual((work_dir / "SAVAGE" / "CONFIG.SE").read_bytes(), b"v m a388 \r\n")


if __name__ == "__main__":
    unittest.main()
