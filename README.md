# Worlds of Ultima 繁體中文化專案 (`Worlds-of-Ultima-for-zh`)

本專案為 GOG 原版 DOS 經典名作 *Worlds of Ultima* 兩部外傳打造**高解析度繁體中文（zh-TW）**與現代化鍵鼠／手把體驗，支援 **Windows PC**、**macOS（Apple Silicon）** 與 **Linux（x86_64／Steam Deck）** 三平台開箱即玩：

| 作品 | 繁中可顯示文本覆蓋率 | 特色內容 |
|---|---|---|
| ***Worlds of Ultima: The Savage Empire***<br>《創世紀外傳：洪荒帝國》（**SE**） | **100.0%（3,676 / 3,676）** | 十一原始部族對話、道具、物件觀察、主選單與石雕 HUD 標籤 |
| ***Worlds of Ultima: Martian Dreams***<br>《創世紀外傳 2：火星之旅》（**MD**） | **100.0%（5,491 / 5,491）** | 歷史名流對話、全 31 本書籍、6 段默片金色字幕卡、黃銅拉桿直式中文 |

本專案採用 **Route A 架構（原版零修改）**：4 支 GOG 原版 DOS 執行檔（`SAVAGE.EXE`、`GAME.EXE`、`MARTIAN.EXE`、`GAME.EXE`）維持 **0 位元組修改**，完整保留原版事件、任務、碰撞、戰鬥、MD VROOMM 覆寫段與存讀檔相容性；所有繁中字層與現代化介面皆於 DOSBox-X 宿主側透過 FreeType 向量字型原生合成（**640×400 2× ～ 1600×1000 5×**）。

> **目前版本（`v1.0.4`）**：兩作全部可顯示文本已達 100.0% 覆蓋，並通過語料自動化檢查、C++/Python 單元測試與雙作實機驗證；因從開場到結局的全支線人工潤稿仍在持續進行，歡迎至 [GitHub Issues](https://github.com/pmanyeh/Worlds-of-Ultima-for-zh/issues) 回報翻譯潤稿或操作建議！

---

## 下載發布版本（Windows、macOS 與 Linux 同頁下載）

請前往最新發布頁面 [**`v1.0.4` Release**](https://github.com/pmanyeh/Worlds-of-Ultima-for-zh/releases/tag/v1.0.4)（完整圖文導覽與舊版歷史包亦見 [`v1.0.0-beta.1`](https://github.com/pmanyeh/Worlds-of-Ultima-for-zh/releases/tag/v1.0.0-beta.1)）依您的作業系統下載對應的**開箱即玩壓縮包**（皆已內附編譯完成的 DOSBox-X 繁中宿主、SIL OFL 1.1 開源「jf open 粉圓 2.1」字型，以及免安裝獨立 Python 3.12 + Tk，**完全不需另外安裝 Python 或 Homebrew 即可開啟圖形化啟動頁**；Windows 版採用 python.org 官方 PSF 數位簽章二進位檔）：

| 平台 | 下載檔名 | 根目錄啟動入口 |
|---|---|---|
| **Windows 10 / 11 (x64)** | `Worlds-of-Ultima-zhTW-v1.0.4-win64.zip` | `開始遊玩_創世紀外傳繁中版.bat` |
| **macOS Apple Silicon (M1–M4, arm64)** | `Worlds-of-Ultima-zhTW-v1.0.4-macos-arm64.zip` | `開始遊玩_創世紀外傳繁中版.command` |
| **Linux (x86_64 / Steam Deck)** | `Worlds-of-Ultima-zhTW-v1.0.4-linux-x64.tar.gz` | `開始遊玩_創世紀外傳繁中版.sh` |

---

## 第一步：免費取得 GOG 原版遊戲

本專案**不包含**、也**絕不修改**任何原版遊戲檔案。兩部《創世紀外傳》皆已在 GOG.com 官方提供**免費領取（Free）**：

- **《創世紀外傳：洪荒帝國》**：[GOG 官方免費下載頁（Worlds of Ultima: The Savage Empire）](https://www.gog.com/en/game/worlds_of_ultima_the_savage_empire)
- **《創世紀外傳 2：火星之旅》**：[GOG 官方免費下載頁（Ultima Worlds of Adventure 2: Martian Dreams）](https://www.gog.com/en/game/ultima_worlds_of_adventure_2_martian_dreams)

---

## 快速開始：Windows 10 / 11 (x64)

1. 前往上方 GOG 連結免費領取並安裝《洪荒帝國》與／或《火星之旅》。
2. 下載並解壓縮 **`Worlds-of-Ultima-zhTW-v1.0.4-win64.zip`**。
3. 選擇以下任一種方式啟動（皆自動在隔離資料夾 `local\play\{se,md}` 執行，**絕不修改 GOG 原版資料夾**）：
   - **方式 A — 圖形化啟動器（推薦，已內附免安裝 Python 3.12 + Tk，免任何前置安裝）**：
     直接雙擊解壓縮根目錄的 [開始遊玩_創世紀外傳繁中版.bat](開始遊玩_創世紀外傳繁中版.bat) 即可開啟完整圖形化啟動頁！可為 SE／MD 分別指定 GOG 路徑、即時預覽繁中字型、調整視窗倍率／全螢幕，並逐項開關所有現代化功能與原版密技。
   - **方式 B — 直接啟動單款遊戲（純 PowerShell）**：
     - 若 GOG 安裝在預設路徑（`C:\GOG Games\The Savage Empire`、`C:\GOG Games\Martian Dreams`），直接雙擊 [scripts/play_se_zhtw.bat](scripts/play_se_zhtw.bat) 或 [scripts/play_md_zhtw.bat](scripts/play_md_zhtw.bat) 即可遊玩。
     - 若安裝在其他磁碟機，先將 `config\local.example.json` 複製為 `config\local.json` 並填入 `gog_se_dir`／`gog_md_dir`，再雙擊上述 `.bat`。

<details>
<summary>Windows PowerShell 進階啟動參數範例（點擊展開）</summary>

```powershell
# 啟動 SE（預設 4x 1280x800 高解析 + 停用系統中文輸入法防攔截 + 官方主選單）
.\scripts\play_wou_zhtw.ps1 -Game se

# 啟動 MD（可選 2x / 3x / 4x / 5x、全螢幕與啟動前自動備份存檔）
.\scripts\play_wou_zhtw.ps1 -Game md -Scale 4x -BackupSaves
.\scripts\play_wou_zhtw.ps1 -Game se -Fullscreen

# 跳過主選單直接進入上次存檔（GAME.EXE）
.\scripts\play_wou_zhtw.ps1 -Game se -DirectGame

# 原版英文回退模式（隨時切回純英文，存檔 100% 互通）
.\scripts\play_wou_zhtw.ps1 -Game se -Mode en
```

</details>

---

## 快速開始：macOS Apple Silicon (M1 / M2 / M3 / M4)

> macOS 開箱即玩包已內建獨立封裝的 arm64 SDL2 `dosbox-x` 與所有相依 `.dylib`、開源粉圓字型，以及免安裝 Python 3.12 + Tk + Pillow，**不需安裝 Homebrew 或系統 Python 即可直接開啟圖形化啟動頁**。

1. **安裝 GOG 原版遊戲**：
   - **方法 A（推薦）— GOG macOS 版**：用 GOG 的 macOS 安裝檔安裝到預設的 `/Applications`，會得到：
     - `/Applications/Worlds of Ultima™  The Savage Empire.app`
     - `/Applications/Ultima™  Worlds of Adventure 2 Martian Dreams.app`

     啟動器會**自動偵測**這兩個 .app，直接使用內部的 `Contents/Resources/game/SAVAGE`、`MARTIAN` 遊戲目錄，不需任何設定。
   - **方法 B — 用 `innoextract` 解壓 GOG Windows 安裝檔**：
     ```bash
     brew install innoextract
     innoextract setup_the_savage_empire_*.exe -d "$HOME/GOG Games/The Savage Empire"
     innoextract setup_martian_dreams_*.exe -d "$HOME/GOG Games/Martian Dreams"
     ```
   - **方法 C**：從 Windows PC 複製已安裝好的 `SAVAGE/` 與 `MARTIAN/` 資料夾到 Mac（例如 `~/GOG Games/The Savage Empire/SAVAGE`，或直接放在 `~/Games/SAVAGE`、`~/Games/MARTIAN`）。

   > 自動偵測順序：`/Applications`（及 `~/Applications`）內的 GOG .app → `~/GOG Games/<遊戲名>`、`~/Games/<遊戲名>` → 直接放在 `~/GOG Games`、`~/Games` 或本啟動包上一層資料夾的 `SAVAGE/`、`MARTIAN/`。都找不到時會請您自行選擇資料夾。
2. **下載、解壓並解除首次 Gatekeeper 隔離檢疫**：
   下載並解壓 **`Worlds-of-Ultima-zhTW-v1.0.4-macos-arm64.zip`**；因本開源測試版未購買 Apple 付費公證憑證，請在「終端機（Terminal）」進入解壓後的資料夾執行一次：
   ```bash
   xattr -cr .
   ```
   > 請使用 Release 壓縮包遊玩。直接 `git clone` 的原始碼不含編譯好的 `dosbox-x` 與字型，啟動時會出現「找不到已修補的 dosbox-x 執行檔」。
3. **雙擊啟動遊玩**：
   - **方式 A — 根目錄入口（推薦）**：雙擊 [開始遊玩_創世紀外傳繁中版.command](開始遊玩_創世紀外傳繁中版.command)。
     - 壓縮包已內附免安裝 Python 3.12 + Tk + Pillow，會**直接開啟圖形化啟動器與設定頁**；偵測到的遊戲會在卡片上顯示「GOG 原版已驗證」與遊戲位置，並可即時預覽中文字型。
     - 若為開發者自行 `git clone`（未含內建 `python/`），會自動尋找系統或 Homebrew 的 `python-tk@3.x`；若無 Tk 則自動退回終端機互動選單，找不到遊戲時跳出 **Finder 資料夾選擇視窗** 並記在 `config/local.json`。
   - **方式 B — 直接啟動單款遊戲**：雙擊 [scripts/play_se_zhtw.command](scripts/play_se_zhtw.command) 或 [scripts/play_md_zhtw.command](scripts/play_md_zhtw.command)。同樣會自動偵測上述位置；若遊戲放在其他地方，請將 `config/local.example.json` 複製為 `config/local.json`，填入 `gog_se_dir`／`gog_md_dir`。

<details>
<summary>macOS / POSIX Bash 進階啟動參數範例（點擊展開）</summary>

```bash
# 啟動 SE（預設 4x 1280x800 高解析）
bash scripts/play_wou_zhtw.sh --game se

# 啟動 MD 並指定全螢幕與啟動前自動備份存檔
bash scripts/play_wou_zhtw.sh --game md --fullscreen --backup-saves

# 若已安裝 innoextract，甚至可直接指向 GOG .exe 安裝檔自動解壓至隔離目錄
bash scripts/play_wou_zhtw.sh --game se --game-dir ~/Downloads/setup_the_savage_empire_2.0.0.10.exe

# 隨時切回純原版英文模式（存檔 100% 互通）
bash scripts/play_wou_zhtw.sh --game md --mode en
```

</details>

---

## 快速開始：Linux (x86_64 / Steam Deck / WSLg)

> Linux 開箱即玩包基於 Ubuntu 22.04（glibc 2.35+，相容 Ubuntu 22.04+/24.04+/26.04、Debian 12+、Fedora、Arch 與 SteamOS / Steam Deck）建置，已內建 SDL2 + FreeType `dosbox-x` 與非核心相依 `.so`（含 `libxkbfile`、`libXft`）、開源粉圓字型，以及啟用 Xft 的免安裝 Python 3.12 + Tk + Pillow，**無需預裝 Python、`python3-tk` 或系統中文字型即可開啟繁體中文圖形化啟動頁**。

1. **準備 GOG 原版遊戲資料夾（取得 `SAVAGE/` 與 `MARTIAN/`）**：
   - **方法 A — 使用 `innoextract` 解壓 GOG Windows 安裝檔**：
     ```bash
     innoextract setup_the_savage_empire_*.exe -d "$HOME/GOG Games/The Savage Empire"
     innoextract setup_martian_dreams_*.exe -d "$HOME/GOG Games/Martian Dreams"
     ```
   - **方法 B**：透過 Heroic Games Launcher 安裝至 `~/Games/Heroic/`，或直接從 Windows 複製已安裝好的 `SAVAGE/`、`MARTIAN/` 資料夾至 `~/GOG Games/` 或 `~/Games/`。
2. **下載並解壓縮壓縮包**：
   ```bash
   tar -xzf Worlds-of-Ultima-zhTW-v1.0.4-linux-x64.tar.gz
   cd Worlds-of-Ultima-zhTW-v1.0.4-linux-x64
   ```
3. **啟動遊玩**：
   - **方式 A — 圖形化啟動頁（推薦）**：執行 [開始遊玩_創世紀外傳繁中版.sh](開始遊玩_創世紀外傳繁中版.sh)（終端機執行 `./開始遊玩_創世紀外傳繁中版.sh`）。自動以包內 Python + Tk（Xft 粉圓字型）開啟完整啟動頁與設定介面。
   - **方式 B — 直接啟動單款遊戲**：執行 `./scripts/play_se_zhtw.sh` 或 `./scripts/play_md_zhtw.sh`（同樣自動偵測 `~/GOG Games`、`~/Games`、`~/Games/Heroic` 等目錄）。

---

## 繁中版新功能圖文導覽

以下所有現代化便利系統皆可在**啟動器設定頁**（兩款遊戲各自獨立保存）或**遊戲內 `Esc` 選單**中自由開啟／關閉；偏好原汁原味 1990 體驗的玩家也可隨時逐項關閉或切回純英文模式。

---

### 1. 雙作圖形化啟動器與各作獨立設定頁
解壓縮後執行根目錄啟動入口（Windows `開始遊玩_創世紀外傳繁中版.bat`／macOS `開始遊玩_創世紀外傳繁中版.command`／Linux `開始遊玩_創世紀外傳繁中版.sh`），即可在單一入口管理《洪荒帝國》與《火星之旅》：
- **原版安全核驗**：自動驗證 GOG `GAME.EXE` 的 SHA-256 雜湊，絕不修改原版資料夾。
- **字型即時預覽與倍率調整**：支援 2×（640×400）～ 5×（1600×1000）與全螢幕，並可挑選任意 `.ttf`／`.otf`／`.ttc` 字型即時預覽（MD 另支援開場金色默片字幕卡專用宋體字型）。
- **所有便利功能與密技獨立開關**：滑鼠模式、浮動選單、懸停屬性提示、戰鬥血條、一鍵治療、手把支援、HUD 中文標籤、**Roland MT-32 音樂裝置（內建 Munt／外部 MIDI）**、進階 DOSBox-X 自訂設定（`user_override.conf`）與一鍵「備份並重設存檔（開新遊戲）」皆可分開調整。
- **內建檢查更新與一鍵自動就地更新**：啟動器首頁支援背景靜默檢查與手動「檢查更新」，下載前強制驗證 SHA-256，更新時完整保留 `local/` 存檔與 `config/` 個人設定並自動重啟新版啟動器。

![雙作圖形化啟動器首頁](docs/images/01_launcher_home.jpg)
![各作獨立遊戲設定與字型即時預覽](docs/images/02_launcher_settings.jpg)

---

### 2. 高解析繁體中文、智慧對話系統與原版風格 HUD 標籤
- **高解析向量字層**：使用 FreeType 繪製清晰銳利的繁體中文，完整保留原版像素美術與介面架構，並參照 1990／1991 台灣官方手冊統一全作專有名詞；MD 另完整還原開場 6 張維多利亞金色默片中文字幕卡。
- **紅字關鍵詞直接點擊**：對話中的紅字話題（含原版防拷題答案）皆可直接用滑鼠點擊發問，也支援鍵盤 `←`／`→` 與手把選詞；對話框底部自動收錄線索話題列，並支援 **512 行歷史滾輪回看**。
- **無縫融入原版風格的 HUD**：《火星之旅》左下角 8 支黃銅拉桿無縫改為直式繁體中文，《洪荒帝國》左下角 9 個石雕指令圖示附高解析中文微標籤與快捷鍵提示。
- **防輸入法衝突設計**：預設停用系統中文輸入法確保所有單鍵快捷鍵不卡鍵（遊戲內以點擊紅字／話題列或鍵入英文互動）；若於啟動器取消勾選停用輸入法，亦支援中文關鍵詞直打轉譯送出。

![高解析繁體中文對話、紅字可點擊關鍵詞與黃銅拉桿直式中文](docs/images/03_smart_dialogue.jpg)

---

### 3. Ultima VII 現代滑鼠、浮動互動選單與物品即時屬性檢視
- **Ultima VII 現代化操作（可一鍵切回 1990 經典滑鼠）**：
  - **右鍵按住**：在地圖區直接八方向連續移動；瞄準或開啟選單時按右鍵快速取消。
  - **左鍵單擊／`E` 鍵浮動選單**：點選地圖物件或按 `E` 鍵即可對正前方一格彈出高解析中文互動選單（交談、使用、察看、裝備、開啟容器、移交夥伴等），方向鍵遇阻時也會**原地轉向**。
  - **雙擊與拖曳**：雙擊友善 NPC 直接交談、雙擊門／道具自動走近並使用、左鍵拖曳即可拾取、給夥伴或丟棄（附高解析虛線與動作標籤）。
- **物品即時懸停提示與屬性數值**：滑鼠移過地圖物件、身上裝備或背包道具時，即時浮現高解析中文提示框，並對照原版數值表顯示**裝備部位、攻擊傷害、射程、防禦 AC、《火星之旅》保暖度（Warmth）與剩餘彈藥數**。

![物品懸停提示框、裝備負重條、MD 複合槍模式切換與黃銅拉桿](docs/images/04_hover_tooltip_hud.jpg)

---

### 4. 雙窗格背包、裝備管理與容器內容清單（`I`）
- **雙窗格整合介面**：按 `I` 開啟背包與裝備管理，可在視窗內連續穿脫裝備不跳出，按 `G` 一鍵切換為**夥伴雙向即時物品交換**，上方頁籤即時切換任意隊員並顯示負重條。
- **容器內容清單與巢狀背包**：開啟箱子、袋子或巢狀背包時以清脆雙窗格列出全部物品，支援單件「拿取／反向存入」、**一鍵「全部拿取（`A`）」**與 `Backspace` 麵包屑返回上一層，底部同步顯示選中物品的攻防／彈藥／保暖即時屬性。

![雙窗格容器內容清單與一鍵全部拿取](docs/images/05_container_inventory.jpg)

---

### 5. 全隊狀態總覽、戰鬥 AI 切換（`P`）與一鍵快速治療（`H` / 手把 `RT`）
- **全隊狀態與屬性一覽（`P`）**：單一視窗整合全隊 4–8 位成員的體力條、力量／敏捷／智力屬性條、負重、穿戴裝備、主武器傷害、總防禦 AC 與 MD 總保暖度。
- **即時戰鬥戰術切換（`C`）與單人行動（`S`）**：免進繁瑣原版選單，直接點擊或按 `C` 為每位夥伴切換「手動指揮／積極進攻／遠程射擊／防禦退守」等 AI 戰術，按 `S` 快速切換單人操控或全隊行動。
- **一鍵真實消耗治療（`H` / 手把 `RT`）**：自動鎖定最殘血的存活隊員並真實消耗隊伍背包內的原版醫療物資（**SE 消耗 1 條布條**回復 1–5 HP；**MD 消耗 1 瓶含氧氣瓶**回復體力），完全遵守原版物件鏈結與釋放規則，絕非作弊補血。

![全隊狀態總覽、角色屬性條與戰鬥 AI 戰術切換](docs/images/06_party_status.jpg)

---

### 6. 戰爭迷霧互動探索地圖（`Tab`）
- **自動探索紀錄**：隨隊伍腳步自動揭開戰爭迷霧並保存於隔離工作目錄（重開遊戲不遺失），再也不怕在伊歐登叢林或火星運河迷路。
- **多樓層與縮放平移**：支援地表與 **B1–B5** 地底洞穴樓層切換、`1x`／`2x`／`4x` 縮放、滑鼠拖曳／方向鍵平移、`Space` 一鍵置中，並以清晰圖例即時標示**隊伍、NPC 人物與敵人位置**。

![戰爭迷霧互動探索地圖與多樓層縮放](docs/images/07_automap_fow.jpg)

---

### 7. 自動化冒險日誌（`J`）
- **三大分頁自動歸檔**：按 `J` 隨時翻閱「**1 對話紀錄**」「**2 已發現線索**」「**3 冒險概況**」。
- **依 NPC 自動整理**：與每位角色交談的繁體中文內容與最後交談時間都會自動記錄（例如《火星之旅》中特斯拉、佛洛伊德、災星簡、水牛比爾與納撒尼爾的任務線索），支援鍵盤／滾輪／手把快速翻頁，徹底告別拿紙筆抄寫提示的時代。

![冒險日誌自動依 NPC 分類保存繁中對話紀錄與線索](docs/images/08_adventure_journal.jpg)

---

### 8. 原生手把完整支援、戰鬥即時 HUD 與 `Esc` 6+2 多槽存檔
- **原生手把隨插即玩（Windows XInput ＋ macOS SDL2 GameController）**：支援 **Xbox、PS4 / PS5 DualSense、Switch Pro** 控制器（USB／藍牙皆可），從主選單、創角（`LB` 一鍵填預設名稱）、探索、對話選詞、休息時數／守夜／MD 複合槍模式提示到戰鬥瞄準全程免鍵鼠遊玩；右搖桿提供備用虛擬游標（`R3` 點擊）與捲動，切回鍵鼠時底部提示列自動隱藏。
- **戰鬥即時血條、跳字與遠程自動鎖定**：戰鬥中於敵我頭頂顯示浮動血條與傷害／治療跳字；按 `A` 攻擊時自動鎖定射程內最近敵人並顯示高解析準星，可用 `Q`／`[`／`]`（手把 `LB`／`RB`）循環切換目標。
- **`Esc` 整合系統選單**：內建 **6 個手動槽＋2 個自動／快速存檔槽**（保留時間戳與摘要，且 100% 相容原版存檔格式）、遊戲內即時開關設定與 5 分頁操作說明（含手把專頁）。

---

## 常用快捷鍵與手把速查表

| 功能 | 鍵盤 / 滑鼠 | 手把（Xbox / PS） |
|---|---|---|
| 八方向移動／原地轉向 | 方向鍵 / 小鍵盤 1–9 / 右鍵按住 | 左搖桿 / 十字鍵 |
| 正前方互動選單 | `E` / 左鍵單擊物件 | `A` / `✕` |
| 待機跳過一回合／取消 | `Space` / `Esc` / 右鍵 | `B` / `○` |
| 攻擊（自動鎖定最近敵人） | `A`（瞄準中 `Q`/`[`/`]` 切目標） | `X` / `□`（瞄準中 `LB`/`RB` 切目標） |
| 背包／裝備／夥伴交換 | `I` | `Y` / `△` |
| 全隊狀態／屬性／戰鬥 AI | `P` | `RB` / `R1` |
| 戰鬥模式開關 | `B` | `LB` / `L1` |
| 紮營休息 | `R` | `LT` / `L2` |
| 一鍵快速治療（消耗醫療物資） | `H` | `RT` / `R2` |
| 戰爭迷霧探索地圖 | `Tab` | `Back` / `Share` |
| 冒險日誌 | `J` | `Start` → 冒險日誌 |
| 系統總選單／多槽存檔／即時設定 | `Esc` | `Start` / `Options` |
| 循環切右上區塊／備用虛擬游標 | `O` / 滑鼠 | `L3` / 右搖桿＋`R3` |

---

## 常見問題（FAQ）

<details>
<summary><strong>1. 我要怎麼重開一個全新的角色／新遊戲？</strong></summary>

原版遊戲一旦存過檔，標題畫面的「建立新角色」會被停用。您只要開啟圖形化啟動器 → 進入該遊戲的「**⚙ 遊戲設定**」→ 點選「**備份並重設存檔（開新遊戲）**」，程式會先自動把目前進度備份到 `SAVEGAME_BACKUP_時間戳`，再還原乾淨的初始存檔（絕不動原版 GOG 資料夾）。

</details>

<details>
<summary><strong>2. 存檔放在哪裡？可以和英文原版或另一台電腦（Windows ↔ macOS）互通嗎？</strong></summary>

可以 **100% 互通**！所有存檔都保存在隔離工作目錄 `local/play/se/SAVAGE/SAVEGAME` 與 `local/play/md/MARTIAN/SAVEGAME`（以及 `Esc` 多槽存檔 `local/play/{se,md}/slots/`），格式與 GOG 原版 DOS 完全一致。在啟動器設定頁點「開啟存檔資料夾」即可直接打開。

</details>

<details>
<summary><strong>3. macOS 雙擊時顯示「無法打開」或「已損毀」怎麼辦？</strong></summary>

這是因為本開源專案未購買 Apple 付費開發者公證憑證，macOS Gatekeeper 會為網路下載的 ZIP 加上隔離旗標（quarantine）。在「終端機（Terminal）」進入解壓縮後的專案資料夾，執行一次：
```bash
xattr -cr .
```
即可正常啟動。

</details>

<details>
<summary><strong>4. 遊戲內按字母快捷鍵（如 I / P / A）沒反應？</strong></summary>

通常是取消勾選了停用輸入法且系統輸入法停留在中文模式。啟動器預設已開啟「**啟動遊戲時停用系統中文輸入法**」（純英數輸入、快捷鍵不衝突）；若您手動關閉該選項並切到中文輸入法打字，結束對話後切回英數模式（Windows `Shift`／macOS `中/英`）即可恢復單鍵快捷鍵。

</details>

<details>
<summary><strong>5. 可以更換自己喜歡的繁體中文字型，或修改翻譯文字嗎？</strong></summary>

- **更換字型**：在啟動器「遊戲設定」中可挑選系統內任意 `.ttf` / `.otf` / `.ttc` 繁中字型並即時預覽；MD 另可單獨指定開場默片字幕卡的宋體／明體字型。
- **修改譯文免重編**：所有譯文均以純文字格式儲存於 `translations/{se,md}/wou_zhtw.woupack`，編輯後重開遊戲即可立即生效，不需重新編譯 DOSBox-X。

</details>

---

## 安全、授權與合規保證

- **原版零修改（Version Guard）**：啟動腳本每次執行前皆自動核對 GOG 原版 `GAME.EXE` / `SAVAGE.EXE` / `MARTIAN.EXE` 的 SHA-256 雜湊；若偵測到未知或已修改執行檔，拒絕掛鉤並安全回退原版英文。
- **零原版資產散布**：本倉庫與所有 Release 壓縮包均通過 `tools/baseline_audit.py` clean-room 稽核，絕不含任何 GOG 原版檔案或劇本原文；*Ultima* 與 *Worlds of Ultima* 為 Electronic Arts Inc. 之註冊商標。
- **開源授權**：
  - 隨附之已修補 `dosbox-x` 執行檔依 **GNU GPL-2.0** 授權散布，完整授權書見 `dosbox-x/COPYING`，對應補丁原始碼完整隨附於 [runtime/dosboxx/](runtime/dosboxx/)。
  - 隨附之「jf open 粉圓 2.1」（`fonts/jf-openhuninn-2.1.ttf`）依 **SIL Open Font License 1.1** 授權散布，詳見 [docs/licenses/OFL-1.1-jf-openhuninn.txt](docs/licenses/OFL-1.1-jf-openhuninn.txt)。
  - 完整第三方元件與致謝清單請參閱 [NOTICE.md](NOTICE.md) 與 [docs/THIRD_PARTY_REGISTER.md](docs/THIRD_PARTY_REGISTER.md)。

---

## 開發者指南：建置、測試與打包

### 共用檢查與翻譯管線（Windows / macOS）
```bash
# 1. 檢查全部語料（缺字、簡體、權威詞庫、動態佔位符）
python3 -m tools.wou lint --game all

# 2. 重新編譯翻譯包與輸入別名表
python3 -m tools.wou build --game all

# 3. 執行 Python 單元測試與受版控檔案 clean-room 稽核
python3 -m unittest tests.test_wou_launcher tests.test_text_event -v
python3 tools/baseline_audit.py audit-tracked
```

### Windows (x64) 打包指令
```powershell
# 編譯 C++ 核心單元測試並驗證
.\build\test_wou_zh_core.exe

# 打包 Windows 開箱即玩發布包（產出 dist/Worlds-of-Ultima-zhTW-v1.0.0-beta.1-win64.zip）
python tools/package_release.py --version v1.0.0-beta.1 --out-of-the-box --platform win64
```

### macOS (Apple Silicon arm64) 從原始碼建置
可透過 GitHub Actions 工作流程 [.github/workflows/build-macos.yml](.github/workflows/build-macos.yml) 自動建置，或於 Apple Silicon Mac 本機執行：
```bash
brew install autoconf automake pkg-config sdl2 freetype libpng dylibbundler

# 1. 取得官方 DOSBox-X 並套用繁中補丁
git clone --depth 1 https://github.com/joncampbell123/dosbox-x.git build/dosbox-x-wou
python3 runtime/dosboxx/apply_patch.py build/dosbox-x-wou

# 2. 編譯 SDL2 + FreeType 版 DOSBox-X
cd build/dosbox-x-wou && ./autogen.sh
BREW_PREFIX="$(brew --prefix)"
PKG_CONFIG_PATH="$BREW_PREFIX/lib/pkgconfig" \
CFLAGS="-O2 -mmacosx-version-min=12.0" CXXFLAGS="-O2 -mmacosx-version-min=12.0" \
CPPFLAGS="-I$BREW_PREFIX/include" LDFLAGS="-L$BREW_PREFIX/lib -mmacosx-version-min=12.0" \
./configure --enable-sdl2 --enable-freetype --disable-sdlnet --disable-slirp \
  --disable-fluidsynth --disable-mt32 --disable-avcodec --disable-x11 --disable-debug
make -j"$(sysctl -n hw.ncpu)"
```

---

## 專案文件索引

- **發布說明**：[v1.0.4 更新發布說明](docs/RELEASE_NOTES_v1.0.4.md) ｜ [v1.0.0-beta.1 完整圖文發布說明](docs/RELEASE_NOTES_v1.0.0-beta.1.md) ｜ [macOS 詳細安裝備忘](docs/RELEASE_NOTES_v1.0.0-beta.1-macos.md)
- **發布與專案管理**：[發行檢查清單](docs/RELEASE_CHECKLIST.md) ｜ [專案進度狀態](docs/STATUS.md) ｜ [總計畫](WORLDS_OF_ULTIMA_ZHTW_MASTER_PLAN.md)
- **架構與翻譯規範**：[ADR-001 執行期架構決策](docs/decisions/ADR-001-runtime-route.md) ｜ [權威翻譯風格與詞彙表](docs/authority/AUTHORITY_STYLE_GUIDE.md)
- **授權與第三方清單**：[NOTICE.md](NOTICE.md) ｜ [第三方資產登記表](docs/THIRD_PARTY_REGISTER.md) ｜ [OFL-1.1 授權書](docs/licenses/OFL-1.1-jf-openhuninn.txt)
