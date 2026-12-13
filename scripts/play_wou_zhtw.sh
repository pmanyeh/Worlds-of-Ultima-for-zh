#!/usr/bin/env bash
# Worlds of Ultima zh-TW High-Res Launcher for macOS / POSIX
# (0-byte modification to GOG originals; isolated local/play/{se,md} copy)

set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"

GAME=""
MODE=""
SCALE=""
WIDTH=0
HEIGHT=0
FULLSCREEN=""
HUD_LABELS=""
DISABLE_IME=""
CONTROL_SCHEME=""
U7_DRAG=""
U7_AUTOWALK=""
U7_DBLCLICK=""
HOVER_TOOLTIP=""
COMBAT_HUD=""
CONTEXT_MENU=""
QUICK_HEAL=""
GAMEPAD_ENABLED=""
TITLE_FONT_PATH=""
DIRECT_GAME=""
BACKUP_SAVES=""
CHEAT_DEBUG_KEYS=""
CHEAT_GOD_MODE=""
CHEAT_NOCLIP=""
MUSIC_DEVICE=""
MT32_ROM_DIR=""
MIDI_CONFIG=""
GAME_DIR=""
FONT_PATH=""
DOSBOX_EXE=""
WORK_DIR=""

to_bool01() {
    local val="${1:-}"
    local def="${2:-0}"
    local lc
    lc="$(printf '%s' "$val" | tr '[:upper:]' '[:lower:]' | sed 's/^[[:space:]]*//;s/[[:space:]]*$//')"
    case "$lc" in
        1|true|yes|on) echo "1" ;;
        0|false|no|off) echo "0" ;;
        *) echo "$def" ;;
    esac
}

usage() {
    cat <<'EOF'
Usage: scripts/play_wou_zhtw.sh --game <se|md> [options]

Options:
  --game <se|md>               Required: se (The Savage Empire) or md (Martian Dreams)
  --mode <zh|en>               Language mode (default: zh)
  --scale <2x|3x|4x|5x>        Resolution scale (default: 4x = 1280x800)
  --width <N> --height <N>     Explicit window size
  --fullscreen                 Launch in fullscreen mode
  --hud-labels <0|1>           HUD lever/icon Chinese labels (default: 1)
  --disable-ime <0|1>          Disable IME on launch for hotkeys (default: 1)
  --control-scheme <u7|classic> Mouse scheme (default: u7)
  --u7-drag <0|1>              U7 left-click drag (default: 1)
  --u7-autowalk <0|1>          U7 auto-walk on interact (default: 1)
  --u7-dblclick <0|1>          U7 double-click interact (default: 1)
  --hover-tooltip <0|1>        Hover tooltip & item stats (default: 1)
  --combat-hud <0|1>           Combat HP bars & damage numbers (default: 1)
  --context-menu <0|1>         Floating context menu (default: 1)
  --quick-heal <0|1>           One-key quick heal H / RT (default: 1)
  --gamepad-enabled <0|1>      Native SDL2 GameController support (default: 1)
  --direct-game                Skip SAVAGE.EXE/MARTIAN.EXE title menu, run GAME.EXE
  --backup-saves               Backup SAVEGAME before launch
  --cheat-debug-keys <0|1>     Enable official Alt+2xx debug keys (default: 0)
  --cheat-god-mode <0|1>       Party god mode (default: 0)
  --cheat-noclip <0|1>         Walk-through-walls mode (default: 0)
  --music-device <adlib|mt32|midi|none>  Music device (default: adlib)
  --mt32-rom-dir <path>        Directory with MT-32 / CM-32L ROM files
  --midi-config <str>          Optional DOSBox-X midiconfig for external MIDI
  --game-dir <path>            GOG game folder (containing SAVAGE/ or MARTIAN/)
  --font-path <path>           TTF/OTF/TTC Chinese font path
  --title-font-path <path>     Optional serif font for MD intro intertitle cards
  --dosbox-exe <path>          Explicit patched dosbox-x binary path
  --work-dir <path>            Isolated working copy directory
EOF
}

while [[ $# -gt 0 ]]; do
    case "$1" in
        --game|-g)              GAME="$(printf '%s' "$2" | tr '[:upper:]' '[:lower:]')"; shift 2 ;;
        --mode)                 MODE="$(printf '%s' "$2" | tr '[:upper:]' '[:lower:]')"; shift 2 ;;
        --scale)                SCALE="$2"; shift 2 ;;
        --width)                WIDTH="$2"; shift 2 ;;
        --height)               HEIGHT="$2"; shift 2 ;;
        --fullscreen)           FULLSCREEN="1"; shift ;;
        --no-fullscreen)        FULLSCREEN="0"; shift ;;
        --hud-labels)           HUD_LABELS="$(to_bool01 "$2" 1)"; shift 2 ;;
        --disable-ime)          DISABLE_IME="$(to_bool01 "$2" 1)"; shift 2 ;;
        --control-scheme)       CONTROL_SCHEME="$(printf '%s' "$2" | tr '[:upper:]' '[:lower:]')"; shift 2 ;;
        --u7-drag)              U7_DRAG="$(to_bool01 "$2" 1)"; shift 2 ;;
        --u7-autowalk)          U7_AUTOWALK="$(to_bool01 "$2" 1)"; shift 2 ;;
        --u7-dblclick)          U7_DBLCLICK="$(to_bool01 "$2" 1)"; shift 2 ;;
        --hover-tooltip)        HOVER_TOOLTIP="$(to_bool01 "$2" 1)"; shift 2 ;;
        --combat-hud)           COMBAT_HUD="$(to_bool01 "$2" 1)"; shift 2 ;;
        --context-menu)         CONTEXT_MENU="$(to_bool01 "$2" 1)"; shift 2 ;;
        --quick-heal)           QUICK_HEAL="$(to_bool01 "$2" 1)"; shift 2 ;;
        --gamepad-enabled)      GAMEPAD_ENABLED="$(to_bool01 "$2" 1)"; shift 2 ;;
        --title-font-path)      TITLE_FONT_PATH="$2"; shift 2 ;;
        --direct-game)          DIRECT_GAME="1"; shift ;;
        --backup-saves)         BACKUP_SAVES="1"; shift ;;
        --cheat-debug-keys)     CHEAT_DEBUG_KEYS="$(to_bool01 "$2" 0)"; shift 2 ;;
        --cheat-god-mode)       CHEAT_GOD_MODE="$(to_bool01 "$2" 0)"; shift 2 ;;
        --cheat-noclip)         CHEAT_NOCLIP="$(to_bool01 "$2" 0)"; shift 2 ;;
        --music-device)         MUSIC_DEVICE="$(printf '%s' "$2" | tr '[:upper:]' '[:lower:]')"; shift 2 ;;
        --mt32-rom-dir)         MT32_ROM_DIR="$2"; shift 2 ;;
        --midi-config)          MIDI_CONFIG="$2"; shift 2 ;;
        --game-dir)             GAME_DIR="$2"; shift 2 ;;
        --font-path)            FONT_PATH="$2"; shift 2 ;;
        --dosbox-exe)           DOSBOX_EXE="$2"; shift 2 ;;
        --work-dir)             WORK_DIR="$2"; shift 2 ;;
        -h|--help)              usage; exit 0 ;;
        *)
            echo "[ERROR] Unknown option: $1" >&2
            usage >&2
            exit 1
            ;;
    esac
done

if [[ "$GAME" != "se" && "$GAME" != "md" ]]; then
    echo "[ERROR] --game must be 'se' or 'md'." >&2
    usage >&2
    exit 1
fi

# Known GOG EXE SHA-256 allowlist (Route A: 0 bytes modified)
if [[ "$GAME" == "se" ]]; then
    SUBDIR="SAVAGE"
    CONFIG_FILE="CONFIG.SE"
    GAME_EXE="GAME.EXE"
    GAME_SHA256="19d1b76efdd14b70122d99b74243e37456602a34f8123644a37c2f0ef0ff2122"
    LAUNCH_EXE="SAVAGE.EXE"
    LAUNCH_SHA256="764e75a02eb904b5a954706e6fb02c61f29d7f248e8f6dfcc6cbce3be3d5a90e"
    GAME_TITLE="The Savage Empire (SE)"
    LOCAL_DIR_KEY="gog_se_dir"
    DEFAULT_GOG_NAME="The Savage Empire"
else
    SUBDIR="MARTIAN"
    CONFIG_FILE="CONFIG.MD"
    GAME_EXE="GAME.EXE"
    GAME_SHA256="c96758de1fb64ed223ca818762c82039d9420adca1a9d6a06a95ee9c515df8f3"
    LAUNCH_EXE="MARTIAN.EXE"
    LAUNCH_SHA256="15e781a05d2db61cfc72e6ae5c8d84e16767efd6c0300b2bded69d444828c38c"
    GAME_TITLE="Martian Dreams (MD)"
    LOCAL_DIR_KEY="gog_md_dir"
    DEFAULT_GOG_NAME="Martian Dreams"
fi

# 1. Load optional config/local.json and config/user_settings.json (via python3 if available)
CFG_MODE=""
CFG_SCALE=""
CFG_WIDTH=0
CFG_HEIGHT=0
CFG_FULLSCREEN=""
CFG_HUD_LABELS=""
CFG_DISABLE_IME=""
CFG_CONTROL_SCHEME=""
CFG_U7_DRAG=""
CFG_U7_AUTOWALK=""
CFG_U7_DBLCLICK=""
CFG_HOVER_TOOLTIP=""
CFG_COMBAT_HUD=""
CFG_CONTEXT_MENU=""
CFG_QUICK_HEAL=""
CFG_GAMEPAD_ENABLED=""
CFG_DIRECT_GAME=""
CFG_BACKUP_SAVES=""
CFG_CHEAT_DEBUG_KEYS=""
CFG_CHEAT_GOD_MODE=""
CFG_CHEAT_NOCLIP=""
CFG_MUSIC_DEVICE=""
CFG_MT32_ROM_DIR=""
CFG_MIDI_CONFIG=""
CFG_GAME_DIR=""
CFG_FONT_PATH=""
CFG_TITLE_FONT_PATH=""
LOCAL_GOG_DIR=""
LOCAL_FONT_PATH=""
LOCAL_MT32_ROM_DIR=""

CFG_PY=""
if [[ -x "$ROOT/python/bin/python3" ]]; then
    CFG_PY="$ROOT/python/bin/python3"
elif command -v python3 >/dev/null 2>&1; then
    CFG_PY="$(command -v python3)"
fi
if [[ -n "$CFG_PY" ]]; then
    eval "$("$CFG_PY" - "$ROOT" "$GAME" "$LOCAL_DIR_KEY" <<'PYEOF'
import json, shlex, sys
from pathlib import Path

root = Path(sys.argv[1])
gid = sys.argv[2]
lkey = sys.argv[3]

def load(p: Path):
    if not p.is_file():
        return {}
    try:
        d = json.loads(p.read_text(encoding="utf-8"))
        return d if isinstance(d, dict) else {}
    except Exception:
        return {}

local_cfg = load(root / "config" / "local.json")
user_cfg = load(root / "config" / "user_settings.json")
gcfg = user_cfg.get("games", {}).get(gid, {}) if isinstance(user_cfg.get("games"), dict) else user_cfg
if not isinstance(gcfg, dict):
    gcfg = {}

def b01(k):
    if k not in gcfg:
        return ""
    return "1" if bool(gcfg[k]) else "0"

def s(k):
    v = gcfg.get(k, "")
    return "" if v is None else str(v)

out = {
    "CFG_MODE": s("mode").lower(),
    "CFG_SCALE": s("scale"),
    "CFG_WIDTH": str(int(gcfg.get("window_width", 0) or 0)),
    "CFG_HEIGHT": str(int(gcfg.get("window_height", 0) or 0)),
    "CFG_FULLSCREEN": b01("fullscreen"),
    "CFG_HUD_LABELS": b01("hud_labels"),
    "CFG_DISABLE_IME": b01("disable_ime_on_start"),
    "CFG_CONTROL_SCHEME": s("control_scheme").lower(),
    "CFG_U7_DRAG": b01("u7_drag"),
    "CFG_U7_AUTOWALK": b01("u7_autowalk"),
    "CFG_U7_DBLCLICK": b01("u7_dblclick"),
    "CFG_HOVER_TOOLTIP": b01("hover_tooltip"),
    "CFG_COMBAT_HUD": b01("combat_hud"),
    "CFG_CONTEXT_MENU": b01("context_menu"),
    "CFG_QUICK_HEAL": b01("quick_heal"),
    "CFG_GAMEPAD_ENABLED": b01("gamepad_enabled"),
    "CFG_DIRECT_GAME": b01("direct_game"),
    "CFG_BACKUP_SAVES": b01("backup_saves"),
    "CFG_CHEAT_DEBUG_KEYS": b01("cheat_debug_keys"),
    "CFG_CHEAT_GOD_MODE": b01("cheat_god_mode"),
    "CFG_CHEAT_NOCLIP": b01("cheat_noclip"),
    "CFG_MUSIC_DEVICE": s("music_device").lower(),
    "CFG_MT32_ROM_DIR": s("mt32_rom_dir"),
    "CFG_MIDI_CONFIG": s("midi_config"),
    "CFG_GAME_DIR": s("game_dir"),
    "CFG_FONT_PATH": s("font_path"),
    "CFG_TITLE_FONT_PATH": s("title_font_path"),
    "LOCAL_GOG_DIR": str(local_cfg.get(lkey, "") or ""),
    "LOCAL_FONT_PATH": str(local_cfg.get("font_path", "") or ""),
    "LOCAL_MT32_ROM_DIR": str(local_cfg.get("mt32_rom_dir", "") or ""),
}
for k, v in out.items():
    print(f"{k}={shlex.quote(v)}")
PYEOF
)"
fi

# Merge CLI > user_settings.json > defaults
MODE="${MODE:-${CFG_MODE:-zh}}"
[[ "$MODE" != "zh" && "$MODE" != "en" ]] && MODE="zh"
SCALE="${SCALE:-${CFG_SCALE:-4x}}"
[[ "$WIDTH" -le 0 && "$CFG_WIDTH" -gt 0 ]] && WIDTH="$CFG_WIDTH"
[[ "$HEIGHT" -le 0 && "$CFG_HEIGHT" -gt 0 ]] && HEIGHT="$CFG_HEIGHT"
FULLSCREEN="${FULLSCREEN:-${CFG_FULLSCREEN:-0}}"
HUD_LABELS="${HUD_LABELS:-${CFG_HUD_LABELS:-1}}"
DISABLE_IME="${DISABLE_IME:-${CFG_DISABLE_IME:-1}}"
CONTROL_SCHEME="${CONTROL_SCHEME:-${CFG_CONTROL_SCHEME:-u7}}"
[[ "$CONTROL_SCHEME" != "u7" && "$CONTROL_SCHEME" != "classic" ]] && CONTROL_SCHEME="u7"
U7_DRAG="${U7_DRAG:-${CFG_U7_DRAG:-1}}"
U7_AUTOWALK="${U7_AUTOWALK:-${CFG_U7_AUTOWALK:-1}}"
U7_DBLCLICK="${U7_DBLCLICK:-${CFG_U7_DBLCLICK:-1}}"
HOVER_TOOLTIP="${HOVER_TOOLTIP:-${CFG_HOVER_TOOLTIP:-1}}"
COMBAT_HUD="${COMBAT_HUD:-${CFG_COMBAT_HUD:-1}}"
CONTEXT_MENU="${CONTEXT_MENU:-${CFG_CONTEXT_MENU:-1}}"
QUICK_HEAL="${QUICK_HEAL:-${CFG_QUICK_HEAL:-1}}"
GAMEPAD_ENABLED="${GAMEPAD_ENABLED:-${CFG_GAMEPAD_ENABLED:-1}}"
DIRECT_GAME="${DIRECT_GAME:-${CFG_DIRECT_GAME:-0}}"
BACKUP_SAVES="${BACKUP_SAVES:-${CFG_BACKUP_SAVES:-0}}"
CHEAT_DEBUG_KEYS="${CHEAT_DEBUG_KEYS:-${CFG_CHEAT_DEBUG_KEYS:-0}}"
CHEAT_GOD_MODE="${CHEAT_GOD_MODE:-${CFG_CHEAT_GOD_MODE:-0}}"
CHEAT_NOCLIP="${CHEAT_NOCLIP:-${CFG_CHEAT_NOCLIP:-0}}"
MUSIC_DEVICE="${MUSIC_DEVICE:-${CFG_MUSIC_DEVICE:-adlib}}"
case "$MUSIC_DEVICE" in
    adlib|mt32|midi|none) ;;
    *) MUSIC_DEVICE="adlib" ;;
esac
MT32_ROM_DIR="${MT32_ROM_DIR:-${CFG_MT32_ROM_DIR:-$LOCAL_MT32_ROM_DIR}}"
if [[ -z "$MT32_ROM_DIR" && -d "$ROOT/local/mt32-roms" ]]; then
    MT32_ROM_DIR="$ROOT/local/mt32-roms"
fi
MIDI_CONFIG="${MIDI_CONFIG:-$CFG_MIDI_CONFIG}"
GAME_DIR="${GAME_DIR:-${CFG_GAME_DIR:-$LOCAL_GOG_DIR}}"
FONT_PATH="${FONT_PATH:-${CFG_FONT_PATH:-$LOCAL_FONT_PATH}}"
TITLE_FONT_PATH="${TITLE_FONT_PATH:-$CFG_TITLE_FONT_PATH}"

# 2. Resolve GOG game directory
# If user explicitly supplied a macOS .app bundle (via --game-dir or config/local.json),
# map it to its embedded Contents/Resources/game folder.
GAME_DIR="${GAME_DIR%/}"
if [[ "$GAME_DIR" == *.app && -d "$GAME_DIR/Contents/Resources/game" ]]; then
    GAME_DIR="$GAME_DIR/Contents/Resources/game"
fi
# A candidate only counts when it actually contains $SUBDIR/ (e.g. ~/Games/MARTIAN),
# so a generic folder like ~/Games is not picked by mistake.
# The GOG macOS install is an .app bundle with the DOS files in Contents/Resources/game/
# (e.g. "/Applications/Worlds of Ultima™  The Savage Empire.app"), so look there first.
lc_subdir="$(printf '%s' "$SUBDIR" | tr '[:upper:]' '[:lower:]')"
lc_exe="$(printf '%s' "$GAME_EXE" | tr '[:upper:]' '[:lower:]')"
if [[ -z "$GAME_DIR" ]]; then
    for app in /Applications/*.app "$HOME/Applications"/*.app; do
        game_root="$app/Contents/Resources/game"
        if [[ -f "$game_root/$SUBDIR/$GAME_EXE" || -f "$game_root/$SUBDIR/$lc_exe" || -f "$game_root/$lc_subdir/$GAME_EXE" || -f "$game_root/$lc_subdir/$lc_exe" ]]; then
            GAME_DIR="$game_root"
            break
        fi
    done
fi
if [[ -z "$GAME_DIR" ]]; then
    for cand in \
        "$HOME/GOG Games/$DEFAULT_GOG_NAME" \
        "$HOME/Games/$DEFAULT_GOG_NAME" \
        "$HOME/Games/Heroic/$DEFAULT_GOG_NAME" \
        "/Applications/$DEFAULT_GOG_NAME" \
        "$HOME/GOG Games" \
        "$HOME/Games" \
        "$HOME/Games/Heroic" \
        "$(dirname "$ROOT")"
    do
        if [[ -d "$cand/$SUBDIR" || -d "$cand/$lc_subdir" ]]; then
            GAME_DIR="$cand"
            break
        fi
    done
fi

# 3. Resolve patched DOSBox-X binary
if [[ -z "$DOSBOX_EXE" ]]; then
    for cand in \
        "$ROOT/dosbox-x/dosbox-x" \
        "$ROOT/dosbox-x/dosbox-x.app/Contents/MacOS/dosbox-x" \
        "$ROOT/build/dosbox-x-wou/src/dosbox-x"
    do
        if [[ -x "$cand" ]]; then
            DOSBOX_EXE="$cand"
            break
        fi
    done
fi
if [[ -z "$DOSBOX_EXE" || ! -x "$DOSBOX_EXE" ]]; then
    echo "[ERROR] 找不到已修補的 dosbox-x 執行檔。" >&2
    echo "請確認 dosbox-x/dosbox-x 存在並具執行權限（可執行 chmod +x dosbox-x/dosbox-x）。" >&2
    exit 3
fi

# 4. Resolve Traditional Chinese font
if [[ "$MODE" == "zh" ]]; then
    if [[ -z "$FONT_PATH" || ! -f "$FONT_PATH" ]]; then
        for cand in \
            "$ROOT/fonts/jf-openhuninn-2.1.ttf" \
            "/Library/Fonts/NotoSansTC-VF.ttf" \
            "/System/Library/Fonts/PingFang.ttc" \
            "/System/Library/Fonts/STHeiti Medium.ttc" \
            "/usr/share/fonts/opentype/noto/NotoSansCJK-Regular.ttc" \
            "/usr/share/fonts/noto-cjk/NotoSansCJK-Regular.ttc" \
            "/usr/share/fonts/truetype/noto/NotoSansTC-Regular.ttf" \
            "/usr/share/fonts/truetype/wqy/wqy-zenhei.ttc"
        do
            if [[ -f "$cand" ]]; then
                FONT_PATH="$cand"
                break
            fi
        done
    fi
    if [[ -z "$FONT_PATH" || ! -f "$FONT_PATH" ]]; then
        echo "[ERROR] 找不到繁體中文字型檔（建議放置 fonts/jf-openhuninn-2.1.ttf）。" >&2
        exit 4
    fi
fi

# Helper: find subdirectory case-insensitively (e.g. SAVAGE or savage)
find_subdir_ci() {
    local base="$1"
    local name="$2"
    if [[ -d "$base/$name" ]]; then
        echo "$base/$name"
        return 0
    fi
    local lc
    lc="$(printf '%s' "$name" | tr '[:upper:]' '[:lower:]')"
    if [[ -d "$base/$lc" ]]; then
        echo "$base/$lc"
        return 0
    fi
    if [[ "$(basename "$base" | tr '[:lower:]' '[:upper:]')" == "$name" ]]; then
        echo "$base"
        return 0
    fi
    return 1
}

find_file_ci() {
    local dir="$1"
    local name="$2"
    if [[ -f "$dir/$name" ]]; then
        echo "$dir/$name"
        return 0
    fi
    local lc
    lc="$(printf '%s' "$name" | tr '[:upper:]' '[:lower:]')"
    if [[ -f "$dir/$lc" ]]; then
        echo "$dir/$lc"
        return 0
    fi
    return 1
}

sha256_of() {
    if command -v shasum >/dev/null 2>&1; then
        shasum -a 256 "$1" | awk '{print tolower($1)}'
    else
        sha256sum "$1" | awk '{print tolower($1)}'
    fi
}

test_exe_sha256() {
    local dir="$1"
    local name="$2"
    local expected="$3"
    local found
    found="$(find_file_ci "$dir" "$name" || true)"
    if [[ -z "$found" || ! -f "$found" ]]; then
        return 1
    fi
    local actual
    actual="$(sha256_of "$found")"
    [[ "$actual" == "$expected" ]]
}

sync_isolated_work_copy() {
    local src_sub="$1"
    local work_sub="$2"
    local work_dir="$3"
    mkdir -p "$work_dir" "$work_sub"
    local item base upper existing
    for item in "$src_sub"/*; do
        [[ -e "$item" ]] || continue
        base="$(basename "$item")"
        upper="$(printf '%s' "$base" | tr '[:lower:]' '[:upper:]')"
        if [[ "$upper" == "SAVEGAME" ]]; then
            continue
        fi
        existing="$(find_file_ci "$work_sub" "$base" || true)"
        if [[ -n "$existing" && "$existing" != "$work_sub/$base" ]]; then
            rm -f "$existing"
        fi
        rm -rf "$work_sub/$base"
        cp -R "$item" "$work_sub/$base"
    done
    local init_save_src work_save_dst init_save_dst
    init_save_src="$(find_subdir_ci "$src_sub" "SAVEGAME" || true)"
    work_save_dst="$(find_subdir_ci "$work_sub" "SAVEGAME" || true)"
    if [[ -n "$init_save_src" && -z "$work_save_dst" ]]; then
        cp -R "$init_save_src" "$work_sub/SAVEGAME"
    fi
    init_save_dst="$work_dir/SAVEGAME_INIT"
    if [[ -n "$init_save_src" && ! -d "$init_save_dst" ]]; then
        cp -R "$init_save_src" "$init_save_dst"
    fi
}

# 5. Prepare isolated player working copy (NEVER touches GOG originals)
WORK_DIR="${WORK_DIR:-$ROOT/local/play/$GAME}"
WORK_SUB="$WORK_DIR/$SUBDIR"

NEEDS_INIT="0"
if ! find_file_ci "$WORK_SUB" "$GAME_EXE" >/dev/null 2>&1; then
    NEEDS_INIT="1"
elif [[ "$DIRECT_GAME" != "1" ]] && ! find_file_ci "$WORK_SUB" "$LAUNCH_EXE" >/dev/null 2>&1; then
    NEEDS_INIT="1"
fi

if [[ "$NEEDS_INIT" == "1" ]]; then
    if [[ -z "$GAME_DIR" || ! -e "$GAME_DIR" ]]; then
        echo "[ERROR] 找不到《${GAME_TITLE}》的 GOG 原版遊戲資料夾。" >&2
        echo "請在啟動器點「遊戲設定」指定解壓後的 GOG 資料夾（內含 $SUBDIR/），" >&2
        echo "或複製 config/local.example.json 為 config/local.json 並設定 ${LOCAL_DIR_KEY}。" >&2
        exit 2
    fi

    SRC_SUB=""
    if [[ -d "$GAME_DIR" ]]; then
        SRC_SUB="$(find_subdir_ci "$GAME_DIR" "$SUBDIR" || true)"
    fi

    # Convenience for macOS: if user passed a GOG Windows Inno Setup installer (.exe) and innoextract is installed
    if [[ -z "$SRC_SUB" && -f "$GAME_DIR" && "${GAME_DIR##*.}" == "exe" ]]; then
        if command -v innoextract >/dev/null 2>&1; then
            echo "[INIT] 偵測到 GOG 安裝檔，使用 innoextract 自動解壓至隔離目錄..."
            EXTRACT_TMP="$WORK_DIR/_inno_tmp"
            rm -rf "$EXTRACT_TMP"
            mkdir -p "$EXTRACT_TMP"
            innoextract -s -d "$EXTRACT_TMP" "$GAME_DIR"
            SRC_SUB="$(find "$EXTRACT_TMP" -maxdepth 3 -type d -iname "$SUBDIR" | head -n 1 || true)"
        else
            echo "[ERROR] 偵測到 GOG Windows 安裝檔 (.exe)，但系統未安裝 innoextract。" >&2
            echo "請先在終端機執行：brew install innoextract" >&2
            echo "再執行：innoextract \"$GAME_DIR\" 並指定解壓後的資料夾。" >&2
            exit 2
        fi
    fi

    if [[ -z "$SRC_SUB" || ! -d "$SRC_SUB" ]]; then
        echo "[ERROR] 在指定目錄中找不到 $SUBDIR 子資料夾：$GAME_DIR" >&2
        echo "提醒：GOG 下載的 Windows 安裝檔 (.exe) 可先用 Homebrew 的 innoextract 解壓，再指定內含 $SUBDIR 的資料夾。" >&2
        exit 2
    fi

    echo "[INIT] 建立乾淨的隔離工作副本（絕不修改 GOG 原版資料夾）：$WORK_DIR"
    sync_isolated_work_copy "$SRC_SUB" "$WORK_SUB" "$WORK_DIR"
    rm -rf "$WORK_DIR/_inno_tmp"
elif [[ "$MODE" == "zh" ]]; then
    WORK_OK="1"
    if ! test_exe_sha256 "$WORK_SUB" "$GAME_EXE" "$GAME_SHA256"; then
        WORK_OK="0"
    elif [[ "$DIRECT_GAME" != "1" ]] && ! test_exe_sha256 "$WORK_SUB" "$LAUNCH_EXE" "$LAUNCH_SHA256"; then
        WORK_OK="0"
    fi
    if [[ "$WORK_OK" == "0" && -n "$GAME_DIR" && -d "$GAME_DIR" ]]; then
        SRC_SUB="$(find_subdir_ci "$GAME_DIR" "$SUBDIR" || true)"
        if [[ -n "$SRC_SUB" && -d "$SRC_SUB" ]]; then
            SRC_OK="1"
            if ! test_exe_sha256 "$SRC_SUB" "$GAME_EXE" "$GAME_SHA256"; then
                SRC_OK="0"
            elif [[ "$DIRECT_GAME" != "1" ]] && ! test_exe_sha256 "$SRC_SUB" "$LAUNCH_EXE" "$LAUNCH_SHA256"; then
                SRC_OK="0"
            fi
            if [[ "$SRC_OK" == "1" ]]; then
                echo "[SYNC] 偵測到隔離副本執行檔雜湊不符，正在從已驗證的 GOG 目錄重新同步（保留 SAVEGAME）：$WORK_DIR"
                sync_isolated_work_copy "$SRC_SUB" "$WORK_SUB" "$WORK_DIR"
            fi
        fi
    fi
fi

# 6. Verify EXE SHA-256 (Version Guard) - check both launcher EXE and GAME.EXE
if [[ "$DIRECT_GAME" == "1" ]]; then
    EXE_NAME="$GAME_EXE"
else
    EXE_NAME="$LAUNCH_EXE"
fi

verify_work_exe() {
    local check_name="$1"
    local expected_sha="$2"
    local target_exe_path
    target_exe_path="$(find_file_ci "$WORK_SUB" "$check_name" || true)"
    if [[ -z "$target_exe_path" || ! -f "$target_exe_path" ]]; then
        echo "[ERROR] 隔離副本中找不到執行檔：$WORK_SUB/$check_name" >&2
        exit 5
    fi
    local actual_sha
    actual_sha="$(sha256_of "$target_exe_path")"
    if [[ "$actual_sha" != "$expected_sha" ]]; then
        echo "[REJECT] 不支援或已遭修改的 ${check_name}（SHA-256 不吻合）：" >&2
        echo "  Path    : $target_exe_path" >&2
        echo "  Expected: $expected_sha" >&2
        echo "  Actual  : $actual_sha" >&2
        echo "為確保安全，拒絕掛載未知執行檔。請在設定頁確認 GOG 目錄，或加 --mode en 以純原版英文啟動。" >&2
        if [[ "$MODE" == "zh" ]]; then
            exit 6
        fi
    fi
}

if [[ "$DIRECT_GAME" != "1" ]]; then
    verify_work_exe "$LAUNCH_EXE" "$LAUNCH_SHA256"
fi
verify_work_exe "$GAME_EXE" "$GAME_SHA256"

# 7. Optional timestamped SAVEGAME backup
SAVE_DIR="$(find_subdir_ci "$WORK_SUB" "SAVEGAME" || true)"
if [[ "$BACKUP_SAVES" == "1" && -n "$SAVE_DIR" && -d "$SAVE_DIR" ]]; then
    STAMP="$(date +%Y%m%d_%H%M%S)"
    BACKUP_DEST="$WORK_DIR/SAVEGAME_BACKUP_$STAMP"
    cp -R "$SAVE_DIR" "$BACKUP_DEST"
    echo "[BACKUP] 已備份存檔至：$BACKUP_DEST"
fi

# 8. Resolve window resolution, scaler & output backend
case "$SCALE" in
    2x) DEF_W=640;  DEF_H=400;  SCALER="normal2x";        OUT_BACKEND="surface" ;;
    3x) DEF_W=960;  DEF_H=600;  SCALER="normal2x forced"; OUT_BACKEND="opengl"  ;;
    5x) DEF_W=1600; DEF_H=1000; SCALER="normal2x forced"; OUT_BACKEND="opengl"  ;;
    *)  DEF_W=1280; DEF_H=800;  SCALER="normal2x forced"; OUT_BACKEND="surface"; SCALE="4x" ;;
esac

FINAL_W="$DEF_W"
FINAL_H="$DEF_H"
[[ "$WIDTH" -gt 0 ]] && FINAL_W="$WIDTH"
[[ "$HEIGHT" -gt 0 ]] && FINAL_H="$HEIGHT"

if [[ "$FULLSCREEN" == "1" || "$FINAL_W" -ne "$DEF_W" || "$FINAL_H" -ne "$DEF_H" ]]; then
    OUT_BACKEND="opengl"
    if [[ "$FINAL_W" -ge 960 ]]; then
        SCALER="normal2x forced"
    fi
fi

if [[ "$OUT_BACKEND" == "surface" ]]; then
    WIN_RES="original"
else
    WIN_RES="${FINAL_W}x${FINAL_H}"
fi
FS_STR="false"; [[ "$FULLSCREEN" == "1" ]] && FS_STR="true"
IME_STR="true"; [[ "$DISABLE_IME" == "1" ]] && IME_STR="false"

CONF_PATH="$WORK_DIR/play_${GAME}_${MODE}_${SCALE}.conf"
OVERRIDE_CONF="$WORK_DIR/user_override.conf"
HAS_CUSTOM_MIDI_OVERRIDE="0"
if [[ -f "$OVERRIDE_CONF" ]]; then
    if grep -Eiq '^[[:space:]]*mididevice[[:space:]]*=[[:space:]]*[^[:space:]]+' "$OVERRIDE_CONF" && \
       ! grep -Eiq '^[[:space:]]*mididevice[[:space:]]*=[[:space:]]*none[[:space:]]*$' "$OVERRIDE_CONF"; then
        HAS_CUSTOM_MIDI_OVERRIDE="1"
    fi
fi

# Sync isolated CONFIG.SE / CONFIG.MD music driver (never touches GOG original dir).
# Note: MD's MARTIAN.EXE invokes GAME.EXE with zero CLI args, so CONFIG.MD is required
# for both title menu and main game to use Roland MT-32 / AdLib consistently.
WORK_GAME_CFG="$(find_file_ci "$WORK_SUB" "$CONFIG_FILE" || true)"
[[ -z "$WORK_GAME_CFG" ]] && WORK_GAME_CFG="$WORK_SUB/$CONFIG_FILE"
if [[ "$MUSIC_DEVICE" == "mt32" || "$MUSIC_DEVICE" == "midi" ]]; then
    printf 'v m r330 \r\n' >"$WORK_GAME_CFG"
elif [[ "$MUSIC_DEVICE" == "none" ]]; then
    printf 'v m n \r\n' >"$WORK_GAME_CFG"
elif [[ "$HAS_CUSTOM_MIDI_OVERRIDE" != "1" ]]; then
    printf 'v m a388 \r\n' >"$WORK_GAME_CFG"
fi

MIDI_SECTION="[midi]
mpu401=intelligent"
if [[ "$MUSIC_DEVICE" == "mt32" ]]; then
    MIDI_SECTION="${MIDI_SECTION}
mididevice=mt32"
    if [[ -n "$MT32_ROM_DIR" ]]; then
        MIDI_SECTION="${MIDI_SECTION}
mt32.romdir=${MT32_ROM_DIR}"
    fi
    MIDI_SECTION="${MIDI_SECTION}
mt32.thread=true"
elif [[ "$MUSIC_DEVICE" == "midi" ]]; then
    MIDI_SECTION="${MIDI_SECTION}
mididevice=default"
    if [[ -n "$MIDI_CONFIG" ]]; then
        MIDI_SECTION="${MIDI_SECTION}
midiconfig=${MIDI_CONFIG}"
    fi
else
    MIDI_SECTION="${MIDI_SECTION}
mididevice=default"
fi

LOG_DIR="$ROOT/local/logs"
mkdir -p "$LOG_DIR"
WOU_LOG_PATH="$LOG_DIR/wou_zh_${GAME}.log"

cat >"$CONF_PATH" <<EOF
# Auto-generated on each launch by play_wou_zhtw.sh -- DO NOT EDIT THIS FILE DIRECTLY.
# To add persistent custom DOSBox-X settings (e.g. [midi], [mixer], [sblaster]), create:
#   user_override.conf  (in this same folder)

[sdl]
output=$OUT_BACKEND
fullscreen=$FS_STR
fullresolution=desktop
windowresolution=$WIN_RES
autolock=false

[dosbox]
machine=svga_s3
memsize=16
ime=$IME_STR

[dos]
int33 hide host cursor when polling=true

[render]
aspect=false
scaler=$SCALER

[cpu]
core=normal
cycles=6000

[mixer]
nosound=false

$MIDI_SECTION

[autoexec]
mount c "$WORK_DIR"
c:
cd \\$SUBDIR
$EXE_NAME
EOF

# 9. Export WOU_ZH environment variables and launch
export WOU_ZH_ENABLED="0"; [[ "$MODE" == "zh" ]] && export WOU_ZH_ENABLED="1"
export WOU_ZH_FONT="$FONT_PATH"
export WOU_ZH_PACK_SE="$ROOT/translations/se/wou_zhtw.woupack"
export WOU_ZH_PACK_MD="$ROOT/translations/md/wou_zhtw.woupack"
export WOU_ZH_HUD_LABELS="$HUD_LABELS"
export WOU_ZH_DISABLE_IME="$DISABLE_IME"
export WOU_ZH_CONTROL_SCHEME="$CONTROL_SCHEME"
export WOU_ZH_U7_DRAG="$U7_DRAG"
export WOU_ZH_U7_AUTOWALK="$U7_AUTOWALK"
export WOU_ZH_U7_DBLCLICK="$U7_DBLCLICK"
export WOU_ZH_HOVER_TOOLTIP="$HOVER_TOOLTIP"
export WOU_ZH_COMBAT_HUD="$COMBAT_HUD"
export WOU_ZH_CONTEXT_MENU="$CONTEXT_MENU"
export WOU_ZH_QUICK_HEAL="$QUICK_HEAL"
export WOU_ZH_GAMEPAD="$GAMEPAD_ENABLED"
export WOU_ZH_CHEAT_DEBUG_KEYS="$CHEAT_DEBUG_KEYS"
export WOU_ZH_CHEAT_GOD_MODE="$CHEAT_GOD_MODE"
export WOU_ZH_CHEAT_NOCLIP="$CHEAT_NOCLIP"
if [[ -n "$TITLE_FONT_PATH" && -f "$TITLE_FONT_PATH" ]]; then
    export WOU_ZH_TITLE_FONT="$TITLE_FONT_PATH"
else
    unset WOU_ZH_TITLE_FONT || true
fi
export WOU_ZH_LOG="$WOU_LOG_PATH"
export WOU_ZH_WORK_DIR="$WORK_DIR"

echo "[LAUNCH] $GAME_TITLE | Mode=$MODE | Scale=$SCALE (${FINAL_W}x${FINAL_H}, $OUT_BACKEND) | Fullscreen=$FS_STR | Control=$CONTROL_SCHEME | Music=$MUSIC_DEVICE"
echo "[LAUNCH] WorkDir: $WORK_DIR | Exec: $EXE_NAME"
echo "[LAUNCH] DOSBox-X: $DOSBOX_EXE"

DOSBOX_ARGS=(-conf "$CONF_PATH")
if [[ -f "$OVERRIDE_CONF" ]]; then
    echo "[LAUNCH] User override: $OVERRIDE_CONF"
    DOSBOX_ARGS+=(-conf "$OVERRIDE_CONF")
fi

DOSBOX_LIBS_DIR="$(dirname "$DOSBOX_EXE")/libs"
if [[ -d "$DOSBOX_LIBS_DIR" ]]; then
    if [[ "$(uname -s)" == "Darwin" ]]; then
        export DYLD_FALLBACK_LIBRARY_PATH="$DOSBOX_LIBS_DIR:${DYLD_FALLBACK_LIBRARY_PATH:-}"
        if [[ -f "$DOSBOX_LIBS_DIR/libSDL3.0.dylib" ]]; then
            export SDL2COMPAT_SDL3_LIBRARY="$DOSBOX_LIBS_DIR/libSDL3.0.dylib"
        fi
    else
        export LD_LIBRARY_PATH="$DOSBOX_LIBS_DIR:${LD_LIBRARY_PATH:-}"
    fi
fi

set +e
"$DOSBOX_EXE" "${DOSBOX_ARGS[@]}" -exit
RC=$?
set -e

if [[ $RC -ne 0 && "$(uname -s)" == "Darwin" ]]; then
    echo "" >&2
    echo "[提示] 若 macOS 顯示「無法打開」或安全性阻擋，請在終端機進入本資料夾後執行一次：" >&2
    echo "       xattr -cr \"$ROOT\"" >&2
fi
exit "$RC"
