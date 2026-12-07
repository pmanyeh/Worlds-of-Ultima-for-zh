# Worlds of Ultima 繁體中文化 `v1.0.0-beta.1`（Windows ＋ macOS ＋ Linux 開箱即玩公開測試版）

本版本為 GOG 原版 DOS 經典《創世紀外傳》雙作提供**高解析度繁體中文（zh-TW）**與現代化鍵鼠／手把體驗，且對原版遊戲執行檔維持 **0 位元組修改**、存檔與原版英文及 Windows／macOS／Linux 跨平台 **100% 互通**。

- **《創世紀外傳：洪荒帝國》（The Savage Empire, SE）**：可顯示文本覆蓋率 **100.0%（3,676 / 3,676）**
- **《創世紀外傳 2：火星之旅》（Martian Dreams, MD）**：可顯示文本覆蓋率 **100.0%（5,491 / 5,491，含全 31 本書籍與 6 段過場）**

---

## 下載對應版本（開箱即玩）

下方 Assets 已內附編譯完成的繁中宿主 `dosbox-x`、SIL OFL 1.1 開源「jf open 粉圓 2.1」字型，以及**免安裝獨立 Python 3.12 + Tk**（Windows 採用 python.org 官方 PSF 數位簽章二進位檔；三平台皆**不需另行安裝 Python 或 Homebrew**，解壓即可開啟完整圖形化啟動頁）：

| 作業系統 | 下載檔名 | 解壓根目錄啟動入口 |
|---|---|---|
| **Windows 10 / 11 (x64)** | `Worlds-of-Ultima-zhTW-v1.0.3-win64.zip` | `開始遊玩_創世紀外傳繁中版.bat` |
| **macOS Apple Silicon (M1–M4, arm64)** | `Worlds-of-Ultima-zhTW-v1.0.3-macos-arm64.zip` | `開始遊玩_創世紀外傳繁中版.command` |
| **Linux (x86_64 / Steam Deck)** | `Worlds-of-Ultima-zhTW-v1.0.3-linux-x64.tar.gz` | `開始遊玩_創世紀外傳繁中版.sh` |

> **`v1.0.3` 更新重點**（原有 `v1.0.2`／`v1.0.1` 壓縮包仍保留於頁面下方）：
> - **SE《洪荒帝國》標題主選單未建角時自動隱藏「繼續冒險」（#2 追加回報，感謝 `@cjyang1973`）**：依原版 `SAVAGE.EXE` 實際繪製列數動態顯示 3 列或 4 列選單，並為 SE／MD 標題選單滑鼠點擊步進器加上步數上限防呆，徹底修正尚未建立角色時點選「繼續冒險」造成選項反白無限輪迴的問題。
>
> **`v1.0.2` 更新重點**：
> - **macOS 啟動器深色按鈕與捲動修正（#3，感謝 `@wesley316-Guybrush` 回報與修正參考）**：改以跨平台深色按鈕避免 macOS Aqua 強制白底導致淺金文字難以辨識，並採用 `PingFang TC`／`Menlo` 字型與修正設定頁滾輪捲動。
> - **隔離副本自動同步與雙執行檔 SHA-256 驗證（#2，感謝 `@cjyang1973` 回報）**：啟動器與腳本同步驗證 `GAME.EXE` 與 `SAVAGE.EXE`／`MARTIAN.EXE`；若本機隔離副本過期但 GOG 原版目錄已驗證通過，啟動時將自動重新同步並完整保留現有 `SAVEGAME` 存檔，驗證失敗亦會明確印出完整路徑。

> 本發布包**不包含**任何 GOG 原版遊戲檔案；兩部原版遊戲皆可在 GOG.com **官方免費領取**：
> - 《洪荒帝國》：[GOG 免費下載頁面](https://www.gog.com/en/game/worlds_of_ultima_the_savage_empire)
> - 《火星之旅》：[GOG 免費下載頁面](https://www.gog.com/en/game/ultima_worlds_of_adventure_2_martian_dreams)

---

## 實機畫面與本版重點新功能（三平台同步、皆可獨立開關）

### 1. 雙作圖形化啟動器與各作獨立設定頁
支援 GOG SHA-256 自動核驗、2×（640×400）～ 5×（1600×1000）／全螢幕、粉圓等任意繁中字型即時預覽，並可逐項開關所有現代化便利功能、原版密技與一鍵「備份並重設存檔（開新遊戲）」。

![雙作圖形化啟動器首頁](https://raw.githubusercontent.com/pmanyeh/Worlds-of-Ultima-for-zh/master/docs/images/01_launcher_home.jpg)
![各作獨立遊戲設定與字型即時預覽](https://raw.githubusercontent.com/pmanyeh/Worlds-of-Ultima-for-zh/master/docs/images/02_launcher_settings.jpg)

### 2. 高解析繁體中文、智慧對話系統與原版風格 HUD 標籤
FreeType 向量高解析繁中字層完整保留原版像素美術；對話中紅字關鍵詞（含防拷題答案）可直接點擊發問，並支援 512 行歷史滾輪回看、底部線索話題列、MD 黃銅拉桿直式中文、SE 石雕微標籤與 MD 開場 6 張金色默片字幕卡。（預設停用系統中文輸入法防止攔截快捷鍵；於啟動器取消勾選停用輸入法亦可啟用中文關鍵詞直打轉譯。）

![高解析繁體中文對話、紅字可點擊關鍵詞與黃銅拉桿直式中文](https://raw.githubusercontent.com/pmanyeh/Worlds-of-Ultima-for-zh/master/docs/images/03_smart_dialogue.jpg)

### 3. Ultima VII 現代滑鼠、浮動互動選單與物品即時屬性檢視
右鍵按住八方向移動、左鍵單擊／`E` 鍵開啟浮動互動選單、雙擊交談／開門、左鍵拖曳物品（可隨時切回 1990 經典滑鼠）；懸停提示框、背包與容器視窗同步對照原版數值表顯示**傷害、射程、防禦 AC、MD 保暖度與剩餘彈藥數**。

![物品懸停提示框、裝備負重條、MD 複合槍模式切換與黃銅拉桿](https://raw.githubusercontent.com/pmanyeh/Worlds-of-Ultima-for-zh/master/docs/images/04_hover_tooltip_hud.jpg)

### 4. 雙窗格背包、裝備管理與容器內容清單（`I`）
支援連續穿脫裝備、隊友雙向即時物品交換（`G`）、巢狀背包展開（`Backspace` 返回上一層）、負重預覽與一鍵「**全部拿取（`A`）**」。

![雙窗格容器內容清單與一鍵全部拿取](https://raw.githubusercontent.com/pmanyeh/Worlds-of-Ultima-for-zh/master/docs/images/05_container_inventory.jpg)

### 5. 全隊狀態總覽、戰鬥 AI 切換（`P`）與一鍵真實消耗治療（`H` / 手把 `RT`）
單一視窗檢視全隊血量、力量／敏捷／智力、負重、主武器傷害、總防禦 AC 與總保暖度，並可按 `C` 切換夥伴戰鬥戰術、按 `S` 切換單人／全隊行動；按 `H`（或手把 `RT`）自動為最殘血隊員消耗真實醫療物資（SE 消耗布條、MD 消耗含氧氣瓶）。

![全隊狀態總覽、角色屬性條與戰鬥 AI 戰術切換](https://raw.githubusercontent.com/pmanyeh/Worlds-of-Ultima-for-zh/master/docs/images/06_party_status.jpg)

### 6. 戰爭迷霧互動探索地圖（`Tab`）
隨探索自動記錄迷霧、支援地表與 B1–B5 地底樓層切換、1×／2×／4× 縮放平移，並即時標示隊伍、NPC 與敵人位置。

![戰爭迷霧互動探索地圖與多樓層縮放](https://raw.githubusercontent.com/pmanyeh/Worlds-of-Ultima-for-zh/master/docs/images/07_automap_fow.jpg)

### 7. 自動化冒險日誌（`J`）
依 NPC 自動歸檔完整繁中對話紀錄、已發現關鍵線索與冒險概況，支援鍵盤／滾輪／手把快速翻頁。

![冒險日誌自動依 NPC 分類保存繁中對話紀錄與線索](https://raw.githubusercontent.com/pmanyeh/Worlds-of-Ultima-for-zh/master/docs/images/08_adventure_journal.jpg)

### 8. 原生手把完整支援、戰鬥血條跳字與 `Esc` 6+2 多槽存檔
- **原生手把（Windows XInput ＋ macOS／Linux SDL2 GameController）**：隨插即玩 Xbox / PS4 / PS5 DualSense / Switch Pro / Steam Deck，從主選單、創角（`LB` 一鍵填預設名）、探索、對話、休息提示到戰鬥瞄準全程可免鍵鼠遊玩。
- **戰鬥血條、跳字與遠程瞄準自動鎖定**：按 `A` 自動鎖定射程內最近敵人，可用 `Q`/`[`/`]`（手把 `LB`/`RB`）循環切目標。
- **`Esc` 整合系統選單**：內建 6+2 多槽存讀檔管理、遊戲內即時設定與 5 分頁操作說明。

---

## 安裝與啟動教學

### Windows 10 / 11 (x64)（`v1.0.3`：內附免安裝 Python + Tk，免裝環境直開圖形啟動頁）
1. 前往上方 GOG 頁面免費領取並安裝原版遊戲。
2. 下載並解壓縮 **`Worlds-of-Ultima-zhTW-v1.0.3-win64.zip`**。
3. 選擇以下任一種方式啟動（皆在獨立隔離副本 `local\play\{se,md}` 執行，**絕不修改 GOG 原版資料夾**）：
   - **方式 A — 圖形化啟動器（推薦，免裝任何軟體）**：雙擊根目錄 **`開始遊玩_創世紀外傳繁中版.bat`** 即可直接開啟完整圖形化啟動頁與設定介面。
   - **方式 B — 直接啟動單款遊戲（純 PowerShell）**：直接雙擊 `scripts\play_se_zhtw.bat` 或 `scripts\play_md_zhtw.bat`（非預設路徑請複製 `config\local.example.json` 為 `config\local.json` 填入路徑）。

### macOS Apple Silicon (M1–M4, arm64)（`v1.0.3`：內附免安裝 Python + Tk、GOG `.app` 自動偵測、深色按鈕修正）
> 已內建獨立封裝的 arm64 原生 SDL2 `dosbox-x`、所有相依 `.dylib` 與免安裝 Python 3.12 + Tk + Pillow，**無需安裝 Homebrew 或系統 Python**。

1. **安裝 GOG 原版遊戲**：
   - **方法 A（推薦）— GOG macOS 版**：直接安裝 GOG macOS 版至預設 `/Applications`，啟動器會自動偵測 `.app` 內的 `Contents/Resources/game/{SAVAGE,MARTIAN}`，無須任何手動設定。
   - **方法 B**：使用 `brew install innoextract` 解壓 GOG Windows `.exe` 離線安裝檔，或從 Windows 複製已安裝好的 `SAVAGE/`、`MARTIAN/` 資料夾至 `~/GOG Games/` 或 `~/Games/`。
2. **解壓並解除首次 Gatekeeper 隔離檢疫**：
   下載解壓 **`Worlds-of-Ultima-zhTW-v1.0.3-macos-arm64.zip`** 後，在終端機進入該資料夾執行一次：
   ```bash
   xattr -cr .
   ```
3. **雙擊啟動**：雙擊根目錄 **`開始遊玩_創世紀外傳繁中版.command`** 即可直接開啟完整圖形化啟動頁與設定介面（若自行 `git clone` 未含內建 Python，會自動找系統 Python/Tk 或退回終端機互動選單＋Finder 資料夾選擇視窗）。

### Linux (x86_64 / Steam Deck)（`v1.0.3`：內附免安裝 Python + Xft Tk，免裝系統字型直開繁中啟動頁）
> 基於 Ubuntu 22.04（glibc 2.35+）建置，已內附 SDL2 + FreeType `dosbox-x`、相依 `.so` 與免安裝 Python 3.12 + Xft Tk + Pillow，**無需預裝 Python、`python3-tk` 或中文字型**。

1. **準備 GOG 原版遊戲資料夾**：以 `innoextract` 解壓 GOG 安裝檔，或透過 Heroic／Windows 複製 `SAVAGE/`、`MARTIAN/` 至 `~/GOG Games/`、`~/Games/` 或 `~/Games/Heroic/`。
2. **解壓並啟動**：
   ```bash
   tar -xzf Worlds-of-Ultima-zhTW-v1.0.3-linux-x64.tar.gz
   cd Worlds-of-Ultima-zhTW-v1.0.3-linux-x64
   ./開始遊玩_創世紀外傳繁中版.sh
   ```
   亦可直接執行 `./scripts/play_se_zhtw.sh` 或 `./scripts/play_md_zhtw.sh`。

---

## 常用快捷鍵與手把速查

| 功能 | 鍵盤 / 滑鼠 | 手把（Xbox / PS） |
|---|---|---|
| 移動／原地轉向 | 方向鍵 / 小鍵盤 1–9 / 右鍵按住 | 左搖桿 / 十字鍵 |
| 正前方互動選單 | `E` / 左鍵單擊物件 | `A` / `✕` |
| 待機跳過一回合／取消 | `Space` / `Esc` / 右鍵 | `B` / `○` |
| 攻擊（自動鎖定最近敵人） | `A`（瞄準中 `Q`/`[`/`]` 切目標） | `X` / `□`（瞄準中 `LB`/`RB` 切目標） |
| 背包／裝備／夥伴交換 | `I` | `Y` / `△` |
| 全隊狀態／屬性／戰鬥 AI | `P` | `RB` / `R1` |
| 戰鬥模式開關 | `B` | `LB` / `L1` |
| 紮營休息 | `R` | `LT` / `L2` |
| 一鍵快速治療 | `H` | `RT` / `R2` |
| 戰爭迷霧探索地圖 | `Tab` | `Back` / `Share` |
| 冒險日誌 | `J` | `Start` → 冒險日誌 |
| 系統總選單／即時設定／操作說明 | `Esc` | `Start` / `Options` |
| 循環切右上區塊／備用虛擬游標 | `O` / 滑鼠 | `L3` / 右搖桿＋`R3` |

---

## 已知狀態與授權聲明

- 本版本為 **`beta.1`**，兩作文本覆蓋率已達 100.0%，從頭到尾全支線人工潤稿仍在進行中；歡迎至 [GitHub Issues](https://github.com/pmanyeh/Worlds-of-Ultima-for-zh/issues) 回報翻譯潤稿或操作建議。
- 本專案之繁體中文翻譯包、工具腳本與補丁均為獨立創作，絕不含任何原版遊戲資產；*Ultima* 與 *Worlds of Ultima* 為 Electronic Arts Inc. 之註冊商標。
- 隨附之已修補 `dosbox-x` 執行檔依 **GPL-2.0** 授權散布（`dosbox-x/COPYING`，補丁原始碼見 `runtime/dosboxx/`）；「jf open 粉圓 2.1」（`fonts/jf-openhuninn-2.1.ttf`）依 **SIL Open Font License 1.1** 授權散布（`fonts/OFL-1.1-jf-openhuninn.txt`）。詳見 `NOTICE.md` 與 `SHA256SUMS.txt`。
