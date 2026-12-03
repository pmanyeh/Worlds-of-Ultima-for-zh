# Third-Party Notices, Licensing & Attributions

本文件詳列 `Worlds-of-Ultima-for-zh` 專案之著作權聲明、開源授權合規條款與第三方致謝。

## 1. 商標與原版遊戲著作權聲明

- *Ultima*、*Worlds of Ultima: The Savage Empire*、*Worlds of Ultima: Martian Dreams* 為 Electronic Arts Inc. 之註冊商標或著作權資產（原開發：Origin Systems, Inc., 1990–1991）。
- 本專案為非官方繁體中文化與高解析渲染補丁專案，與 Electronic Arts Inc. 或 GOG.com 無關。
- **零原版資產散布**：本專案（包含 Git 儲存庫與 `dist/` 發行包）**不包含亦不散布**任何原版遊戲執行檔（`GAME.EXE`、`SAVAGE.EXE`、`MARTIAN.EXE`）、資料檔（`*.LZC`、`*.OVL`）、原版英文劇本全文、存檔或遊戲截圖。使用者須自行提供合法取得之 GOG DOS 版遊戲。

## 2. 本專案自有程式碼與翻譯資產授權

- **DOSBox-X 宿主掛鉤補丁**（`runtime/dosboxx/*`）：依上游 DOSBox-X 之授權，採用 **GNU General Public License v2.0 or later (`GPL-2.0-or-later`)** 釋出，且發行包永遠隨附完整 C++ 原始碼與 `apply_patch.py`。
- **繁體中文翻譯包、權威詞彙表與風格指南**（`translations/*`、`docs/authority/*`）：包含源自 *Ultima VI* 繁中詞庫之共同系列術語對照（如「聖者」等），依 **CC BY-SA 4.0** 保留署名與相同方式分享。
- **工具與啟動腳本**（`tools/*`、`scripts/*`）：本專案自建之獨立 clean-room 工具。

## 3. 上游開源軟體與第三方致謝

| 專案 / 資產 | 授權 | 用途與合規方式 |
| --- | --- | --- |
| **DOSBox-X** | `GPL-2.0` | 執行期模擬底座。任何包含客製化 `dosbox-x.exe` 之發行物均須隨附 `COPYING` 全文與完整對應補丁原始碼（`runtime/dosboxx/`）。 |
| **FreeType** | `FTL` / `GPL-2.0` | DOSBox-X 內建向量字型光柵化引擎，用於高解析繁體中文疊層渲染。 |
| **jf open 粉圓 2.1**（`jf-openhuninn-2.1.ttf`，[justfont/open-huninn-font](https://github.com/justfont/open-huninn-font)） | `SIL Open Font License 1.1` | 鎖定之繁體中文字型（全語料 19,465 條零缺字）。使用者自行下載或於隨附發行時保留原始 `OFL-1.1` 授權與署名。 |
| **CPython 3.12 / Tcl-Tk**（Windows：python.org 官方數位簽章組件；macOS／Linux：[astral-sh/python-build-standalone](https://github.com/astral-sh/python-build-standalone) ＋ Pillow，Linux 另以官方 `tcltk/tk` `core-9-0-4` 啟用 `--enable-xft` 支援中文字型） | `PSF-2.0` / `Tcl/Tk` / `MPL-2.0` / `MIT-CMU` | 隨開箱即玩發行包附帶之免安裝精簡 Python + Tk 執行環境（`python/`），使無預裝 Python 之使用者亦能直接開啟圖形化啟動頁。授權細節見 `python/THIRD_PARTY_LICENSES.txt`。 |
| **u6-cht**（[wicanr2/u6-cht](https://github.com/wicanr2/u6-cht)） | 文件 `CC BY 4.0` / 詞庫 `CC BY-SA 4.0` / 工具 `MIT` / Patch `GPL-3.0+` | *Ultima* 系列共同術語參考與 16×16 高解析中文疊層設計啟發。 |
| **pu6e-reloaded**（[Shin-Aska/pu6e-reloaded](https://github.com/Shin-Aska/pu6e-reloaded)） | `GPL-2.0-or-later` | 遊戲資料結構交叉參考。 |
| **DOSBox-X-MCP-Debugger**（[pmanyeh/DOSBox-X-MCP-Debugger](https://github.com/pmanyeh/DOSBox-X-MCP-Debugger)） | `dosbox-src` 為 `GPL-2.0` | 研發期實機除錯與自動化證據蒐集工具（僅作本機研發呼叫，未內嵌於發行物）。 |

> 註：`u6se-decompiled`、`u6md-decompiled`、`ultima-ja` 僅於本機 gitignored 目錄作為 `REFERENCE_ONLY` 研究參考，未納入本專案原始碼、翻譯包或任何發行物。
