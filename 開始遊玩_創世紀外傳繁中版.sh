#!/usr/bin/env bash
# Worlds of Ultima Traditional Chinese Front-Page Launcher (Linux Root Entrypoint)
# 優先使用發行包內附免安裝 Python 3.12 + Tk 開啟圖形化啟動器；若無 Tk 則退回終端機互動選單

set -euo pipefail
DIR="$(cd "$(dirname "$0")" && pwd)"
cd "$DIR"

# Find a Python 3 interpreter with working tkinter support
unset PYTHONPATH PYTHONHOME
PY_BIN=""
for cand in \
    "$DIR/python/bin/python3" \
    "$(command -v python3 2>/dev/null || true)"
do
    if [[ -n "$cand" && -x "$cand" ]]; then
        if "$cand" -c "import tkinter" >/dev/null 2>&1; then
            PY_BIN="$cand"
            break
        fi
    fi
done

if [[ -n "$PY_BIN" && ( -n "${DISPLAY:-}" || -n "${WAYLAND_DISPLAY:-}" ) ]]; then
    # Register bundled jf-openhuninn-2.1.ttf via local Fontconfig so minimal Linux/WSL2
    # systems without CJK fonts installed still render crisp Traditional Chinese in Tk.
    if [[ -f "$DIR/fonts/jf-openhuninn-2.1.ttf" ]]; then
        mkdir -p "$DIR/local"
        FC_CONF="$DIR/local/fontconfig.conf"
        FC_FONT_DIR="$(printf '%s' "$DIR/fonts" | sed -e 's/&/\&amp;/g' -e 's/</\&lt;/g' -e 's/>/\&gt;/g')"
        cat >"$FC_CONF" <<EOF
<?xml version="1.0"?>
<!DOCTYPE fontconfig SYSTEM "urn:fontconfig:fonts.dtd">
<fontconfig>
  <include ignore_missing="yes">/etc/fonts/fonts.conf</include>
  <dir>${FC_FONT_DIR}</dir>
  <alias>
    <family>Microsoft JhengHei UI</family>
    <prefer><family>jf-openhuninn-2.1</family></prefer>
  </alias>
  <alias>
    <family>sans-serif</family>
    <prefer><family>jf-openhuninn-2.1</family></prefer>
  </alias>
  <alias>
    <family>DejaVu Sans</family>
    <prefer><family>jf-openhuninn-2.1</family></prefer>
  </alias>
</fontconfig>
EOF
        export FONTCONFIG_FILE="$FC_CONF"
    fi
    exec "$PY_BIN" "$DIR/tools/wou_launcher.py" "$@"
fi

echo "=================================================================="
echo "  創世紀外傳 繁體中文版 — Linux 快速啟動選單"
echo "=================================================================="
echo ""
if [[ -z "$PY_BIN" ]]; then
    echo "  [提示] 目前環境尚未安裝含 Tkinter 的 Python 3，改以終端機選單啟動。"
    echo "         （Ubuntu/Debian 可執行：sudo apt install python3-tk）"
    echo ""
fi
echo "  請選擇要遊玩的作品："
echo "    1) 創世紀外傳：洪荒帝國 (The Savage Empire, SE)"
echo "    2) 創世紀外傳 2：火星之旅 (Martian Dreams, MD)"
echo "    q) 離開"
echo ""
read -r -p "  請輸入選項 [1/2/q]： " choice
case "$choice" in
    1) GAME_ID="se"; SUBDIR="SAVAGE";  LOCAL_KEY="gog_se_dir" ;;
    2) GAME_ID="md"; SUBDIR="MARTIAN"; LOCAL_KEY="gog_md_dir" ;;
    *) exit 0 ;;
esac

set +e
bash "$DIR/scripts/play_wou_zhtw.sh" --game "$GAME_ID" "$@"
RC=$?
set -e
if [[ $RC -ne 2 ]]; then
    exit "$RC"
fi

echo ""
echo "  未自動找到已安裝的遊戲，請選擇 GOG 原版遊戲資料夾"
echo "  （內含 $SUBDIR/ 的資料夾，或 $SUBDIR 資料夾本身）。"
GAME_DIR_IN=""
PICKER_RC=1
if [[ -n "${DISPLAY:-}" || -n "${WAYLAND_DISPLAY:-}" ]]; then
    if command -v zenity >/dev/null 2>&1; then
        set +e
        GAME_DIR_IN="$(zenity --file-selection --directory --title="請選擇含 $SUBDIR 的遊戲資料夾" 2>/dev/null)"
        PICKER_RC=$?
        set -e
        if [[ $PICKER_RC -eq 1 ]]; then
            echo "  已取消。"
            exit 2
        fi
    elif command -v kdialog >/dev/null 2>&1; then
        set +e
        GAME_DIR_IN="$(kdialog --getexistingdirectory "$HOME" --title "請選擇含 $SUBDIR 的遊戲資料夾" 2>/dev/null)"
        PICKER_RC=$?
        set -e
        if [[ $PICKER_RC -eq 1 ]]; then
            echo "  已取消。"
            exit 2
        fi
    fi
fi
if [[ $PICKER_RC -ne 0 ]]; then
    echo "  請輸入資料夾路徑，再按 Enter："
    read -r -p "  > " GAME_DIR_IN
    GAME_DIR_IN="$(printf '%s' "$GAME_DIR_IN" | sed -e 's/^[[:space:]]*//' -e 's/[[:space:]]*$//' -e 's/\\\(.\)/\1/g' -e "s/^'\(.*\)'$/\1/" -e 's/^"\(.*\)"$/\1/')"
    GAME_DIR_IN="${GAME_DIR_IN/#\~/$HOME}"
fi
GAME_DIR_IN="${GAME_DIR_IN%/}"
if [[ -z "$GAME_DIR_IN" || ! -d "$GAME_DIR_IN" ]]; then
    echo "[ERROR] 找不到資料夾：$GAME_DIR_IN" >&2
    exit 2
fi
if [[ "$(basename "$GAME_DIR_IN" | tr '[:lower:]' '[:upper:]')" == "$SUBDIR" ]]; then
    GAME_DIR_IN="$(dirname "$GAME_DIR_IN")"
fi
LC_SUBDIR="$(printf '%s' "$SUBDIR" | tr '[:upper:]' '[:lower:]')"
if [[ ! -d "$GAME_DIR_IN/$SUBDIR" && ! -d "$GAME_DIR_IN/$LC_SUBDIR" ]]; then
    echo "[ERROR] 所選資料夾不含 $SUBDIR 子資料夾：$GAME_DIR_IN" >&2
    echo "        （未寫入 config/local.json，請重新執行並選擇含 $SUBDIR/ 的遊戲資料夾）" >&2
    exit 2
fi

JSON_PY=""
if [[ -x "$DIR/python/bin/python3" ]]; then
    JSON_PY="$DIR/python/bin/python3"
elif command -v python3 >/dev/null 2>&1; then
    JSON_PY="$(command -v python3)"
fi
if [[ -n "$JSON_PY" ]]; then
    "$JSON_PY" - "$DIR/config/local.json" "$LOCAL_KEY" "$GAME_DIR_IN" <<'PYEOF' || true
import json, sys
from pathlib import Path
path, key, value = Path(sys.argv[1]), sys.argv[2], sys.argv[3]
data = {}
if path.is_file():
    try:
        data = json.loads(path.read_text(encoding="utf-8"))
    except Exception:
        data = {}
if not isinstance(data, dict):
    data = {}
data[key] = value
path.parent.mkdir(parents=True, exist_ok=True)
path.write_text(json.dumps(data, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")
print(f"  [已記住] {key} = {value}（config/local.json）")
PYEOF
fi

exec bash "$DIR/scripts/play_wou_zhtw.sh" --game "$GAME_ID" "$@" --game-dir "$GAME_DIR_IN"
