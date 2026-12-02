"""Unit tests for the Worlds of Ultima Front-Page Launcher & Per-Game Settings."""

from __future__ import annotations

import json
import tempfile
import unittest
from pathlib import Path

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


if __name__ == "__main__":
    unittest.main()
