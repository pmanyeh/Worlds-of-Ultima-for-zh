"""Worlds of Ultima Traditional Chinese Front-Page Launcher & Per-Game Settings UI.

Inspired by the Ultima Underworld Traditional Chinese launcher front page:
  - Front page with side-by-side cards for The Savage Empire (SE) and Martian Dreams (MD)
  - Independent Settings page for each game (paths, TTF font with live preview, display,
    U7 mouse controls, drag, auto-walk, double-click, HUD labels, IME, save backup)
  - Persists settings to gitignored config/user_settings.json (schema v2, per-game)
  - Launches games via scripts/play_wou_zhtw.ps1 (0-byte modification to GOG originals)
"""

from __future__ import annotations

import copy
import datetime
import hashlib
import json
import os
import shutil
import subprocess
import sys
import threading
import webbrowser
from pathlib import Path
from typing import Any

try:
    from tools import wou_updater
except ImportError:
    import wou_updater  # type: ignore[no-redef]

ROOT = Path(__file__).resolve().parent.parent
LOCAL_CFG_PATH = ROOT / "config" / "local.json"
USER_CFG_PATH = ROOT / "config" / "user_settings.json"
PLAY_SCRIPT = ROOT / "scripts" / "play_wou_zhtw.ps1"
PLAY_SCRIPT_SH = ROOT / "scripts" / "play_wou_zhtw.sh"
README_PATH = ROOT / "README.md"

LAUNCHER_VERSION = "v1.0.4"
ISSUES_URL = "https://github.com/pmanyeh/Worlds-of-Ultima-for-zh/issues"

# Platform-aware UI font families (macOS PingFang TC / Menlo; Windows/Linux JhengHei / Consolas)
UI_FONT = "PingFang TC" if sys.platform == "darwin" else "Microsoft JhengHei UI"
MONO_FONT = "Menlo" if sys.platform == "darwin" else "Consolas"

# Palette matching Ultima Underworld zh-TW front page
BG = "#15110D"
PANEL = "#211B15"
PANEL_HOVER = "#2E261E"
INPUT_BG = "#1A1510"
GOLD = "#E2BE6A"
DIM_GOLD = "#6E5A3A"
TEXT = "#E8E0D0"
GREY = "#9A9184"
OK_GREEN = "#7CC47F"
WARN_AMBER = "#D08A6A"
BTN_BG = "#2A221A"
BTN_PRIMARY_BG = "#7A5B22"
BTN_PRIMARY_HOVER = "#96722E"

GAME_META: dict[str, dict[str, Any]] = {
    "se": {
        "id": "se",
        "name": "創世紀外傳：洪荒帝國",
        "subtitle": "Worlds of Ultima: The Savage Empire",
        "subdir": "SAVAGE",
        "game_exe": "GAME.EXE",
        "game_sha256": "19d1b76efdd14b70122d99b74243e37456602a34f8123644a37c2f0ef0ff2122",
        "launch_exe": "SAVAGE.EXE",
        "launch_sha256": "764e75a02eb904b5a954706e6fb02c61f29d7f248e8f6dfcc6cbce3be3d5a90e",
        "local_dir_key": "gog_se_dir",
        "default_gog": r"C:\GOG Games\The Savage Empire",
        "badge_color": "#5C4324",
        "accent_color": "#C99642",
        "tagline": "失落伊歐登山谷 · 十一原始部族 · 恐龍與科特爾古文明",
        "preview_sample": "印坦亞說：「聖者，歡迎來到伊歐登山谷！團結各部族對抗蟻人吧。」",
        "hud_desc": "左下角 9 個石雕指令圖示底緣加上高解析繁中微標籤與快捷鍵提示",
        "has_title_font": False,
        "cheat_notes": (
            "原版官方密技（開啟上方開關後即可直接於遊戲內使用）：\n"
            "• 找同伴「特里奧洛（Triolo）」對話鍵入英文 cheat → 點選紅字領任務物品，或點「其他」／鍵入英文 Other 開啟秘密作弊選單（生出任意物品／修改旗標）\n"
            "• Alt+213 顯示時間座標＋俯瞰大範圍地圖　• Alt+214 任意座標傳送　• Alt+215 時間快轉 1 小時\n"
            "• Alt+222 切換穿牆模式　• Alt+224 傳送至指定 NPC 身旁　• Alt+242 檢視／修改對話旗標"
        ),
    },
    "md": {
        "id": "md",
        "name": "創世紀外傳 2：火星之旅",
        "subtitle": "Worlds of Ultima: Martian Dreams",
        "subdir": "MARTIAN",
        "game_exe": "GAME.EXE",
        "game_sha256": "c96758de1fb64ed223ca818762c82039d9420adca1a9d6a06a95ee9c515df8f3",
        "launch_exe": "MARTIAN.EXE",
        "launch_sha256": "15e781a05d2db61cfc72e6ae5c8d84e16767efd6c0300b2bded69d444828c38c",
        "local_dir_key": "gog_md_dir",
        "default_gog": r"C:\GOG Games\Martian Dreams",
        "badge_color": "#4F271E",
        "accent_color": "#C96A42",
        "tagline": "1893 維多利亞蒸汽龐克 · 火星運河 · 歷史名流與夢境",
        "preview_sample": "奈莉·布萊說：「聖者，特斯拉與佛洛伊德都在運河彼端等著我們！」",
        "hud_desc": "左下角 8 支黃銅拉桿直式英文無縫替換為高解析直式繁體中文與提示",
        "has_title_font": True,
        "cheat_notes": (
            "原版官方密技（開啟上方開關後即可直接於遊戲內按 Alt + 數字鍵盤使用）：\n"
            "• Alt+213 顯示時間座標＋俯瞰大範圍地圖　• Alt+214 任意座標傳送　• Alt+215 時間快轉 1 小時\n"
            "• Alt+222 切換穿牆模式　• Alt+223 傳送至指定 NPC 身旁　• Alt+242 檢視／修改對話旗標\n"
            "• Alt+243 遠端與任意 NPC 交談　• Alt+250 直接生出任意物品　• Alt+251 全隊體力瞬間補滿"
        ),
    },
}

DEFAULT_GAME_SETTINGS: dict[str, Any] = {
    "game_dir": "",
    "font_path": "",
    "title_font_path": "",
    "mode": "zh",
    "scale": "4x",
    "window_width": 0,
    "window_height": 0,
    "fullscreen": False,
    "hud_labels": True,
    "disable_ime_on_start": True,
    "music_device": "adlib",
    "mt32_rom_dir": "",
    "midi_config": "",
    "control_scheme": "u7",
    "u7_drag": True,
    "u7_autowalk": True,
    "u7_dblclick": True,
    "hover_tooltip": True,
    "combat_hud": True,
    "context_menu": True,
    "quick_heal": True,
    "gamepad_enabled": True,
    "direct_game": False,
    "backup_saves": False,
    "cheat_debug_keys": False,
    "cheat_god_mode": False,
    "cheat_noclip": False,
}


def load_json_file(path: Path) -> dict[str, Any]:
    if not path.exists():
        return {}
    try:
        data = json.loads(path.read_text(encoding="utf-8"))
        return data if isinstance(data, dict) else {}
    except Exception:
        return {}


def load_settings(
    user_cfg_path: Path = USER_CFG_PATH,
    local_cfg_path: Path = LOCAL_CFG_PATH,
) -> dict[str, dict[str, Any]]:
    """Load merged per-game settings (v2 schema, backward-compatible with flat v1 & local.json)."""
    user_raw = load_json_file(user_cfg_path)
    local_raw = load_json_file(local_cfg_path)

    games_out: dict[str, dict[str, Any]] = {}
    for gid in ("se", "md"):
        cfg = copy.deepcopy(DEFAULT_GAME_SETTINGS)
        if isinstance(user_raw.get("games"), dict):
            gblock = user_raw["games"].get(gid, {})
            if isinstance(gblock, dict):
                for k in cfg:
                    if k in gblock:
                        cfg[k] = gblock[k]
        else:
            # Backward-compatible flat v1 user_settings.json
            for k in cfg:
                if k in user_raw:
                    cfg[k] = user_raw[k]

        # Fill empty paths from config/local.json defaults for display convenience
        if not cfg["game_dir"]:
            lkey = GAME_META[gid]["local_dir_key"]
            if local_raw.get(lkey):
                cfg["game_dir"] = str(local_raw[lkey])
        if not cfg["font_path"]:
            if local_raw.get("font_path"):
                cfg["font_path"] = str(local_raw["font_path"])
            else:
                bundled = ROOT / "fonts" / "jf-openhuninn-2.1.ttf"
                if bundled.exists():
                    cfg["font_path"] = str(bundled)
        if not cfg["mt32_rom_dir"]:
            if local_raw.get("mt32_rom_dir"):
                cfg["mt32_rom_dir"] = str(local_raw["mt32_rom_dir"])
            else:
                default_rom = ROOT / "local" / "mt32-roms"
                if default_rom.is_dir() and probe_mt32_rom_dir(str(default_rom))[0]:
                    cfg["mt32_rom_dir"] = str(default_rom)

        if not GAME_META[gid]["has_title_font"]:
            cfg.pop("title_font_path", None)
        games_out[gid] = cfg
    return games_out


def load_auto_check_updates(user_cfg_path: Path = USER_CFG_PATH) -> bool:
    """Return whether background startup update checking is enabled (default: True)."""
    user_raw = load_json_file(user_cfg_path)
    if "auto_check_updates" in user_raw:
        return bool(user_raw["auto_check_updates"])
    return True


def save_settings(
    games_cfg: dict[str, dict[str, Any]],
    user_cfg_path: Path = USER_CFG_PATH,
    *,
    auto_check_updates: bool | None = None,
) -> None:
    """Persist per-game settings in v2 schema to config/user_settings.json."""
    if auto_check_updates is None:
        auto_check = load_auto_check_updates(user_cfg_path)
    else:
        auto_check = bool(auto_check_updates)
    payload = {
        "schema_version": 2,
        "auto_check_updates": auto_check,
        "games": {
            "se": copy.deepcopy(games_cfg["se"]),
            "md": copy.deepcopy(games_cfg["md"]),
        },
    }
    user_cfg_path.parent.mkdir(parents=True, exist_ok=True)
    user_cfg_path.write_text(
        json.dumps(payload, indent=2, ensure_ascii=False) + "\n",
        encoding="utf-8",
    )


def sha256_file(path: Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as f:
        for chunk in iter(lambda: f.read(65536), b""):
            h.update(chunk)
    return h.hexdigest().lower()


def _find_child_ci(parent: Path, name: str) -> Path | None:
    direct = parent / name
    if direct.exists():
        return direct
    low = parent / name.lower()
    if low.exists():
        return low
    if parent.is_dir():
        target = name.lower()
        try:
            for item in parent.iterdir():
                if item.name.lower() == target:
                    return item
        except OSError:
            pass
    return None


MACOS_APP_ROOTS = (Path("/Applications"), Path.home() / "Applications")


def _resolve_macos_app_dir(game_dir: str) -> str:
    """Expand a macOS .app bundle path (with optional trailing slash) to Contents/Resources/game."""
    cleaned = game_dir.rstrip("/\\")
    if cleaned.lower().endswith(".app"):
        return str(Path(cleaned) / "Contents" / "Resources" / "game")
    return game_dir


def macos_app_game_dir(gid: str, app_roots: tuple[Path, ...] = MACOS_APP_ROOTS) -> str:
    """macOS only: return the DOS game folder embedded in an installed GOG .app.

    GOG's macOS install (e.g. "Worlds of Ultima™  The Savage Empire.app") keeps the
    original files in Contents/Resources/game/<SUBDIR>/. Mirrors the auto-detection
    in scripts/play_wou_zhtw.sh so the GUI and the shell launcher agree.
    """
    meta = GAME_META[gid]
    for root in app_roots:
        try:
            apps = sorted(root.glob("*.app"))
        except OSError:
            continue
        for app in apps:
            game_root = app / "Contents" / "Resources" / "game"
            sub = _find_child_ci(game_root, meta["subdir"])
            if sub is not None and sub.is_dir():
                exe = _find_child_ci(sub, meta["game_exe"])
                if exe is not None and exe.is_file():
                    return str(game_root)
    return ""


def _check_subdir_hashes(sub: Path, meta: dict[str, Any]) -> tuple[bool, bool, bool, bool]:
    """Return (has_game, game_ok, has_launch, launch_ok) for a SAVAGE/ or MARTIAN/ dir."""
    game_exe = _find_child_ci(sub, meta["game_exe"])
    has_game = game_exe is not None and game_exe.is_file()
    game_ok = has_game and sha256_file(game_exe) == meta["game_sha256"]

    launch_exe = _find_child_ci(sub, meta["launch_exe"])
    has_launch = launch_exe is not None and launch_exe.is_file()
    launch_ok = has_launch and sha256_file(launch_exe) == meta["launch_sha256"]
    return has_game, game_ok, has_launch, launch_ok


def probe_game_dir(
    gid: str,
    game_dir: str,
    *,
    work_root: Path | None = None,
) -> tuple[bool, str, str]:
    """Validate a GOG game directory (or existing isolated play copy).

    Verifies BOTH GAME.EXE and SAVAGE.EXE/MARTIAN.EXE against the GOG SHA-256
    allowlist so the GUI status always agrees with the launch script guard.

    Returns (is_ready, status_text, resolved_path_display).
    """
    meta = GAME_META[gid]
    candidates: list[Path] = []
    if sys.platform == "darwin":
        if game_dir:
            game_dir = _resolve_macos_app_dir(game_dir)
        else:
            game_dir = macos_app_game_dir(gid)
    if game_dir:
        p = Path(game_dir)
        candidates.append(p)
        if p.name.upper() == meta["subdir"]:
            candidates.append(p.parent)

    for base in candidates:
        sub = _find_child_ci(base, meta["subdir"])
        if sub is not None and sub.is_dir():
            has_game, game_ok, has_launch, launch_ok = _check_subdir_hashes(sub, meta)
            if has_game:
                if game_ok and launch_ok:
                    return True, "GOG 原版已驗證（SHA-256 吻合）", str(base)
                if game_ok and not has_launch:
                    return True, f"已找到遊戲，但缺少 {meta['launch_exe']}（無法啟動標題選單）", str(base)
                if game_ok and not launch_ok:
                    return True, f"已找到遊戲，但 {meta['launch_exe']} 非 GOG 標準雜湊（中文模式將拒絕啟動）", str(base)
                if not game_ok and launch_ok:
                    return True, f"已找到遊戲，但 {meta['game_exe']} 非 GOG 標準雜湊（將回退英文）", str(base)
                return True, "已找到遊戲（非 GOG 標準雜湊，將回退英文）", str(base)

    # Check if an already-initialized isolated player copy exists under local/play/{gid}
    wdir = work_root if work_root is not None else (ROOT / "local" / "play" / gid)
    work_sub = _find_child_ci(wdir, meta["subdir"])
    if work_sub is not None and work_sub.is_dir():
        has_game, game_ok, _has_launch, launch_ok = _check_subdir_hashes(work_sub, meta)
        if has_game and game_ok and launch_ok:
            return True, "已就緒（本機隔離工作副本已驗證）", str(work_sub.parent)

    sep = "\\" if sys.platform == "win32" else "/"
    if game_dir:
        return False, f"找不到 {meta['subdir']}{sep}{meta['game_exe']}，請點「設定」重新指定", game_dir
    return False, "尚未設定遊戲資料夾：請點「設定」選擇 GOG 安裝目錄", ""


def probe_mt32_rom_dir(rom_dir: str) -> tuple[bool, str]:
    """Check whether a directory contains a valid MT-32 or CM-32L ROM pair."""
    raw = str(rom_dir or "").strip()
    if not raw:
        return False, "尚未指定 MT-32 ROM 資料夾（需含 MT32_CONTROL.ROM＋MT32_PCM.ROM 或 CM32L_*）"
    p = Path(raw)
    if not p.is_dir():
        return False, f"找不到資料夾：{raw}"

    def _has_pair(ctrl: str, pcm: str) -> bool:
        c = _find_child_ci(p, ctrl)
        m = _find_child_ci(p, pcm)
        return c is not None and c.is_file() and m is not None and m.is_file()

    has_cm32l = _has_pair("CM32L_CONTROL.ROM", "CM32L_PCM.ROM")
    has_mt32 = _has_pair("MT32_CONTROL.ROM", "MT32_PCM.ROM")
    if has_cm32l and has_mt32:
        return True, "已驗證 CM-32L 與 MT-32 ROM 組（預設優先 CM-32L）"
    if has_cm32l:
        return True, "已驗證 CM-32L ROM 組（CM32L_CONTROL.ROM + CM32L_PCM.ROM）"
    if has_mt32:
        return True, "已驗證 MT-32 ROM 組（MT32_CONTROL.ROM + MT32_PCM.ROM）"
    return False, "找不到完整 ROM 組（需同時包含 MT32_CONTROL.ROM＋MT32_PCM.ROM 或 CM32L_CONTROL.ROM＋CM32L_PCM.ROM）"


def ensure_user_override_conf(gid: str, *, work_root: Path | None = None) -> Path:
    """Ensure local/play/{gid}/user_override.conf exists with a helpful template."""
    wdir = work_root if work_root is not None else (ROOT / "local" / "play" / gid)
    wdir.mkdir(parents=True, exist_ok=True)
    conf_path = wdir / "user_override.conf"
    if not conf_path.exists():
        template = (
            "# Worlds of Ultima zh-TW — Persistent DOSBox-X User Override Config\n"
            "# 此檔案在每次啟動時會疊加套用於 play_*_*.conf 之後，不會被啟動腳本覆蓋。\n"
            "# 取消註解（移除行首 #）即可覆寫對應的 DOSBox-X 進階設定。\n"
            "\n"
            "# [midi]\n"
            "# mpu401=intelligent\n"
            "# mididevice=mt32\n"
            "# mt32.romdir=D:\\path\\to\\mt32-roms\n"
            "# mt32.model=auto\n"
            "# mt32.reverb.mode=auto\n"
            "# mt32.thread=true\n"
            "\n"
            "# [mixer]\n"
            "# nosound=false\n"
            "# rate=48000\n"
            "\n"
            "# [cpu]\n"
            "# cycles=6000\n"
        )
        conf_path.write_text(template, encoding="utf-8")
    return conf_path


def summarize_game_cfg(cfg: dict[str, Any]) -> str:
    mode_s = "繁體中文" if cfg.get("mode", "zh") == "zh" else "原版英文"
    scale_s = "全螢幕" if cfg.get("fullscreen") else str(cfg.get("scale", "4x"))
    if cfg.get("control_scheme", "u7") == "u7":
        sub = []
        if cfg.get("u7_drag", True):
            sub.append("拖曳")
        if cfg.get("u7_autowalk", True):
            sub.append("自動走近")
        if cfg.get("u7_dblclick", True):
            sub.append("雙擊")
        ctrl_s = "U7滑鼠(" + ("/".join(sub) if sub else "基本") + ")"
    else:
        ctrl_s = "經典滑鼠"
    hud_s = "HUD標籤:開" if cfg.get("hud_labels", True) else "HUD標籤:關"
    mdev = str(cfg.get("music_device", "adlib") or "adlib").lower()
    music_map = {"mt32": " · MT-32", "midi": " · 外部MIDI", "none": " · 靜音"}
    music_s = music_map.get(mdev, "")
    cheats = []
    if cfg.get("cheat_debug_keys"):
        cheats.append("官方密技")
    if cfg.get("cheat_god_mode"):
        cheats.append("無敵")
    if cfg.get("cheat_noclip"):
        cheats.append("穿牆")
    cheat_s = (" · 密技:" + "/".join(cheats)) if cheats else ""
    return f"{mode_s} · {scale_s} · {ctrl_s} · {hud_s}{music_s}{cheat_s}"


def build_launch_command(
    gid: str,
    cfg: dict[str, Any],
    *,
    platform: str | None = None,
) -> list[str]:
    """Build platform-appropriate launcher invocation (PowerShell on Windows, bash on macOS/POSIX)."""
    plat = platform or sys.platform

    game_dir = str(cfg.get("game_dir", "")).strip()
    if plat == "darwin" and game_dir:
        game_dir = _resolve_macos_app_dir(game_dir)
    if game_dir:
        p = Path(game_dir)
        if p.name.upper() == GAME_META[gid]["subdir"] and _find_child_ci(p, GAME_META[gid]["game_exe"]) is not None:
            game_dir = str(p.parent)

    font_path = str(cfg.get("font_path", "")).strip()
    title_font = str(cfg.get("title_font_path", "")).strip()
    music_device = str(cfg.get("music_device", "adlib") or "adlib").strip().lower()
    if music_device not in ("adlib", "mt32", "midi", "none"):
        music_device = "adlib"
    mt32_rom_dir = str(cfg.get("mt32_rom_dir", "")).strip()
    midi_config = str(cfg.get("midi_config", "")).strip()

    if plat != "win32":
        cmd = [
            "bash",
            str(PLAY_SCRIPT_SH),
            "--game",
            gid,
            "--mode",
            str(cfg.get("mode", "zh")),
            "--scale",
            str(cfg.get("scale", "4x")),
            "--control-scheme",
            str(cfg.get("control_scheme", "u7")),
            "--music-device",
            music_device,
            "--hud-labels",
            "1" if cfg.get("hud_labels", True) else "0",
            "--disable-ime",
            "1" if cfg.get("disable_ime_on_start", True) else "0",
            "--u7-drag",
            "1" if cfg.get("u7_drag", True) else "0",
            "--u7-autowalk",
            "1" if cfg.get("u7_autowalk", True) else "0",
            "--u7-dblclick",
            "1" if cfg.get("u7_dblclick", True) else "0",
            "--hover-tooltip",
            "1" if cfg.get("hover_tooltip", True) else "0",
            "--combat-hud",
            "1" if cfg.get("combat_hud", True) else "0",
            "--context-menu",
            "1" if cfg.get("context_menu", True) else "0",
            "--quick-heal",
            "1" if cfg.get("quick_heal", True) else "0",
            "--gamepad-enabled",
            "1" if cfg.get("gamepad_enabled", True) else "0",
            "--cheat-debug-keys",
            "1" if cfg.get("cheat_debug_keys", False) else "0",
            "--cheat-god-mode",
            "1" if cfg.get("cheat_god_mode", False) else "0",
            "--cheat-noclip",
            "1" if cfg.get("cheat_noclip", False) else "0",
        ]
        if cfg.get("fullscreen"):
            cmd.append("--fullscreen")
        if cfg.get("direct_game"):
            cmd.append("--direct-game")
        if cfg.get("backup_saves"):
            cmd.append("--backup-saves")
        if game_dir:
            cmd.extend(["--game-dir", game_dir])
        if font_path:
            cmd.extend(["--font-path", font_path])
        if title_font and GAME_META[gid]["has_title_font"]:
            cmd.extend(["--title-font-path", title_font])
        if mt32_rom_dir:
            cmd.extend(["--mt32-rom-dir", mt32_rom_dir])
        if midi_config:
            cmd.extend(["--midi-config", midi_config])
        return cmd

    cmd = [
        "powershell",
        "-NoProfile",
        "-ExecutionPolicy",
        "Bypass",
        "-File",
        str(PLAY_SCRIPT),
        "-Game",
        gid,
        "-Mode",
        str(cfg.get("mode", "zh")),
        "-Scale",
        str(cfg.get("scale", "4x")),
        "-ControlScheme",
        str(cfg.get("control_scheme", "u7")),
        "-MusicDevice",
        music_device,
        f"-HudLabels:{'1' if cfg.get('hud_labels', True) else '0'}",
        f"-DisableIme:{'1' if cfg.get('disable_ime_on_start', True) else '0'}",
        f"-U7Drag:{'1' if cfg.get('u7_drag', True) else '0'}",
        f"-U7AutoWalk:{'1' if cfg.get('u7_autowalk', True) else '0'}",
        f"-U7DblClick:{'1' if cfg.get('u7_dblclick', True) else '0'}",
        f"-HoverTooltip:{'1' if cfg.get('hover_tooltip', True) else '0'}",
        f"-CombatHud:{'1' if cfg.get('combat_hud', True) else '0'}",
        f"-ContextMenu:{'1' if cfg.get('context_menu', True) else '0'}",
        f"-QuickHeal:{'1' if cfg.get('quick_heal', True) else '0'}",
        f"-GamepadEnabled:{'1' if cfg.get('gamepad_enabled', True) else '0'}",
        f"-CheatDebugKeys:{'1' if cfg.get('cheat_debug_keys', False) else '0'}",
        f"-CheatGodMode:{'1' if cfg.get('cheat_god_mode', False) else '0'}",
        f"-CheatNoClip:{'1' if cfg.get('cheat_noclip', False) else '0'}",
    ]
    if cfg.get("fullscreen"):
        cmd.append("-Fullscreen")
    if cfg.get("direct_game"):
        cmd.append("-DirectGame")
    if cfg.get("backup_saves"):
        cmd.append("-BackupSaves")

    if game_dir:
        cmd.extend(["-GameDir", game_dir])

    if font_path:
        cmd.extend(["-FontPath", font_path])

    if title_font and GAME_META[gid]["has_title_font"]:
        cmd.extend(["-TitleFontPath", title_font])

    if mt32_rom_dir:
        cmd.extend(["-Mt32RomDir", mt32_rom_dir])

    if midi_config:
        cmd.extend(["-MidiConfig", midi_config])

    return cmd


def resolve_initial_savegame_source(
    gid: str,
    game_dir: str | Path,
    *,
    work_root: Path | None = None,
) -> Path | None:
    """Locate a pristine initial SAVEGAME folder (read-only GOG dir, or local SAVEGAME_INIT fallback)."""
    subdir = GAME_META[gid]["subdir"]
    wdir = work_root if work_root is not None else (ROOT / "local" / "play" / gid)
    candidates: list[Path] = []
    gstr = str(game_dir).strip()
    if sys.platform == "darwin":
        if gstr:
            gstr = _resolve_macos_app_dir(gstr)
        else:
            gstr = macos_app_game_dir(gid)
    if gstr:
        src_root = Path(gstr)
        if src_root.name.upper() == subdir:
            candidates.append(src_root / "SAVEGAME")
        candidates.append(src_root / subdir / "SAVEGAME")
    candidates.append(wdir / "SAVEGAME_INIT")
    if work_root is None:
        candidates.append(ROOT / "local" / "work-copy" / gid / "SAVEGAME_INIT")

    for cand in candidates:
        if cand.is_dir() and (cand / "OBJLIST").is_file():
            return cand
    return None


def backup_and_reset_savegame(
    gid: str,
    game_dir: str | Path,
    *,
    work_root: Path | None = None,
) -> tuple[Path | None, Path]:
    """Safely back up existing isolated SAVEGAME (+ discovered_topics.txt) and restore a
    clean initial SAVEGAME so 'Create New Character' works (never modifies GOG originals)."""
    meta = GAME_META[gid]
    subdir = meta["subdir"]
    src_save = resolve_initial_savegame_source(gid, game_dir, work_root=work_root)
    if src_save is None:
        raise FileNotFoundError(
            f"找不到《{meta['name']}》的乾淨初始存檔資料夾（已檢查原版遊戲目錄與本機 SAVEGAME_INIT）。\n"
            "請確認第一節的 GOG 遊戲安裝路徑是否可存取。"
        )

    wdir = work_root if work_root is not None else (ROOT / "local" / "play" / gid)
    dst_sub = wdir / subdir
    dst_save = dst_sub / "SAVEGAME"
    topics_file = wdir / "discovered_topics.txt"

    backup_dir: Path | None = None
    stamp = datetime.datetime.now().strftime("%Y%m%d_%H%M%S")
    if dst_save.exists() or topics_file.exists():
        cand = wdir / f"SAVEGAME_BACKUP_{stamp}"
        idx = 1
        while cand.exists():
            cand = wdir / f"SAVEGAME_BACKUP_{stamp}_{idx}"
            idx += 1
        cand.mkdir(parents=True, exist_ok=True)
        if dst_save.exists():
            shutil.copytree(dst_save, cand / "SAVEGAME")
        if topics_file.is_file():
            shutil.copy2(topics_file, cand / "discovered_topics.txt")
        backup_dir = cand

    dst_sub.mkdir(parents=True, exist_ok=True)
    if dst_save.exists():
        shutil.rmtree(dst_save)
    shutil.copytree(src_save, dst_save)
    if topics_file.is_file():
        topics_file.unlink()

    return backup_dir, dst_save


def discover_system_fonts(current_font: str = "") -> list[str]:
    """Find common Traditional Chinese TTF/OTF/TTC fonts on the local system."""
    found: list[str] = []
    seen: set[str] = set()

    def add(p: Path) -> None:
        if p.exists() and p.is_file():
            key = str(p.resolve()).lower()
            if key not in seen:
                seen.add(key)
                found.append(str(p))

    if current_font:
        add(Path(current_font))

    # Project bundled fonts folder
    fonts_dir = ROOT / "fonts"
    if fonts_dir.exists():
        for ext in ("*.ttf", "*.otf", "*.ttc"):
            for p in sorted(fonts_dir.glob(ext)):
                add(p)

    # Common Windows Traditional Chinese fonts
    if sys.platform == "win32":
        win_fonts = Path(os.environ.get("SystemRoot", r"C:\Windows")) / "Fonts"
        if win_fonts.exists():
            for name in (
                "NotoSansTC-VF.ttf",
                "NotoSerifTC-VF.ttf",
                "msjh.ttc",
                "msjhbd.ttc",
                "kaiu.ttf",
                "mingliu.ttc",
            ):
                add(win_fonts / name)
    elif sys.platform == "darwin":
        for mac_font in (
            Path("/System/Library/Fonts/PingFang.ttc"),
            Path("/System/Library/Fonts/Supplemental/Songti.ttc"),
            Path("/System/Library/Fonts/STHeiti Medium.ttc"),
            Path("/Library/Fonts/NotoSansTC-VF.ttf"),
            Path("/Library/Fonts/NotoSerifTC-VF.ttf"),
        ):
            add(mac_font)
        user_fonts = Path.home() / "Library" / "Fonts"
        if user_fonts.exists():
            for ext in ("*.ttf", "*.otf", "*.ttc"):
                for p in sorted(user_fonts.glob(ext)):
                    add(p)
    else:
        for linux_font in (
            Path("/usr/share/fonts/opentype/noto/NotoSansCJK-Regular.ttc"),
            Path("/usr/share/fonts/opentype/noto/NotoSerifCJK-Regular.ttc"),
            Path("/usr/share/fonts/noto-cjk/NotoSansCJK-Regular.ttc"),
            Path("/usr/share/fonts/truetype/noto/NotoSansTC-Regular.ttf"),
            Path("/usr/share/fonts/truetype/wqy/wqy-zenhei.ttc"),
        ):
            add(linux_font)
        user_fonts = Path.home() / ".local" / "share" / "fonts"
        if user_fonts.exists():
            for ext in ("*.ttf", "*.otf", "*.ttc"):
                for p in sorted(user_fonts.glob(ext)):
                    add(p)

    return found


def run_gui(initial_page: str = "home", headless_test: bool = False) -> int:
    import tkinter as tk
    from tkinter import filedialog, messagebox, ttk

    try:
        from PIL import Image, ImageDraw, ImageFont, ImageTk  # type: ignore

        HAS_PIL = True
    except ImportError:
        HAS_PIL = False

    if sys.platform == "win32":
        try:
            import ctypes

            ctypes.windll.shcore.SetProcessDpiAwareness(1)
        except Exception:
            pass

    def make_button(
        parent: tk.Misc,
        *,
        text: str,
        command: Any,
        bg: str = BTN_BG,
        fg: str = TEXT,
        activebackground: str = PANEL_HOVER,
        activeforeground: str | None = None,
        font: tuple[Any, ...] = (UI_FONT, 10),
        width: int | None = None,
        padx: int = 12,
        pady: int = 6,
        bordercolor: str | None = DIM_GOLD,
        cursor: str = "hand2",
    ) -> tk.Widget:
        """Cross-platform styled flat button.

        macOS Aqua ignores `bg` on native `tk.Button` and forces a bright white capsule,
        making light/gold text illegible. Using a styled `tk.Label` on macOS preserves exact
        dark-theme background colors, border highlights, and hover/press states.
        """
        hover_fg = activeforeground if activeforeground is not None else fg
        if sys.platform == "darwin":
            mac_cursor = "pointinghand" if cursor == "hand2" else cursor
            kw: dict[str, Any] = {
                "text": text,
                "bg": bg,
                "fg": fg,
                "font": font,
                "padx": padx,
                "pady": pady,
                "cursor": mac_cursor,
                "anchor": "center",
                "takefocus": 1,
            }
            if width is not None:
                kw["width"] = width
            if bordercolor:
                kw["highlightthickness"] = 1
                kw["highlightbackground"] = bordercolor
                kw["highlightcolor"] = GOLD
            else:
                kw["highlightthickness"] = 0

            lbl = tk.Label(parent, **kw)
            lbl._is_hovered = False  # type: ignore[attr-defined]
            lbl._is_pressed = False  # type: ignore[attr-defined]

            def _on_enter(_e: Any) -> None:
                lbl._is_hovered = True  # type: ignore[attr-defined]
                lbl.configure(bg=activebackground, fg=hover_fg)

            def _on_leave(_e: Any) -> None:
                lbl._is_hovered = False  # type: ignore[attr-defined]
                lbl._is_pressed = False  # type: ignore[attr-defined]
                lbl.configure(bg=bg, fg=fg)

            def _on_press(_e: Any) -> None:
                lbl._is_pressed = True  # type: ignore[attr-defined]
                lbl.configure(bg=activebackground, fg=hover_fg)

            def _on_release(e: Any) -> None:
                was_pressed = getattr(lbl, "_is_pressed", False)
                lbl._is_pressed = False  # type: ignore[attr-defined]
                inside = 0 <= e.x <= lbl.winfo_width() and 0 <= e.y <= lbl.winfo_height()
                if inside:
                    lbl.configure(bg=activebackground, fg=hover_fg)
                    if was_pressed and callable(command):
                        command()
                else:
                    lbl.configure(bg=bg, fg=fg)

            def _on_key(_e: Any) -> None:
                if callable(command):
                    command()

            lbl.bind("<Enter>", _on_enter)
            lbl.bind("<Leave>", _on_leave)
            lbl.bind("<ButtonPress-1>", _on_press)
            lbl.bind("<ButtonRelease-1>", _on_release)
            lbl.bind("<Return>", _on_key)
            lbl.bind("<space>", _on_key)
            return lbl

        btn_kw: dict[str, Any] = {
            "text": text,
            "bg": bg,
            "fg": fg,
            "activebackground": activebackground,
            "activeforeground": hover_fg,
            "font": font,
            "relief": "flat",
            "bd": 0,
            "padx": padx,
            "pady": pady,
            "cursor": cursor,
            "command": command,
        }
        if width is not None:
            btn_kw["width"] = width
        if bordercolor:
            btn_kw["highlightthickness"] = 1
            btn_kw["highlightbackground"] = bordercolor
        else:
            btn_kw["highlightthickness"] = 0
        return tk.Button(parent, **btn_kw)

    class WouLauncherApp(tk.Tk):
        def __init__(self) -> None:
            super().__init__()
            self.title("創世紀外傳 繁體中文版 — 啟動器與設定")
            self.configure(bg=BG)
            win_w, win_h = 1240, 860
            if sys.platform.startswith("linux"):
                try:
                    cur_scale = float(self.tk.call("tk", "scaling"))
                    sw = int(self.winfo_screenwidth())
                    sh = int(self.winfo_screenheight())
                    # Linux X11 / WSLg often reports 96 DPI (scaling=1.333) even on HiDPI monitors;
                    # bump Tk font scaling so Traditional Chinese UI text stays crisp and comfortable.
                    target_scale = 1.75 if (sw >= 2400 or sh >= 1500) else 1.55
                    if cur_scale < target_scale:
                        self.tk.call("tk", "scaling", target_scale)
                    if target_scale >= 1.7:
                        win_w, win_h = 1380, 940
                except Exception:
                    pass
            self.minsize(1040, 740)
            geom = f"{win_w}x{win_h}"
            if sys.platform.startswith("linux") and not headless_test:
                try:
                    px, py = self.winfo_pointerxy()
                    sw = int(self.winfo_screenwidth())
                    sh = int(self.winfo_screenheight())
                    if px >= 0 and py >= 0 and sw > 0 and sh > 0:
                        wx = max(0, min(sw - win_w, px - win_w // 2))
                        wy = max(0, min(sh - win_h, py - win_h // 2))
                        geom = f"{win_w}x{win_h}+{wx}+{wy}"
                except Exception:
                    pass
            self.geometry(geom)
            if headless_test:
                self.withdraw()

            self.settings = load_settings()
            self.auto_check_updates = load_auto_check_updates()
            self.selected_game = "se"
            self.current_page = "home"
            self.playing = False
            self._checking_update = False
            self._latest_update: wou_updater.ReleaseCandidate | None = None
            self._update_dialog: Any = None
            self._preview_img_ref = None  # keep PhotoImage alive
            self._card_refs: dict[str, dict[str, Any]] = {}

            self._configure_styles()

            self.container = tk.Frame(self, bg=BG)
            self.container.pack(fill="both", expand=True)

            self.home_frame = tk.Frame(self.container, bg=BG)
            self.settings_frames: dict[str, tk.Frame] = {}
            self.settings_vars: dict[str, dict[str, Any]] = {}
            self.settings_widgets: dict[str, dict[str, Any]] = {}

            self._build_home_page()
            for gid in ("se", "md"):
                self._build_settings_page(gid)

            self.bind("<Escape>", self._on_escape)
            self.bind("<Left>", lambda _e: self._select_card("se") if self.current_page == "home" else None)
            self.bind("<Right>", lambda _e: self._select_card("md") if self.current_page == "home" else None)
            self.bind("<Key-1>", lambda _e: self._select_card("se") if self.current_page == "home" else None)
            self.bind("<Key-2>", lambda _e: self._select_card("md") if self.current_page == "home" else None)
            self.bind("<Return>", lambda _e: self._launch_game(self.selected_game) if self.current_page == "home" else None)

            if initial_page in ("se", "md"):
                self.show_settings(initial_page)
            else:
                self.show_home()

            if not headless_test:
                self._fit_initial_window_to_dpi()
                self._check_post_update_notice()
                if self.auto_check_updates:
                    self.after(700, lambda: self._start_update_check(manual=False))

        def _fit_initial_window_to_dpi(self) -> None:
            """Ensure initial window height fits High-DPI rendered home page without clipping footer."""
            self.update_idletasks()
            scr_w = self.winfo_screenwidth()
            scr_h = self.winfo_screenheight()
            req_w = max(1240, self.home_frame.winfo_reqwidth() + 24)
            req_h = max(860, self.home_frame.winfo_reqheight() + 28)
            w = min(req_w, max(960, int(scr_w * 0.94)))
            h = min(req_h, max(680, int(scr_h * 0.90)))
            x = max(0, (scr_w - w) // 2)
            y = max(0, (scr_h - h) // 2 - 16)
            self.minsize(min(1040, w), min(740, h))
            self.geometry(f"{w}x{h}+{x}+{y}")

        def _configure_styles(self) -> None:
            style = ttk.Style(self)
            try:
                style.theme_use("clam")
            except Exception:
                pass
            style.configure(
                "Wou.TCombobox",
                fieldbackground=INPUT_BG,
                background=BTN_BG,
                foreground=TEXT,
                arrowcolor=GOLD,
                bordercolor=DIM_GOLD,
                lightcolor=DIM_GOLD,
                darkcolor=DIM_GOLD,
            )
            style.map(
                "Wou.TCombobox",
                fieldbackground=[("readonly", INPUT_BG)],
                foreground=[("readonly", TEXT)],
            )
            style.configure(
                "Wou.Vertical.TScrollbar",
                background=BTN_BG,
                troughcolor=BG,
                bordercolor=DIM_GOLD,
                arrowcolor=GOLD,
            )
            style.configure(
                "Wou.Horizontal.TProgressbar",
                background=GOLD,
                troughcolor=INPUT_BG,
                bordercolor=DIM_GOLD,
                lightcolor=GOLD,
                darkcolor=GOLD,
            )

        # ------------------------------------------------------------------
        # Front Page (inspired by Ultima Underworld Underworld.exe)
        # ------------------------------------------------------------------
        def _build_home_page(self) -> None:
            header = tk.Frame(self.home_frame, bg=BG)
            header.pack(fill="x", pady=(18, 6))

            tk.Label(
                header,
                text="創世紀外傳 繁體中文版",
                bg=BG,
                fg=GOLD,
                font=(UI_FONT, 26, "bold"),
            ).pack()
            tk.Label(
                header,
                text=f"Worlds of Ultima: SE ＋ MD　　版本 {LAUNCHER_VERSION}　　選一款遊戲開始或進行個別設定",
                bg=BG,
                fg=GREY,
                font=(UI_FONT, 11),
            ).pack(pady=(4, 0))

            # Pack bottom footer & hint FIRST so they are never clipped on tight/High-DPI screens
            footer = tk.Frame(self.home_frame, bg=BG)
            footer.pack(side="bottom", pady=(0, 16))

            for label, cmd in (
                ("說明文件", self._open_readme),
                ("檢查更新", lambda: self._start_update_check(manual=True)),
                ("回報問題", lambda: webbrowser.open(ISSUES_URL)),
                ("結束", self.destroy),
            ):
                make_button(
                    footer,
                    text=label,
                    bg=BTN_BG,
                    fg=TEXT,
                    activebackground=PANEL_HOVER,
                    activeforeground=GOLD,
                    font=(UI_FONT, 11),
                    width=12,
                    pady=7,
                    bordercolor=DIM_GOLD,
                    command=cmd,
                ).pack(side="left", padx=8)

            tk.Label(
                self.home_frame,
                text="滑鼠點選或用 ← → 選擇遊戲，Enter 開始，Esc 結束（兩款遊戲設定各自獨立保存）",
                bg=BG,
                fg=GREY,
                font=(UI_FONT, 9),
            ).pack(side="bottom", pady=(2, 8))

            # Optional notification banner (hidden by default; packed above cards_row when needed)
            self._update_banner = tk.Frame(
                self.home_frame,
                bg="#241C13",
                highlightthickness=1,
                highlightbackground=GOLD,
                padx=14,
                pady=8,
            )
            self._update_banner_lbl = tk.Label(
                self._update_banner,
                text="",
                bg="#241C13",
                fg=GOLD,
                font=(UI_FONT, 10, "bold"),
                anchor="w",
            )
            self._update_banner_lbl.pack(side="left", fill="x", expand=True)
            self._update_banner_action = make_button(
                self._update_banner,
                text="查看／立即更新",
                bg=BTN_PRIMARY_BG,
                fg="#FFF8E8",
                activebackground=BTN_PRIMARY_HOVER,
                activeforeground="#FFFFFF",
                font=(UI_FONT, 9, "bold"),
                padx=12,
                pady=4,
                bordercolor=GOLD,
                command=self._on_banner_action,
            )
            self._update_banner_dismiss = make_button(
                self._update_banner,
                text="✕",
                bg=BTN_BG,
                fg=GREY,
                activebackground=PANEL_HOVER,
                activeforeground=TEXT,
                font=(UI_FONT, 9),
                padx=8,
                pady=4,
                bordercolor=DIM_GOLD,
                command=self._hide_update_banner,
            )

            cards_row = tk.Frame(self.home_frame, bg=BG)
            self._cards_row = cards_row
            cards_row.pack(fill="both", expand=True, padx=36, pady=(10, 8))
            cards_row.columnconfigure(0, weight=1, uniform="card")
            cards_row.columnconfigure(1, weight=1, uniform="card")
            cards_row.rowconfigure(0, weight=1)

            for col, gid in enumerate(("se", "md")):
                meta = GAME_META[gid]
                outer = tk.Frame(
                    cards_row,
                    bg=DIM_GOLD,
                    padx=2,
                    pady=2,
                    cursor="hand2",
                )
                outer.grid(row=0, column=col, sticky="nsew", padx=16, pady=4)

                inner = tk.Frame(outer, bg=PANEL, padx=22, pady=16)
                inner.pack(fill="both", expand=True)

                # Top emblem banner (auto-sized for High-DPI; never clips tagline text)
                banner = tk.Frame(
                    inner,
                    bg=meta["badge_color"],
                    highlightthickness=1,
                    highlightbackground=meta["accent_color"],
                    padx=14,
                    pady=14,
                )
                banner.pack(fill="x", pady=(0, 12))

                tk.Label(
                    banner,
                    text="WORLDS OF ULTIMA",
                    bg=meta["badge_color"],
                    fg=GOLD,
                    font=("Georgia", 11, "bold"),
                ).pack(pady=(0, 3))
                tk.Label(
                    banner,
                    text=meta["name"],
                    bg=meta["badge_color"],
                    fg=TEXT,
                    font=(UI_FONT, 19, "bold"),
                ).pack(pady=(2, 3))
                tk.Label(
                    banner,
                    text=meta["subtitle"],
                    bg=meta["badge_color"],
                    fg=GOLD,
                    font=("Georgia", 11, "italic"),
                ).pack(pady=(0, 6))
                tagline_lbl = tk.Label(
                    banner,
                    text=meta["tagline"],
                    bg=meta["badge_color"],
                    fg="#D8CEC0",
                    font=(UI_FONT, 9),
                    justify="center",
                    wraplength=460,
                )
                tagline_lbl.pack(pady=(2, 2))

                # Status & Path
                status_lbl = tk.Label(
                    inner,
                    text="",
                    bg=PANEL,
                    fg=OK_GREEN,
                    font=(UI_FONT, 10, "bold"),
                    anchor="w",
                )
                status_lbl.pack(fill="x", pady=(2, 2))

                path_lbl = tk.Label(
                    inner,
                    text="",
                    bg=PANEL,
                    fg=GREY,
                    font=(MONO_FONT, 9),
                    anchor="w",
                    wraplength=460,
                    justify="left",
                )
                path_lbl.pack(fill="x", pady=(0, 8))

                summary_lbl = tk.Label(
                    inner,
                    text="",
                    bg=INPUT_BG,
                    fg=TEXT,
                    font=(UI_FONT, 9),
                    padx=10,
                    pady=7,
                    anchor="w",
                    justify="left",
                    wraplength=440,
                    highlightthickness=1,
                    highlightbackground="#3A2F24",
                )
                summary_lbl.pack(fill="x", pady=(2, 16))

                def _sync_card_wrap(e: Any, tl: Any = tagline_lbl, pl: Any = path_lbl, sl: Any = summary_lbl) -> None:
                    avail = max(240, e.width - 48)
                    tl.configure(wraplength=max(220, avail - 24))
                    pl.configure(wraplength=avail)
                    sl.configure(wraplength=max(220, avail - 20))

                inner.bind("<Configure>", _sync_card_wrap)

                # Buttons row
                btn_row = tk.Frame(inner, bg=PANEL)
                btn_row.pack(fill="x", side="bottom")
                btn_row.columnconfigure(0, weight=3)
                btn_row.columnconfigure(1, weight=2)

                play_btn = make_button(
                    btn_row,
                    text="▶  開始遊戲",
                    bg=BTN_PRIMARY_BG,
                    fg="#FFF8E8",
                    activebackground=BTN_PRIMARY_HOVER,
                    activeforeground="#FFFFFF",
                    font=(UI_FONT, 12, "bold"),
                    pady=10,
                    bordercolor=GOLD,
                    command=lambda g=gid: self._launch_game(g),
                )
                play_btn.grid(row=0, column=0, sticky="ew", padx=(0, 8))

                cfg_btn = make_button(
                    btn_row,
                    text="⚙  遊戲設定",
                    bg=BTN_BG,
                    fg=GOLD,
                    activebackground=PANEL_HOVER,
                    activeforeground=GOLD,
                    font=(UI_FONT, 11, "bold"),
                    pady=10,
                    bordercolor=DIM_GOLD,
                    command=lambda g=gid: self.show_settings(g),
                )
                cfg_btn.grid(row=0, column=1, sticky="ew")

                # Click/hover selection
                for widget in (outer, inner, banner, status_lbl, path_lbl, summary_lbl):
                    widget.bind("<Button-1>", lambda _e, g=gid: self._select_card(g))
                    widget.bind("<Double-Button-1>", lambda _e, g=gid: self._launch_game(g))

                self._card_refs[gid] = {
                    "outer": outer,
                    "status_lbl": status_lbl,
                    "path_lbl": path_lbl,
                    "summary_lbl": summary_lbl,
                    "play_btn": play_btn,
                }

        def _select_card(self, gid: str) -> None:
            self.selected_game = gid
            for k, refs in self._card_refs.items():
                refs["outer"].configure(bg=GOLD if k == gid else DIM_GOLD)

        def _refresh_home_cards(self) -> None:
            for gid in ("se", "md"):
                cfg = self.settings[gid]
                ready, st_text, resolved = probe_game_dir(gid, str(cfg.get("game_dir", "")))
                refs = self._card_refs[gid]
                is_verified = ready and ("已驗證" in st_text)
                refs["status_lbl"].configure(
                    text=("● " + st_text),
                    fg=OK_GREEN if is_verified else WARN_AMBER,
                )
                disp_path = resolved.replace("\\", "/") if resolved else "尚未指定"
                refs["path_lbl"].configure(text=f"遊戲位置：{disp_path}")
                refs["summary_lbl"].configure(text=summarize_game_cfg(cfg))
            self._select_card(self.selected_game)

        # ------------------------------------------------------------------
        # Per-Game Settings Page (SE & MD independent pages)
        # ------------------------------------------------------------------
        def _build_settings_page(self, gid: str) -> None:
            meta = GAME_META[gid]
            other = "md" if gid == "se" else "se"
            other_short = "火星之旅 (MD)" if other == "md" else "洪荒帝國 (SE)"

            page = tk.Frame(self.container, bg=BG)
            self.settings_frames[gid] = page

            # Top bar
            topbar = tk.Frame(page, bg=PANEL, padx=20, pady=12)
            topbar.pack(fill="x")

            make_button(
                topbar,
                text="← 返回首頁",
                bg=BTN_BG,
                fg=TEXT,
                activebackground=PANEL_HOVER,
                activeforeground=GOLD,
                font=(UI_FONT, 10, "bold"),
                padx=12,
                pady=5,
                bordercolor=DIM_GOLD,
                command=self.show_home,
            ).pack(side="left")

            tk.Label(
                topbar,
                text=f"⚙  {meta['name']} — 遊戲設定",
                bg=PANEL,
                fg=GOLD,
                font=(UI_FONT, 15, "bold"),
            ).pack(side="left", padx=18)

            make_button(
                topbar,
                text=f"切換至 {other_short} 設定 ⇄",
                bg=BTN_BG,
                fg=GOLD,
                activebackground=PANEL_HOVER,
                activeforeground=GOLD,
                font=(UI_FONT, 10),
                padx=12,
                pady=5,
                bordercolor=DIM_GOLD,
                command=lambda o=other: self.show_settings(o),
            ).pack(side="right")

            # Scrollable body
            body_wrap = tk.Frame(page, bg=BG)
            body_wrap.pack(fill="both", expand=True, padx=24, pady=(12, 8))

            canvas = tk.Canvas(body_wrap, bg=BG, highlightthickness=0)
            vscroll = ttk.Scrollbar(
                body_wrap,
                orient="vertical",
                command=canvas.yview,
                style="Wou.Vertical.TScrollbar",
            )
            inner = tk.Frame(canvas, bg=BG)
            inner_id = canvas.create_window((0, 0), window=inner, anchor="nw")

            def _on_inner_cfg(_e: Any) -> None:
                canvas.configure(scrollregion=canvas.bbox("all"))

            def _on_canvas_cfg(e: Any) -> None:
                canvas.itemconfigure(inner_id, width=e.width)

            inner.bind("<Configure>", _on_inner_cfg)
            canvas.bind("<Configure>", _on_canvas_cfg)
            canvas.configure(yscrollcommand=vscroll.set)

            canvas.pack(side="left", fill="both", expand=True)
            vscroll.pack(side="right", fill="y")

            # Mousewheel scrolling inside settings page (Windows/macOS + Linux X11)
            def _on_wheel(e: Any) -> None:
                if self.current_page == gid:
                    delta = int(-1 * (e.delta / 120)) if abs(e.delta) >= 120 else (-1 if e.delta > 0 else 1)
                    canvas.yview_scroll(delta, "units")

            def _on_wheel_linux(delta: int) -> None:
                if self.current_page == gid:
                    canvas.yview_scroll(delta, "units")

            canvas.bind_all("<MouseWheel>", _on_wheel, add="+")
            canvas.bind_all("<Button-4>", lambda _e: _on_wheel_linux(-3), add="+")
            canvas.bind_all("<Button-5>", lambda _e: _on_wheel_linux(3), add="+")

            # Variables
            v: dict[str, Any] = {
                "game_dir": tk.StringVar(),
                "font_path": tk.StringVar(),
                "title_font_path": tk.StringVar(),
                "mode": tk.StringVar(),
                "scale": tk.StringVar(),
                "fullscreen": tk.BooleanVar(),
                "hud_labels": tk.BooleanVar(),
                "music_device": tk.StringVar(),
                "mt32_rom_dir": tk.StringVar(),
                "midi_config": tk.StringVar(),
                "control_scheme": tk.StringVar(),
                "u7_drag": tk.BooleanVar(),
                "u7_autowalk": tk.BooleanVar(),
                "u7_dblclick": tk.BooleanVar(),
                "hover_tooltip": tk.BooleanVar(),
                "combat_hud": tk.BooleanVar(),
                "context_menu": tk.BooleanVar(),
                "quick_heal": tk.BooleanVar(),
                "gamepad_enabled": tk.BooleanVar(),
                "disable_ime_on_start": tk.BooleanVar(),
                "direct_game": tk.BooleanVar(),
                "backup_saves": tk.BooleanVar(),
                "cheat_debug_keys": tk.BooleanVar(),
                "cheat_god_mode": tk.BooleanVar(),
                "cheat_noclip": tk.BooleanVar(),
            }
            self.settings_vars[gid] = v
            widgets: dict[str, Any] = {}
            self.settings_widgets[gid] = widgets

            # Helper to create a styled section card
            def make_section(title: str) -> tk.Frame:
                sec = tk.Frame(
                    inner,
                    bg=PANEL,
                    padx=18,
                    pady=14,
                    highlightthickness=1,
                    highlightbackground=DIM_GOLD,
                )
                sec.pack(fill="x", pady=(0, 12))
                tk.Label(
                    sec,
                    text=title,
                    bg=PANEL,
                    fg=GOLD,
                    font=(UI_FONT, 12, "bold"),
                    anchor="w",
                ).pack(fill="x", pady=(0, 10))
                return sec

            # ---- Section 1: Paths & Fonts ----
            s1 = make_section("一、遊戲路徑與中文字型")

            # Game dir row
            r_dir = tk.Frame(s1, bg=PANEL)
            r_dir.pack(fill="x", pady=4)
            tk.Label(
                r_dir,
                text="GOG 原版遊戲資料夾：",
                bg=PANEL,
                fg=TEXT,
                font=(UI_FONT, 10),
                width=22,
                anchor="w",
            ).pack(side="left")
            tk.Entry(
                r_dir,
                textvariable=v["game_dir"],
                bg=INPUT_BG,
                fg=TEXT,
                insertbackground=GOLD,
                relief="flat",
                highlightthickness=1,
                highlightbackground=DIM_GOLD,
                font=(MONO_FONT, 10),
            ).pack(side="left", fill="x", expand=True, ipady=4, padx=(0, 8))
            make_button(
                r_dir,
                text="瀏覽…",
                bg=BTN_BG,
                fg=GOLD,
                activebackground=PANEL_HOVER,
                padx=12,
                pady=4,
                bordercolor=DIM_GOLD,
                command=lambda g=gid: self._browse_game_dir(g),
            ).pack(side="left")

            dir_status = tk.Label(
                s1,
                text="",
                bg=PANEL,
                fg=GREY,
                font=(UI_FONT, 9),
                anchor="w",
            )
            dir_status.pack(fill="x", padx=(186, 0), pady=(2, 8))
            widgets["dir_status"] = dir_status
            v["game_dir"].trace_add("write", lambda *_a, g=gid: self._update_dir_status(g))

            # Font row
            r_font = tk.Frame(s1, bg=PANEL)
            r_font.pack(fill="x", pady=4)
            tk.Label(
                r_font,
                text="中文字型（TTF/OTF）：",
                bg=PANEL,
                fg=TEXT,
                font=(UI_FONT, 10),
                width=22,
                anchor="w",
            ).pack(side="left")
            font_combo = ttk.Combobox(
                r_font,
                textvariable=v["font_path"],
                values=discover_system_fonts(self.settings[gid].get("font_path", "")),
                style="Wou.TCombobox",
                font=(MONO_FONT, 10),
            )
            font_combo.pack(side="left", fill="x", expand=True, ipady=2, padx=(0, 8))
            widgets["font_combo"] = font_combo
            make_button(
                r_font,
                text="選擇字型…",
                bg=BTN_BG,
                fg=GOLD,
                activebackground=PANEL_HOVER,
                padx=12,
                pady=4,
                bordercolor=DIM_GOLD,
                command=lambda g=gid, key="font_path": self._browse_font(g, key),
            ).pack(side="left")

            # Live TTF font preview box
            prev_box = tk.Frame(
                s1,
                bg="#120E0A",
                highlightthickness=1,
                highlightbackground="#3A2F24",
                padx=12,
                pady=8,
            )
            prev_box.pack(fill="x", padx=(186, 0), pady=(6, 6))
            prev_lbl = tk.Label(
                prev_box,
                text=meta["preview_sample"],
                bg="#120E0A",
                fg=TEXT,
                anchor="w",
                justify="left",
            )
            prev_lbl.pack(fill="x")
            widgets["font_preview"] = prev_lbl
            v["font_path"].trace_add("write", lambda *_a, g=gid: self._update_font_preview(g))

            # Optional MD title card font
            if meta["has_title_font"]:
                r_tf = tk.Frame(s1, bg=PANEL)
                r_tf.pack(fill="x", pady=(6, 2))
                tk.Label(
                    r_tf,
                    text="開場字幕卡字型（選填）：",
                    bg=PANEL,
                    fg=TEXT,
                    font=(UI_FONT, 10),
                    width=22,
                    anchor="w",
                ).pack(side="left")
                tk.Entry(
                    r_tf,
                    textvariable=v["title_font_path"],
                    bg=INPUT_BG,
                    fg=TEXT,
                    insertbackground=GOLD,
                    relief="flat",
                    highlightthickness=1,
                    highlightbackground=DIM_GOLD,
                    font=(MONO_FONT, 10),
                ).pack(side="left", fill="x", expand=True, ipady=4, padx=(0, 8))
                make_button(
                    r_tf,
                    text="選擇字型…",
                    bg=BTN_BG,
                    fg=GOLD,
                    activebackground=PANEL_HOVER,
                    padx=12,
                    pady=4,
                    bordercolor=DIM_GOLD,
                    command=lambda g=gid, key="title_font_path": self._browse_font(g, key),
                ).pack(side="left")
                tk.Label(
                    s1,
                    text="留空時自動偵測 Windows 內建 NotoSerifTC-VF（粗體）→ 標楷體 → 細明體，用於 MD 開場 6 張金色默片字幕卡。",
                    bg=PANEL,
                    fg=GREY,
                    font=(UI_FONT, 9),
                    anchor="w",
                ).pack(fill="x", padx=(186, 0), pady=(2, 0))

            # ---- Section 2: Display, Language & Audio ----
            s2 = make_section("二、語言、畫面與音樂音效")

            r_lang = tk.Frame(s2, bg=PANEL)
            r_lang.pack(fill="x", pady=4)
            tk.Label(
                r_lang,
                text="語言模式：",
                bg=PANEL,
                fg=TEXT,
                font=(UI_FONT, 10),
                width=18,
                anchor="w",
            ).pack(side="left")
            for text_lbl, val in (("繁體中文（高解析字層）", "zh"), ("原版英文（純英文回退）", "en")):
                tk.Radiobutton(
                    r_lang,
                    text=text_lbl,
                    variable=v["mode"],
                    value=val,
                    bg=PANEL,
                    fg=TEXT,
                    selectcolor=INPUT_BG,
                    activebackground=PANEL,
                    activeforeground=GOLD,
                    font=(UI_FONT, 10),
                ).pack(side="left", padx=(0, 20))

            r_scale = tk.Frame(s2, bg=PANEL)
            r_scale.pack(fill="x", pady=4)
            tk.Label(
                r_scale,
                text="視窗倍率：",
                bg=PANEL,
                fg=TEXT,
                font=(UI_FONT, 10),
                width=18,
                anchor="w",
            ).pack(side="left")
            for text_lbl, val in (
                ("2x (640×400)", "2x"),
                ("3x (960×600)", "3x"),
                ("4x (1280×800，推薦)", "4x"),
                ("5x (1600×1000)", "5x"),
            ):
                tk.Radiobutton(
                    r_scale,
                    text=text_lbl,
                    variable=v["scale"],
                    value=val,
                    bg=PANEL,
                    fg=TEXT,
                    selectcolor=INPUT_BG,
                    activebackground=PANEL,
                    activeforeground=GOLD,
                    font=(UI_FONT, 10),
                ).pack(side="left", padx=(0, 14))

            self._add_checkbox(
                s2,
                v["fullscreen"],
                "全螢幕模式啟動",
                "以桌面原生解析度全螢幕執行（視窗倍率設定將自動切換為全螢幕等比縮放）。",
            )
            self._add_checkbox(
                s2,
                v["hud_labels"],
                "啟用高解析 HUD 中文指令標籤浮層",
                meta["hud_desc"],
            )

            # Audio / Roland MT-32 controls (2x2 grid so options never clip on High-DPI)
            r_music = tk.Frame(s2, bg=PANEL)
            r_music.pack(fill="x", pady=(10, 4))
            tk.Label(
                r_music,
                text="音樂裝置：",
                bg=PANEL,
                fg=TEXT,
                font=(UI_FONT, 10),
                width=18,
                anchor="nw",
            ).pack(side="left", anchor="n", pady=(2, 0))
            music_grid = tk.Frame(r_music, bg=PANEL)
            music_grid.pack(side="left", fill="x", expand=True)
            music_opts = (
                ("AdLib 原版音樂（預設）", "adlib"),
                ("Roland MT-32（內建 Munt）", "mt32"),
                ("Roland MT-32（外部 MIDI）", "midi"),
                ("靜音（關閉音樂與音效）", "none"),
            )
            for idx, (text_lbl, val) in enumerate(music_opts):
                tk.Radiobutton(
                    music_grid,
                    text=text_lbl,
                    variable=v["music_device"],
                    value=val,
                    bg=PANEL,
                    fg=TEXT,
                    selectcolor=INPUT_BG,
                    activebackground=PANEL,
                    activeforeground=GOLD,
                    font=(UI_FONT, 10),
                    anchor="w",
                    command=lambda g=gid: self._sync_music_sub_state(g),
                ).grid(row=idx // 2, column=idx % 2, sticky="w", padx=(0, 24), pady=2)

            music_sub = tk.Frame(
                s2,
                bg=INPUT_BG,
                padx=14,
                pady=10,
                highlightthickness=1,
                highlightbackground="#3A2F24",
            )
            music_sub.pack(fill="x", padx=(12, 0), pady=(2, 4))

            r_rom = tk.Frame(music_sub, bg=INPUT_BG)
            r_rom.pack(fill="x", pady=2)
            tk.Label(
                r_rom,
                text="MT-32 ROM 資料夾：",
                bg=INPUT_BG,
                fg=TEXT,
                font=(UI_FONT, 10),
                width=20,
                anchor="w",
            ).pack(side="left")
            rom_entry = tk.Entry(
                r_rom,
                textvariable=v["mt32_rom_dir"],
                bg=BG,
                fg=TEXT,
                disabledbackground="#16120E",
                disabledforeground="#665E54",
                insertbackground=GOLD,
                relief="flat",
                highlightthickness=1,
                highlightbackground=DIM_GOLD,
                font=(MONO_FONT, 10),
            )
            rom_entry.pack(side="left", fill="x", expand=True, ipady=4, padx=(0, 8))
            rom_btn = make_button(
                r_rom,
                text="瀏覽…",
                bg=BTN_BG,
                fg=GOLD,
                activebackground=PANEL_HOVER,
                padx=12,
                pady=4,
                bordercolor=DIM_GOLD,
                command=lambda g=gid: self._browse_mt32_rom_dir(g),
            )
            rom_btn.pack(side="left")

            mt32_status = tk.Label(
                music_sub,
                text="",
                bg=INPUT_BG,
                fg=GREY,
                font=(UI_FONT, 9),
                anchor="w",
            )
            mt32_status.pack(fill="x", padx=(170, 0), pady=(2, 6))
            widgets["mt32_rom_entry"] = rom_entry
            widgets["mt32_rom_btn"] = rom_btn
            widgets["mt32_status"] = mt32_status
            v["mt32_rom_dir"].trace_add("write", lambda *_a, g=gid: self._update_mt32_status(g))

            r_mcfg = tk.Frame(music_sub, bg=INPUT_BG)
            r_mcfg.pack(fill="x", pady=2)
            tk.Label(
                r_mcfg,
                text="外部 MIDI 參數（選填）：",
                bg=INPUT_BG,
                fg=TEXT,
                font=(UI_FONT, 10),
                width=20,
                anchor="w",
            ).pack(side="left")
            mcfg_entry = tk.Entry(
                r_mcfg,
                textvariable=v["midi_config"],
                bg=BG,
                fg=TEXT,
                disabledbackground="#16120E",
                disabledforeground="#665E54",
                insertbackground=GOLD,
                relief="flat",
                highlightthickness=1,
                highlightbackground=DIM_GOLD,
                font=(MONO_FONT, 10),
            )
            mcfg_entry.pack(side="left", fill="x", expand=True, ipady=4)
            widgets["midi_config_entry"] = mcfg_entry

            tk.Label(
                music_sub,
                text="說明：選擇 Roland MT-32 時會自動切換隔離副本的遊戲音效設定為 Roland（不修改 GOG 原版）。外部 MIDI 可留空或填入 DOSBox-X midiconfig（例如裝置編號或名稱）。",
                bg=INPUT_BG,
                fg=GREY,
                font=(UI_FONT, 9),
                anchor="w",
                wraplength=840,
                justify="left",
            ).pack(fill="x", padx=(170, 0), pady=(2, 0))

            # ---- Section 3: Controls & QoL Enhancements ----
            s3 = make_section("三、滑鼠操作與現代化便利功能")

            r_ctrl = tk.Frame(s3, bg=PANEL)
            r_ctrl.pack(fill="x", pady=(0, 6))
            tk.Label(
                r_ctrl,
                text="滑鼠操作模式：",
                bg=PANEL,
                fg=TEXT,
                font=(UI_FONT, 10),
                width=18,
                anchor="w",
            ).pack(side="left")
            for text_lbl, val in (
                ("Ultima VII 現代滑鼠（右鍵移動/取消、左鍵察看/互動）", "u7"),
                ("經典 1990 原版滑鼠", "classic"),
            ):
                tk.Radiobutton(
                    r_ctrl,
                    text=text_lbl,
                    variable=v["control_scheme"],
                    value=val,
                    bg=PANEL,
                    fg=TEXT,
                    selectcolor=INPUT_BG,
                    activebackground=PANEL,
                    activeforeground=GOLD,
                    font=(UI_FONT, 10),
                    command=lambda g=gid: self._sync_u7_sub_state(g),
                ).pack(side="left", padx=(0, 18))

            u7_sub = tk.Frame(s3, bg=INPUT_BG, padx=14, pady=10, highlightthickness=1, highlightbackground="#3A2F24")
            u7_sub.pack(fill="x", padx=(12, 0), pady=(2, 8))
            cb_drag = self._add_checkbox(
                u7_sub,
                v["u7_drag"],
                "滑鼠左鍵拖曳物件（拾取 / 移動 / 交給夥伴 / 丟棄）",
                "地圖拖曳到角色或右側欄即拾取、拖曳到空地即移動、背包拖曳到地面即丟棄並附高解析虛線標籤。",
                bg_color=INPUT_BG,
            )
            cb_walk = self._add_checkbox(
                u7_sub,
                v["u7_autowalk"],
                "自動走近開門與互動（Auto-Walk）",
                "非戰鬥狀態下，對遠距離的門、拉桿、物件或友善 NPC 雙擊／拖曳拾取時，自動走到目標旁再執行動作（點擊或 Esc 隨時取消）。",
                bg_color=INPUT_BG,
            )
            cb_dbl = self._add_checkbox(
                u7_sub,
                v["u7_dblclick"],
                "左鍵雙擊智慧交談 / 開門使用 / 裝備",
                "地圖雙擊友善 NPC 自動交談、雙擊門與物件自動使用（不誤觸攻擊）；背包雙擊食物藥水自動使用、裝備與容器原生穿脫開啟。",
                bg_color=INPUT_BG,
            )
            widgets["u7_sub_checks"] = [cb_drag, cb_walk, cb_dbl]

            self._add_checkbox(
                s3,
                v["context_menu"],
                "啟用左鍵／E 鍵浮動互動選單與原地轉向",
                "左鍵點地圖／背包或按 E 鍵對正前方一格彈出互動指令選單（察看、使用、交談、裝備、開啟容器清單等）；關閉時左鍵回復單純察看。",
            )
            self._add_checkbox(
                s3,
                v["hover_tooltip"],
                "啟用物品懸停提示與武器／防具／保暖／彈藥屬性檢視",
                "滑鼠指在背包、紙娃娃裝備格或地圖物件上時顯示中文名稱、傷害、射程、防禦 AC、保暖度與剩餘彈藥數。",
            )
            self._add_checkbox(
                s3,
                v["combat_hud"],
                "啟用戰鬥浮動血條與傷害／治療跳字",
                "於敵我雙方頭頂顯示即時體力條與紅／綠數值跳字，掌握戰況更直覺。",
            )
            self._add_checkbox(
                s3,
                v["quick_heal"],
                "啟用一鍵快速治療（H 鍵／手把 RT／隊伍視窗按鈕）",
                "自動找最殘血隊員並真實消耗隊伍背包中的原版醫療物資（SE 消耗布條、MD 消耗含氧氣瓶），不破壞原版平衡。",
            )
            self._add_checkbox(
                s3,
                v["gamepad_enabled"],
                "啟用原生 Windows XInput 搖桿支援與動態手把提示列",
                "隨插即玩（支援 Xbox / XInput 控制器、右搖桿備用虛擬游標與創角／休息提示）；純鍵鼠玩家若擔心誤觸可關閉。",
            )
            self._add_checkbox(
                s3,
                v["disable_ime_on_start"],
                "啟動遊戲時停用系統中文輸入法（推薦，遊戲內純英數輸入）",
                "避免注音／倉頡等輸入法攔截遊戲快捷鍵（勾選時遊戲內僅能輸入英文，對話可直接點擊紅字或話題列；若想在對話時切換中文輸入法直打關鍵詞，請取消勾選）。",
            )

            # ---- Section 4: Launch & Saves ----
            s4 = make_section("四、啟動流程與存檔管理")
            self._add_checkbox(
                s4,
                v["direct_game"],
                "略過官方標題主選單，直接載入上次存檔（GAME.EXE）",
                "開啟後將略過開場動畫與主選單直接進入遊戲（首次建立角色前請先關閉）。",
            )
            self._add_checkbox(
                s4,
                v["backup_saves"],
                "每次啟動前自動建立時間戳存檔備份（SAVEGAME_BACKUP）",
                "原版為單槽存檔，開啟後每次啟動遊戲前自動複製備份至本機隔離資料夾。",
            )

            r_save_btn = tk.Frame(s4, bg=PANEL)
            r_save_btn.pack(fill="x", pady=(6, 0))
            make_button(
                r_save_btn,
                text="📂 開啟本遊戲隔離存檔資料夾",
                bg=BTN_BG,
                fg=TEXT,
                activebackground=PANEL_HOVER,
                activeforeground=GOLD,
                font=(UI_FONT, 10),
                padx=12,
                pady=5,
                bordercolor=DIM_GOLD,
                command=lambda g=gid: self._open_save_dir(g),
            ).pack(side="left")

            make_button(
                r_save_btn,
                text="🔄 備份並重設存檔（開新遊戲）",
                bg=BTN_BG,
                fg=WARN_AMBER,
                activebackground=PANEL_HOVER,
                activeforeground="#FFD9B8",
                font=(UI_FONT, 10),
                padx=12,
                pady=5,
                bordercolor=DIM_GOLD,
                command=lambda g=gid: self._backup_and_reset_save(g),
            ).pack(side="left", padx=(10, 0))

            make_button(
                r_save_btn,
                text="📝 進階 DOSBox-X 設定",
                bg=BTN_BG,
                fg=TEXT,
                activebackground=PANEL_HOVER,
                activeforeground=GOLD,
                font=(UI_FONT, 10),
                padx=12,
                pady=5,
                bordercolor=DIM_GOLD,
                command=lambda g=gid: self._open_user_override_conf(g),
            ).pack(side="left", padx=(10, 0))

            # ---- Section 5: Cheats (all OFF by default) ----
            s5 = make_section("五、密技與除錯（預設全部關閉，會影響遊戲難度）")
            self._add_checkbox(
                s5,
                v["cheat_debug_keys"],
                "啟用原版官方密技模式（解鎖 Alt+數字鍵盤 2xx 指令"
                + ("與特里奧洛 cheat 選單）" if gid == "se" else "）"),
                "自動於記憶體開啟原版官方除錯旗標（TalkFlags[1] bit 6），不修改原版執行檔。關閉後會自動清除該旗標。",
            )
            self._add_checkbox(
                s5,
                v["cheat_god_mode"],
                "全隊無敵（不扣血、免疫中毒與麻痺）",
                "持續將存活中的隊伍成員體力維持於上限（含 MD 夢境世界），並自動解除中毒與麻痺狀態，不影響任務與劇情進度。",
            )
            self._add_checkbox(
                s5,
                v["cheat_noclip"],
                "穿牆模式（自由穿越地形與牆壁，卡點救援用）",
                "讓目前操控角色可穿越牆壁與障礙物；建議僅於卡關或快速探索時開啟，正常遊玩請關閉。",
            )
            tk.Label(
                s5,
                text=meta["cheat_notes"],
                bg=INPUT_BG,
                fg="#CFC4B2",
                font=(UI_FONT, 9),
                justify="left",
                anchor="w",
                padx=12,
                pady=8,
                highlightthickness=1,
                highlightbackground="#3A2F24",
            ).pack(fill="x", pady=(8, 0))

            # Bottom action bar
            bot = tk.Frame(page, bg=PANEL, padx=24, pady=12)
            bot.pack(fill="x")

            make_button(
                bot,
                text="恢復此遊戲預設值",
                bg=BTN_BG,
                fg=WARN_AMBER,
                activebackground=PANEL_HOVER,
                font=(UI_FONT, 10),
                padx=14,
                pady=7,
                bordercolor=DIM_GOLD,
                command=lambda g=gid: self._reset_game_settings(g),
            ).pack(side="left")

            make_button(
                bot,
                text="▶  儲存並開始遊戲",
                bg=BTN_PRIMARY_BG,
                fg="#FFF8E8",
                activebackground=BTN_PRIMARY_HOVER,
                activeforeground="#FFFFFF",
                font=(UI_FONT, 11, "bold"),
                padx=18,
                pady=7,
                bordercolor=GOLD,
                command=lambda g=gid: self._save_and_launch(g),
            ).pack(side="right", padx=(10, 0))

            make_button(
                bot,
                text="💾 儲存設定",
                bg=BTN_BG,
                fg=GOLD,
                activebackground=PANEL_HOVER,
                activeforeground=GOLD,
                font=(UI_FONT, 11, "bold"),
                padx=18,
                pady=7,
                bordercolor=GOLD,
                command=lambda g=gid: self._save_from_ui(g, show_toast=True),
            ).pack(side="right")

        def _add_checkbox(
            self,
            parent: tk.Frame,
            var: tk.BooleanVar,
            title: str,
            desc: str,
            bg_color: str = PANEL,
        ) -> tk.Checkbutton:
            row = tk.Frame(parent, bg=bg_color)
            row.pack(fill="x", pady=3)
            cb = tk.Checkbutton(
                row,
                text=title,
                variable=var,
                bg=bg_color,
                fg=TEXT,
                selectcolor=INPUT_BG,
                activebackground=bg_color,
                activeforeground=GOLD,
                disabledforeground="#665E54",
                font=(UI_FONT, 10, "bold"),
                anchor="w",
            )
            cb.pack(fill="x")
            tk.Label(
                row,
                text=desc,
                bg=bg_color,
                fg=GREY,
                font=(UI_FONT, 9),
                anchor="w",
                wraplength=860,
                justify="left",
            ).pack(fill="x", padx=(26, 0))
            return cb

        def _load_into_ui(self, gid: str) -> None:
            cfg = self.settings[gid]
            v = self.settings_vars[gid]
            v["game_dir"].set(str(cfg.get("game_dir", "")))
            v["font_path"].set(str(cfg.get("font_path", "")))
            if GAME_META[gid]["has_title_font"]:
                v["title_font_path"].set(str(cfg.get("title_font_path", "")))
            v["mode"].set(str(cfg.get("mode", "zh")))
            v["scale"].set(str(cfg.get("scale", "4x")))
            v["fullscreen"].set(bool(cfg.get("fullscreen", False)))
            v["hud_labels"].set(bool(cfg.get("hud_labels", True)))
            v["music_device"].set(str(cfg.get("music_device", "adlib") or "adlib"))
            v["mt32_rom_dir"].set(str(cfg.get("mt32_rom_dir", "")))
            v["midi_config"].set(str(cfg.get("midi_config", "")))
            v["control_scheme"].set(str(cfg.get("control_scheme", "u7")))
            v["u7_drag"].set(bool(cfg.get("u7_drag", True)))
            v["u7_autowalk"].set(bool(cfg.get("u7_autowalk", True)))
            v["u7_dblclick"].set(bool(cfg.get("u7_dblclick", True)))
            v["hover_tooltip"].set(bool(cfg.get("hover_tooltip", True)))
            v["combat_hud"].set(bool(cfg.get("combat_hud", True)))
            v["context_menu"].set(bool(cfg.get("context_menu", True)))
            v["quick_heal"].set(bool(cfg.get("quick_heal", True)))
            v["gamepad_enabled"].set(bool(cfg.get("gamepad_enabled", True)))
            v["disable_ime_on_start"].set(bool(cfg.get("disable_ime_on_start", True)))
            v["direct_game"].set(bool(cfg.get("direct_game", False)))
            v["backup_saves"].set(bool(cfg.get("backup_saves", False)))
            v["cheat_debug_keys"].set(bool(cfg.get("cheat_debug_keys", False)))
            v["cheat_god_mode"].set(bool(cfg.get("cheat_god_mode", False)))
            v["cheat_noclip"].set(bool(cfg.get("cheat_noclip", False)))
            self._sync_u7_sub_state(gid)
            self._sync_music_sub_state(gid)
            self._update_dir_status(gid)
            self._update_mt32_status(gid)
            self._update_font_preview(gid)

        def _collect_from_ui(self, gid: str) -> dict[str, Any]:
            v = self.settings_vars[gid]
            out: dict[str, Any] = {
                "game_dir": v["game_dir"].get().strip(),
                "font_path": v["font_path"].get().strip(),
                "mode": v["mode"].get() or "zh",
                "scale": v["scale"].get() or "4x",
                "window_width": 0,
                "window_height": 0,
                "fullscreen": bool(v["fullscreen"].get()),
                "hud_labels": bool(v["hud_labels"].get()),
                "disable_ime_on_start": bool(v["disable_ime_on_start"].get()),
                "music_device": v["music_device"].get() or "adlib",
                "mt32_rom_dir": v["mt32_rom_dir"].get().strip(),
                "midi_config": v["midi_config"].get().strip(),
                "control_scheme": v["control_scheme"].get() or "u7",
                "u7_drag": bool(v["u7_drag"].get()),
                "u7_autowalk": bool(v["u7_autowalk"].get()),
                "u7_dblclick": bool(v["u7_dblclick"].get()),
                "hover_tooltip": bool(v["hover_tooltip"].get()),
                "combat_hud": bool(v["combat_hud"].get()),
                "context_menu": bool(v["context_menu"].get()),
                "quick_heal": bool(v["quick_heal"].get()),
                "gamepad_enabled": bool(v["gamepad_enabled"].get()),
                "direct_game": bool(v["direct_game"].get()),
                "backup_saves": bool(v["backup_saves"].get()),
                "cheat_debug_keys": bool(v["cheat_debug_keys"].get()),
                "cheat_god_mode": bool(v["cheat_god_mode"].get()),
                "cheat_noclip": bool(v["cheat_noclip"].get()),
            }
            if GAME_META[gid]["has_title_font"]:
                out["title_font_path"] = v["title_font_path"].get().strip()
            return out

        def _sync_u7_sub_state(self, gid: str) -> None:
            is_u7 = self.settings_vars[gid]["control_scheme"].get() == "u7"
            state = "normal" if is_u7 else "disabled"
            for cb in self.settings_widgets[gid]["u7_sub_checks"]:
                cb.configure(state=state)

        def _sync_music_sub_state(self, gid: str) -> None:
            mdev = self.settings_vars[gid]["music_device"].get()
            w = self.settings_widgets[gid]
            w["mt32_rom_entry"].configure(state="normal" if mdev == "mt32" else "disabled")
            w["midi_config_entry"].configure(state="normal" if mdev == "midi" else "disabled")
            self._update_mt32_status(gid)

        def _update_mt32_status(self, gid: str) -> None:
            mdev = self.settings_vars[gid]["music_device"].get()
            lbl = self.settings_widgets[gid]["mt32_status"]
            if mdev != "mt32":
                lbl.configure(
                    text="（選用「Roland MT-32 內建 Munt」時需要指定 MT-32 / CM-32L ROM 資料夾）",
                    fg=GREY,
                )
                return
            rom_dir = self.settings_vars[gid]["mt32_rom_dir"].get().strip()
            ok, msg = probe_mt32_rom_dir(rom_dir)
            lbl.configure(
                text=("✓ " + msg) if ok else ("⚠ " + msg),
                fg=OK_GREEN if ok else WARN_AMBER,
            )

        def _browse_mt32_rom_dir(self, gid: str) -> None:
            cur = self.settings_vars[gid]["mt32_rom_dir"].get().strip()
            init_dir = cur if cur and Path(cur).exists() else str(ROOT)
            chosen = filedialog.askdirectory(
                parent=self,
                title="選擇 MT-32 / CM-32L ROM 資料夾",
                initialdir=init_dir,
            )
            if chosen:
                self.settings_vars[gid]["mt32_rom_dir"].set(chosen)
                if self.settings_vars[gid]["music_device"].get() != "mt32":
                    self.settings_vars[gid]["music_device"].set("mt32")
                    self._sync_music_sub_state(gid)

        def _open_user_override_conf(self, gid: str) -> None:
            conf_path = ensure_user_override_conf(gid)
            if sys.platform == "win32":
                os.startfile(str(conf_path))  # type: ignore[attr-defined]
            elif sys.platform == "darwin":
                subprocess.Popen(["open", str(conf_path)])
            else:
                subprocess.Popen(["xdg-open", str(conf_path)])

        def _update_dir_status(self, gid: str) -> None:
            gdir = self.settings_vars[gid]["game_dir"].get().strip()
            ready, text, _ = probe_game_dir(gid, gdir)
            lbl = self.settings_widgets[gid]["dir_status"]
            is_verified = ready and ("已驗證" in text)
            lbl.configure(
                text=("✓ " + text) if is_verified else ("⚠ " + text),
                fg=OK_GREEN if is_verified else WARN_AMBER,
            )

        def _update_font_preview(self, gid: str) -> None:
            fpath = self.settings_vars[gid]["font_path"].get().strip()
            lbl = self.settings_widgets[gid]["font_preview"]
            sample = GAME_META[gid]["preview_sample"]
            if HAS_PIL and fpath and Path(fpath).is_file():
                try:
                    font = ImageFont.truetype(fpath, 20)
                    img = Image.new("RGB", (780, 38), (18, 14, 10))
                    draw = ImageDraw.Draw(img)
                    draw.text((4, 6), sample, font=font, fill=(232, 224, 208))
                    photo = ImageTk.PhotoImage(img)
                    lbl.configure(image=photo, text="")
                    lbl._photo_ref = photo  # type: ignore[attr-defined]
                    return
                except Exception:
                    pass
            lbl.configure(
                image="",
                text=(sample + ("（字型檔未找到，將使用預設顯示）" if fpath and not Path(fpath).is_file() else "")),
                fg=TEXT if (not fpath or Path(fpath).is_file()) else WARN_AMBER,
                font=(UI_FONT, 11),
            )

        def _browse_game_dir(self, gid: str) -> None:
            cur = self.settings_vars[gid]["game_dir"].get().strip()
            init_dir = cur if cur and Path(cur).exists() else str(ROOT)
            chosen = filedialog.askdirectory(
                parent=self,
                title=f"選擇 {GAME_META[gid]['name']} GOG 安裝資料夾",
                initialdir=init_dir,
            )
            if chosen:
                self.settings_vars[gid]["game_dir"].set(chosen)

        def _browse_font(self, gid: str, var_key: str) -> None:
            cur = self.settings_vars[gid][var_key].get().strip()
            init_dir = str(Path(cur).parent) if cur and Path(cur).parent.exists() else str(ROOT)
            chosen = filedialog.askopenfilename(
                parent=self,
                title="選擇繁體中文字型檔（TTF / OTF / TTC）",
                initialdir=init_dir,
                filetypes=[("TrueType / OpenType 字型", "*.ttf *.otf *.ttc"), ("所有檔案", "*.*")],
            )
            if chosen:
                self.settings_vars[gid][var_key].set(chosen)

        def _open_save_dir(self, gid: str) -> None:
            save_dir = ROOT / "local" / "play" / gid / GAME_META[gid]["subdir"] / "SAVEGAME"
            target = save_dir if save_dir.exists() else (ROOT / "local" / "play" / gid)
            target.mkdir(parents=True, exist_ok=True)
            if sys.platform == "win32":
                os.startfile(str(target))  # type: ignore[attr-defined]
            elif sys.platform == "darwin":
                subprocess.Popen(["open", str(target)])
            else:
                subprocess.Popen(["xdg-open", str(target)])

        def _backup_and_reset_save(self, gid: str) -> None:
            gdir = self.settings_vars[gid]["game_dir"].get().strip()
            gname = GAME_META[gid]["name"]
            if resolve_initial_savegame_source(gid, gdir) is None:
                messagebox.showerror(
                    "找不到初始存檔",
                    f"找不到《{gname}》的乾淨初始存檔資料夾（GOG 原版路徑或本機 SAVEGAME_INIT 皆不存在）。\n"
                    "請先在第一節確認 GOG 原版遊戲資料夾路徑。",
                    parent=self,
                )
                return
            ok = messagebox.askyesno(
                "確認備份並重設存檔（開新遊戲）",
                f"即將為《{gname}》重設隔離工作副本存檔，以便於標題選單點選「建立新角色」開啟全新遊戲：\n\n"
                "1. 先自動將目前存檔（與對話線索筆記）完整備份至 SAVEGAME_BACKUP_時間戳 資料夾。\n"
                "2. 再從唯讀 GOG 原版目錄還原乾淨的初始存檔（絕不修改 GOG 原版檔案）。\n\n"
                "確定要執行嗎？",
                parent=self,
            )
            if not ok:
                return
            try:
                backup_dir, _ = backup_and_reset_savegame(gid, gdir)
            except Exception as exc:
                messagebox.showerror("重設存檔失敗", str(exc), parent=self)
                return

            disabled_direct = False
            if self.settings_vars[gid]["direct_game"].get():
                self.settings_vars[gid]["direct_game"].set(False)
                self._save_from_ui(gid, show_toast=False)
                disabled_direct = True

            msg_lines = [f"已重設《{gname}》的隔離存檔！現在啟動遊戲即可於主選單點選「建立新角色」。"]
            if backup_dir is not None:
                msg_lines.append(f"\n原存檔已安全備份至：\n{backup_dir}")
            if disabled_direct:
                msg_lines.append("\n（已自動取消「略過官方標題主選單」，確保您能看到建立新角色選單。）")
            messagebox.showinfo("存檔已備份並重設", "\n".join(msg_lines), parent=self)

        def _reset_game_settings(self, gid: str) -> None:
            cur_dir = self.settings_vars[gid]["game_dir"].get().strip()
            cur_font = self.settings_vars[gid]["font_path"].get().strip()
            cur_rom = self.settings_vars[gid]["mt32_rom_dir"].get().strip()
            fresh = copy.deepcopy(DEFAULT_GAME_SETTINGS)
            fresh["game_dir"] = cur_dir
            fresh["font_path"] = cur_font
            fresh["mt32_rom_dir"] = cur_rom
            if not GAME_META[gid]["has_title_font"]:
                fresh.pop("title_font_path", None)
            self.settings[gid] = fresh
            self._load_into_ui(gid)

        def _save_from_ui(self, gid: str, show_toast: bool = False) -> None:
            self.settings[gid] = self._collect_from_ui(gid)
            save_settings(self.settings)
            if show_toast and not headless_test:
                messagebox.showinfo("設定已儲存", f"已儲存《{GAME_META[gid]['name']}》設定至 config/user_settings.json。", parent=self)

        def _save_and_launch(self, gid: str) -> None:
            self._save_from_ui(gid, show_toast=False)
            self.show_home()
            self._launch_game(gid)

        # ------------------------------------------------------------------
        # Update Checker & Auto-Update Dialog
        # ------------------------------------------------------------------
        def _show_update_banner(
            self,
            text: str,
            *,
            fg: str = GOLD,
            border: str = GOLD,
            show_action: bool = True,
        ) -> None:
            self._update_banner.configure(highlightbackground=border)
            self._update_banner_lbl.configure(text=text, fg=fg)
            self._update_banner_action.pack_forget()
            self._update_banner_dismiss.pack_forget()
            self._update_banner_dismiss.pack(side="right", padx=(6, 0))
            if show_action:
                self._update_banner_action.pack(side="right", padx=(10, 0))
            if not self._update_banner.winfo_ismapped():
                self._update_banner.pack(fill="x", padx=52, pady=(4, 2), before=self._cards_row)

        def _hide_update_banner(self) -> None:
            self._update_banner.pack_forget()

        def _on_banner_action(self) -> None:
            if self._latest_update is not None:
                self._open_update_dialog(self._latest_update, is_newer=True)
            else:
                self._start_update_check(manual=True)

        def _check_post_update_notice(self) -> None:
            res = wou_updater.consume_last_update_result()
            if not res:
                return
            st = str(res.get("status", ""))
            ver = str(res.get("version", LAUNCHER_VERSION))
            msg = str(res.get("message", ""))
            if st == "ok":
                self._show_update_banner(
                    f"✓ 已成功自動更新至 {ver}！（您的存檔、探索地圖與個人設定皆已完整保留）",
                    fg=OK_GREEN,
                    border=OK_GREEN,
                    show_action=False,
                )
            elif st == "error":
                self._show_update_banner(
                    f"⚠ 上次自動更新未完成：{msg}（可點「檢查更新」重試或手動下載）",
                    fg=WARN_AMBER,
                    border=WARN_AMBER,
                    show_action=False,
                )

        def _start_update_check(self, *, manual: bool) -> None:
            if self._checking_update:
                if manual:
                    messagebox.showinfo("檢查更新", "正在背景檢查最新版本，請稍候片刻…", parent=self)
                return
            self._checking_update = True

            def _worker() -> None:
                try:
                    info = wou_updater.check_for_updates(LAUNCHER_VERSION, force=manual)
                    err = ""
                except Exception as exc:
                    info = {}
                    err = str(exc)

                def _on_done() -> None:
                    self._checking_update = False
                    if err:
                        if manual:
                            messagebox.showwarning(
                                "無法連線檢查更新",
                                f"連線至 GitHub 檢查更新時發生錯誤：\n{err}\n\n"
                                "請確認網路連線正常，或稍後再試。",
                                parent=self,
                            )
                        return

                    cand = info.get("candidate")
                    is_newer = bool(info.get("update_available")) and isinstance(
                        cand, wou_updater.ReleaseCandidate
                    )
                    if is_newer and cand is not None:
                        self._latest_update = cand
                        self._show_update_banner(
                            f"✨ 發現新版本 {cand.version}（目前 {LAUNCHER_VERSION}，{wou_updater.format_size_mb(cand.asset_size)}）— 完整保留存檔與設定",
                            fg=GOLD,
                            border=GOLD,
                            show_action=True,
                        )
                        if manual:
                            self._open_update_dialog(cand, is_newer=True)
                    elif manual:
                        if isinstance(cand, wou_updater.ReleaseCandidate):
                            self._open_update_dialog(cand, is_newer=False)
                        else:
                            messagebox.showinfo(
                                "檢查更新",
                                f"目前版本：{LAUNCHER_VERSION}（平台：{wou_updater.detect_platform_key()}）\n"
                                "尚未在 GitHub Releases 找到對應此平台的更新套件。",
                                parent=self,
                            )

                self.after(0, _on_done)

            threading.Thread(target=_worker, daemon=True).start()

        def _open_update_dialog(
            self,
            candidate: wou_updater.ReleaseCandidate,
            *,
            is_newer: bool,
        ) -> None:
            if self._update_dialog is not None:
                try:
                    if self._update_dialog.winfo_exists():
                        self._update_dialog.lift()
                        self._update_dialog.focus_force()
                        return
                except Exception:
                    pass

            dlg = tk.Toplevel(self)
            self._update_dialog = dlg
            dlg.title("創世紀外傳 繁體中文版 — 檢查與自動更新")
            dlg.configure(bg=BG)
            dlg.transient(self)
            dlg.grab_set()
            dlg.resizable(False, False)

            dw, dh = 660, 520
            self.update_idletasks()
            rx = self.winfo_rootx() + max(0, (self.winfo_width() - dw) // 2)
            ry = self.winfo_rooty() + max(0, (self.winfo_height() - dh) // 2)
            dlg.geometry(f"{dw}x{dh}+{rx}+{ry}")

            hdr = tk.Frame(dlg, bg=PANEL, padx=20, pady=14)
            hdr.pack(fill="x")
            title_txt = (
                f"✨ 發現新版本 {candidate.version}"
                if is_newer
                else f"✓ 目前已是最新版本（{LAUNCHER_VERSION}）"
            )
            tk.Label(
                hdr,
                text=title_txt,
                bg=PANEL,
                fg=GOLD if is_newer else OK_GREEN,
                font=(UI_FONT, 15, "bold"),
                anchor="w",
            ).pack(fill="x")
            tk.Label(
                hdr,
                text=(
                    f"目前版本：{LAUNCHER_VERSION}　｜　雲端最新：{candidate.version}　｜　"
                    f"平台：{candidate.platform}（{wou_updater.format_size_mb(candidate.asset_size)}）"
                ),
                bg=PANEL,
                fg=GREY,
                font=(UI_FONT, 9),
                anchor="w",
            ).pack(fill="x", pady=(4, 0))

            body = tk.Frame(dlg, bg=BG, padx=20, pady=12)
            body.pack(fill="both", expand=True)

            tk.Label(
                body,
                text="更新說明與發布資訊：",
                bg=BG,
                fg=TEXT,
                font=(UI_FONT, 10, "bold"),
                anchor="w",
            ).pack(fill="x", pady=(0, 6))

            notes_wrap = tk.Frame(
                body,
                bg=INPUT_BG,
                highlightthickness=1,
                highlightbackground=DIM_GOLD,
            )
            notes_wrap.pack(fill="both", expand=True)
            notes_txt = tk.Text(
                notes_wrap,
                bg=INPUT_BG,
                fg=TEXT,
                font=(UI_FONT, 9),
                wrap="word",
                relief="flat",
                padx=10,
                pady=8,
                height=11,
            )
            notes_scroll = ttk.Scrollbar(
                notes_wrap,
                orient="vertical",
                command=notes_txt.yview,
                style="Wou.Vertical.TScrollbar",
            )
            notes_txt.configure(yscrollcommand=notes_scroll.set)
            notes_txt.pack(side="left", fill="both", expand=True)
            notes_scroll.pack(side="right", fill="y")

            notes_content = (candidate.release_notes or "").strip() or (
                f"套件檔名：{candidate.asset_name}\n"
                f"發布頁：{candidate.release_url}\n"
                "自動更新會先驗證 SHA-256 校驗碼，再僅覆蓋程式與譯文檔案，\n"
                "完整保留 local/ 存檔與 config/ 個人設定。"
            )
            notes_txt.insert("1.0", notes_content)
            notes_txt.configure(state="disabled")

            auto_var = tk.BooleanVar(value=self.auto_check_updates)

            def _toggle_auto_check() -> None:
                self.auto_check_updates = bool(auto_var.get())
                save_settings(self.settings, auto_check_updates=self.auto_check_updates)

            tk.Checkbutton(
                body,
                text="啟動器開啟時自動於背景檢查更新（每 6 小時最多檢查一次，離線自動略過）",
                variable=auto_var,
                command=_toggle_auto_check,
                bg=BG,
                fg=GREY,
                selectcolor=INPUT_BG,
                activebackground=BG,
                activeforeground=GOLD,
                font=(UI_FONT, 9),
                anchor="w",
            ).pack(fill="x", pady=(8, 4))

            can_auto, auto_reason = wou_updater.can_self_update()
            status_lbl = tk.Label(
                body,
                text=auto_reason if is_newer else "您可以隨時按首頁「檢查更新」手動確認新版本。",
                bg=BG,
                fg=(OK_GREEN if (is_newer and can_auto) else (WARN_AMBER if is_newer else GREY)),
                font=(UI_FONT, 9),
                anchor="w",
                wraplength=610,
                justify="left",
            )
            status_lbl.pack(fill="x", pady=(2, 4))

            pbar = ttk.Progressbar(
                body,
                orient="horizontal",
                mode="determinate",
                maximum=100,
                style="Wou.Horizontal.TProgressbar",
            )
            pbar.pack(fill="x", pady=(2, 4))

            bot = tk.Frame(dlg, bg=PANEL, padx=20, pady=12)
            bot.pack(fill="x")

            state = {"downloading": False, "cancelled": False}

            def _close_dlg() -> None:
                if state["downloading"]:
                    state["cancelled"] = True
                    status_lbl.configure(text="正在取消下載…", fg=WARN_AMBER)
                    return
                dlg.destroy()

            dlg.protocol("WM_DELETE_WINDOW", _close_dlg)

            make_button(
                bot,
                text="🌐 開啟 GitHub 下載頁",
                bg=BTN_BG,
                fg=TEXT,
                activebackground=PANEL_HOVER,
                activeforeground=GOLD,
                font=(UI_FONT, 10),
                padx=12,
                pady=6,
                bordercolor=DIM_GOLD,
                command=lambda: webbrowser.open(candidate.release_url),
            ).pack(side="left")

            close_btn = make_button(
                bot,
                text="關閉",
                bg=BTN_BG,
                fg=TEXT,
                activebackground=PANEL_HOVER,
                activeforeground=GOLD,
                font=(UI_FONT, 10),
                padx=14,
                pady=6,
                bordercolor=DIM_GOLD,
                command=_close_dlg,
            )
            close_btn.pack(side="right")

            if is_newer and can_auto:
                def _begin_auto_update() -> None:
                    if state["downloading"]:
                        return
                    if self.playing:
                        messagebox.showwarning(
                            "遊戲執行中",
                            "請先關閉執行中的遊戲視窗，再開始自動更新。",
                            parent=dlg,
                        )
                        return
                    state["downloading"] = True
                    state["cancelled"] = False
                    if hasattr(update_btn, "configure"):
                        try:
                            update_btn.configure(text="下載更新中…")
                        except Exception:
                            pass
                    if hasattr(close_btn, "configure"):
                        try:
                            close_btn.configure(text="取消下載")
                        except Exception:
                            pass

                    def _set_status(msg: str, color: str = GOLD) -> None:
                        if dlg.winfo_exists():
                            status_lbl.configure(text=msg, fg=color)

                    def _set_progress(done: int, total: int) -> None:
                        if not dlg.winfo_exists():
                            return
                        if total > 0:
                            pct = min(100.0, done * 100.0 / total)
                            pbar["value"] = pct
                            status_lbl.configure(
                                text=f"下載中… {wou_updater.format_size_mb(done)} / {wou_updater.format_size_mb(total)} ({pct:.0f}%)",
                                fg=GOLD,
                            )
                        else:
                            status_lbl.configure(
                                text=f"下載中… {wou_updater.format_size_mb(done)}",
                                fg=GOLD,
                            )

                    def _dl_worker() -> None:
                        try:
                            staged_root = wou_updater.download_and_stage_update(
                                candidate,
                                status_cb=lambda m: self.after(0, lambda msg=m: _set_status(msg)),
                                progress_cb=lambda d, t: self.after(0, lambda dd=d, tt=t: _set_progress(dd, tt)),
                                cancel_check=lambda: bool(state["cancelled"]),
                            )
                            self.after(0, lambda: _set_status("驗證通過！正在啟動更新套用程序並重啟啟動器…", OK_GREEN))
                            wou_updater.launch_detached_apply(staged_root, candidate.version)
                            self.after(350, self.destroy)
                        except InterruptedError:
                            def _on_cancel() -> None:
                                state["downloading"] = False
                                if dlg.winfo_exists():
                                    pbar["value"] = 0
                                    status_lbl.configure(text="已取消下載。", fg=GREY)
                                    try:
                                        update_btn.configure(text="⬇ 立即自動更新並重啟")
                                        close_btn.configure(text="關閉")
                                    except Exception:
                                        pass
                            self.after(0, _on_cancel)
                        except Exception as exc:
                            err_s = str(exc)

                            def _on_err() -> None:
                                state["downloading"] = False
                                if dlg.winfo_exists():
                                    pbar["value"] = 0
                                    status_lbl.configure(text=f"更新失敗：{err_s}", fg=WARN_AMBER)
                                    try:
                                        update_btn.configure(text="⬇ 立即自動更新並重啟")
                                        close_btn.configure(text="關閉")
                                    except Exception:
                                        pass
                                    messagebox.showerror(
                                        "自動更新失敗",
                                        f"更新過程發生錯誤：\n{err_s}\n\n"
                                        "您既有的遊戲與存檔未受任何影響，可重試或點「開啟 GitHub 下載頁」手動更新。",
                                        parent=dlg,
                                    )
                            self.after(0, _on_err)

                    threading.Thread(target=_dl_worker, daemon=True).start()

                update_btn = make_button(
                    bot,
                    text="⬇ 立即自動更新並重啟",
                    bg=BTN_PRIMARY_BG,
                    fg="#FFF8E8",
                    activebackground=BTN_PRIMARY_HOVER,
                    activeforeground="#FFFFFF",
                    font=(UI_FONT, 10, "bold"),
                    padx=16,
                    pady=6,
                    bordercolor=GOLD,
                    command=_begin_auto_update,
                )
                update_btn.pack(side="right", padx=(0, 10))

        # ------------------------------------------------------------------
        # Navigation & Launch
        # ------------------------------------------------------------------
        def show_home(self) -> None:
            for f in self.settings_frames.values():
                f.pack_forget()
            self.current_page = "home"
            self._refresh_home_cards()
            self.home_frame.pack(fill="both", expand=True)

        def show_settings(self, gid: str) -> None:
            if self.current_page in ("se", "md"):
                # Keep unsaved edits in memory while switching between SE/MD pages
                self.settings[self.current_page] = self._collect_from_ui(self.current_page)
            self.home_frame.pack_forget()
            for f in self.settings_frames.values():
                f.pack_forget()
            self.current_page = gid
            self._load_into_ui(gid)
            self.settings_frames[gid].pack(fill="both", expand=True)

        def _on_escape(self, _e: Any) -> None:
            if self.current_page != "home":
                self.show_home()
            else:
                self.destroy()

        def _open_readme(self) -> None:
            if README_PATH.exists():
                if sys.platform == "win32":
                    os.startfile(str(README_PATH))  # type: ignore[attr-defined]
                else:
                    webbrowser.open(README_PATH.as_uri())

        def _launch_game(self, gid: str) -> None:
            if self.playing:
                return
            cfg = self.settings[gid]
            ready, msg, _ = probe_game_dir(gid, str(cfg.get("game_dir", "")))
            if not ready:
                if messagebox.askyesno(
                    "尚未找到遊戲資料夾",
                    f"{msg}\n\n要現在開啟《{GAME_META[gid]['name']}》設定頁面指定遊戲位置嗎？",
                    parent=self,
                ):
                    self.show_settings(gid)
                return

            if str(cfg.get("music_device", "adlib")).lower() == "mt32":
                rom_ok, rom_msg = probe_mt32_rom_dir(str(cfg.get("mt32_rom_dir", "")))
                if not rom_ok:
                    if messagebox.askyesno(
                        "尚未找到 MT-32 ROM 檔案",
                        f"{rom_msg}\n\n內建 Roland MT-32 模擬需要 MT-32 或 CM-32L 的 CONTROL 與 PCM ROM 檔。\n"
                        "要現在開啟設定頁面指定 ROM 資料夾嗎？\n（選「否」將嘗試直接啟動，若找不到 ROM 會無音樂）",
                        parent=self,
                    ):
                        self.show_settings(gid)
                        return

            cmd = build_launch_command(gid, cfg)
            self.playing = True
            self.withdraw()

            def _worker() -> None:
                err_text = ""
                rc = 0
                try:
                    proc = subprocess.run(cmd, cwd=str(ROOT), capture_output=True, text=True)
                    rc = proc.returncode
                    if rc != 0:
                        err_text = (proc.stderr or proc.stdout or "").strip()
                except Exception as exc:
                    rc = -1
                    err_text = str(exc)

                def _on_done() -> None:
                    self.playing = False
                    self.deiconify()
                    self.lift()
                    self._refresh_home_cards()
                    if rc != 0 and err_text:
                        messagebox.showerror(
                            f"{GAME_META[gid]['name']} 啟動失敗 (code={rc})",
                            err_text[-1200:],
                            parent=self,
                        )

                self.after(0, _on_done)

            threading.Thread(target=_worker, daemon=True).start()

    app = WouLauncherApp()
    if headless_test:
        app.update_idletasks()
        app.show_settings("se")
        app.update_idletasks()
        app.show_settings("md")
        app.update_idletasks()
        app.show_home()
        app.update_idletasks()
        app.destroy()
        return 0
    app.mainloop()
    return 0


def main(argv: list[str] | None = None) -> int:
    args = argv if argv is not None else sys.argv[1:]
    initial = "home"
    headless = False
    for a in args:
        if a == "--settings-se":
            initial = "se"
        elif a == "--settings-md":
            initial = "md"
        elif a == "--headless-smoke":
            headless = True
    return run_gui(initial_page=initial, headless_test=headless)


if __name__ == "__main__":
    raise SystemExit(main())
