# Worlds of Ultima 繁體中文化專案 — 換機與跨階段交接文件（Handoff）

> **更新日期**：2026-12-13  
> **版本階段**：`P5 (獨立 Release v1.0.4 三平台皆已上架；舊版 v1.0.3／v1.0.2／v1.0.1 保留於 v1.0.0-beta.1)` — 新增 Roland MT-32 支援與 `user_override.conf`、補譯 Roland 初始化訊息、起始頁檢查／一鍵自動就地更新、遊戲視窗內自動隱藏系統游標，持續通關潤稿中  
> **最新程式碼 Commit**：`07a0601`（`feat(v1.0.4): Roland MT-32 support, user_override.conf, auto-updater, Roland init zh-TW & hide host cursor`）  
> **架構原則（已鎖定 Route A）**：GOG 原版 4 支 DOS 執行檔（`SAVAGE.EXE`、`SE/GAME.EXE`、`MARTIAN.EXE`、`MD/GAME.EXE`）**0 位元組修改**，完全透過已修補之 DOSBox-X 原生語意掛鉤（`runtime/dosboxx/wou_zh_dosbox.cpp`）與 FreeType 高解析度字層合成顯示。

---

## 1. 目前已完成項目摘要

### A. 現代化操控與介面系統（SE／MD 共用，皆可於啟動器或遊戲內 `Esc` 選單獨立開關）
- **Ultima VII 現代滑鼠（`control_scheme=u7`，預設啟用）**：
  - 右鍵按住八方向移動（等待選目標／指令狀態時右鍵取消）；左鍵單擊開啟浮動互動選單／察看（220ms 判別視窗，UI 按鈕與紅字關鍵詞 0ms 原生點擊）；左鍵雙擊智慧交談／使用／裝備；左鍵拖曳移動、拾取、交給夥伴與丟棄；非戰鬥狀態自動走近目標（`U7ActStage::AutoWalk`）。
- **完整鍵盤導覽與戰鬥輔助**：
  - 原地轉向、`E` 鍵正前方互動選單、遠程瞄準自動鎖定（`A` 鎖定最近目標、`Q`/`[`/`]` 循環切換）、戰鬥血條與跳字（`combat_hud`）、一鍵真實消耗治療（`H` / 手把 `RT`，SE 消耗布條、MD 消耗含氧氣瓶，`quick_heal`）。
- **原生手把完整支援（`gamepad_enabled`）**：
  - Windows 採原生 **XInput**（`xinput1_4.dll` 等動態載入，見 `WOU_ZH_TickGamepad()`），macOS／Linux 採原生 **SDL2 GameController**（含 Steam Deck），支援左搖桿／十字鍵移動、右搖桿＋`R3` 虛擬游標、對話／日誌捲動與 DOS 原生詢問提示輔助。
- **高解析現代化視窗與 HUD 疊層**：
  - **`Esc` 整合系統選單**：內建 6+2 多槽存讀檔管理、遊戲內即時設定與 5 分頁操作說明（含即時顯示 XInput／手把連線狀態）。
  - **雙窗格背包與容器清單（`I`）**（含巢狀背包展開、`Backspace` 返回上一層與一鍵「全部拿取 `A`」）、**雙窗格隊友交換視窗（`G`）**、**全隊狀態與戰鬥 AI 切換（`P`）**。
  - **物品懸停提示框與屬性檢視（`hover_tooltip`）**：即時顯示傷害、射程、防禦 AC、MD 保暖度與剩餘彈藥數。
  - **戰爭迷霧互動探索地圖（`Tab`）**（支援地表／B1–B5 與縮放平移）、**自動化冒險日誌（`J`）**（依 NPC 歸檔繁中對話與線索）、**統一底部智慧線索列**與對話數量選擇列。

### B. SE《洪荒帝國》與 MD《火星之旅》文本與畫面打磨
- **文本覆蓋率 100.0%**：SE 可顯示文本 **3,676 / 3,676**、MD 可顯示文本 **5,491 / 5,491**（含全 31 本書籍、中後期過場字幕與 SE UI 字串 `0d22c5c`）。
- **1990/1991 台灣軟體世界原版手冊權威校對**（`eb8ed14`、`87f02d2`）：SE 定名《洪荒帝國》、`moonstone` → 月之石、`Eodon` → 伊歐登、`Dr. Rafkin` → 瑞弗金、三大圖騰 → 海路茲／阿法茲／摩塔茲；MD 定名《火星之旅》；舊譯名皆入 `authority_glossary.json` 的 `avoid` 與 `aliases_zh`。
- **畫面與排版修正**：
  - SE／MD 共用 Window 1 滑鼠懸停無殘影修正（`8c22f74`）：抑制延遲刷新英文字元並強化游標邊緣還原。
  - MD 標題主選單高解析繁中覆層（`MDMENU.LZC`，保留原版金色雕花邊框並修正返回選單字幕殘留 `22f441c`）、Intro 6 張金色默片字幕卡、佛洛伊德創角問答 `$P` 動態替換與折行修正、黃銅拉桿直式中文與游標還原。

### C. 三平台開箱即玩包、免安裝 Python 3.12 啟動器、社群回報修復與 CI（`dd161b3`..`v1.0.4`）
- **統一圖形化啟動器、自動更新、Roland MT-32 與隔離副本保護（`tools/wou_launcher.py`、`tools/wou_updater.py`、`scripts/play_wou_zhtw.{ps1,sh}`、`runtime/dosboxx/wou_zh_dosbox.cpp`）**：
  - 黑金雙卡首頁（SE／MD 並排）、各作獨立設定頁（`config/user_settings.json` schema v2）、一鍵「備份並重設為乾淨初始存檔」、全套現代化功能與原版密技開關。
  - **`v1.0.4` 新增功能與修正**：
    - **Roland MT-32 音樂裝置與 `user_override.conf`**：設定頁新增 2×2 音樂裝置選項（AdLib／Roland MT-32 內建 Munt＋ROM 即時驗證／Roland MT-32 外部 MIDI／靜音），自動同步隔離副本 `CONFIG.SE`／`CONFIG.MD`（`v m r330`／`v m a388`），補譯 SE／MD 遊戲內 `Initializing Roland...`／`done!\n`（「正在初始化 Roland 音源……完成！」），支援 `local/play/{se,md}/user_override.conf` 疊加設定不覆寫，並於 macOS／Linux CI 移除 `--disable-mt32` 使三平台一致內建 Munt。
    - **起始頁檢查更新與一鍵自動就地更新（`tools/wou_updater.py`）**：背景 6 小時 TTL 快取檢查＋手動即時檢查，支援統一 Release 頁與獨立 Tag；強制驗證 `.sha256` 與包內 `SHA256SUMS.txt`，透過獨立交接腳本（`apply_update.ps1`／`apply_update.sh`）於退出後僅覆蓋程式檔並完整保留 `local/` 存檔與 `config/*.json`，偵測 `.git/` 開發目錄自動防呆。
    - **遊戲視窗內隱藏系統游標**：於 `play_wou_zhtw.{ps1,sh}` 加入 `[dos] int33 hide host cursor when polling=true`，進入遊戲畫面隱藏雙游標、移出視窗或選單列無縫恢復。
  - **Issue #2 修正（`74b1056`、`06a3c8e`、`d5bfdab`）**：
    - GUI `probe_game_dir()` 與雙平台啟動腳本同步驗證 `GAME.EXE` 與 `SAVAGE.EXE`／`MARTIAN.EXE` 兩支執行檔的 SHA-256；若既有隔離副本 `local/play/{se,md}` 過期或雜湊不符、但使用者設定的 GOG 目錄通過驗證，啟動時將自動以 `Sync-IsolatedWorkCopy`／`sync_isolated_work_copy` 重新同步非存檔檔案並**完整保留 `SAVEGAME`**（同時避開 PowerShell 5.1 `Copy-Item -Recurse` 巢狀複製地雷，並於 `[REJECT]` 印出實際檢查路徑）。
    - SE 標題主選單改依原版 `SAVAGE.EXE` VGA 實際繪製列數動態顯示 3 列或 4 列（未建立新角色時隱藏「繼續冒險」並鎖定 `se_menu_count = 3`），並為 SE／MD 滑鼠點擊步進器新增步數上限（`se_menu_steps_left = 8`），徹底杜絕選項反白無限輪迴。
  - **Issue #3 修正（`74b1056`、`adc1dad`）**：針對 macOS Aqua 主題強制將 `tk.Button` 繪成白底膠囊導致淺金文字難以辨識，導入跨平台 `make_button()`（macOS 採深色 `tk.Label` 搭配 hover／按壓／鍵盤與 `pointinghand` 游標，Windows／Linux 維持扁平 `tk.Button`），並套用 macOS `PingFang TC`／`Menlo` 字型、修正 macOS 小 delta `<MouseWheel>` 捲動（完整保留 Linux HiDPI 與 X11 滾輪）及修正 macOS `/bin/bash 3.2` 全形標點前 `${VAR}` 大括號展開。
- **macOS Apple Silicon（arm64）移植與 PR #1 合併（`dd161b3`、`a339094`、`508c7a3`）**：
  - `.github/workflows/build-macos.yml`（`macos-15` runner）：編譯 DOSBox-X 內建靜態原生 SDL 2.x + FreeType，`dylibbundler` 封裝相依 `.dylib` 與 ad-hoc 簽章，並支援可選 `release_tag` 上傳至統一 Release 頁。
  - 自動偵測 `/Applications/*.app` 與 `~/Applications/*.app` 內的 GOG macOS 版 `Contents/Resources/game/{SAVAGE,MARTIAN}`（兼容尾斜線與大小寫敏感 APFS）；無 Tk 時自動退回終端機選單並以 Finder 對話框選取遊戲目錄（寫入 `config/local.json` 前先驗證含遊戲子目錄）。
- **零依賴免安裝 Python 3.12 + Tk 內嵌（`7399c70`、`e40a6f2`、`5c28a7a`、`aef8dd8`）**：
  - 新增 `tools/fetch_portable_python.py`，三平台入口腳本（`scripts/launch_wou_zhtw.bat`、`開始遊玩_創世紀外傳繁中版.command`、`開始遊玩_創世紀外傳繁中版.sh`、`scripts/play_wou_zhtw.sh`）優先使用壓縮包內 `python/`，開發者 `git clone` 時自動回退系統 Python。
  - **Windows x64**：改由 `python.org` 官方 3.12.10 `amd64` 5 個 PSF 數位簽章 MSI（`core`、`exe`、`lib`、`tcltk`、`ucrt`，全部鎖定 SHA-256）以 `msiexec /a` 純解壓提取，移除未簽章 `tix84.dll` 與 `nmakehlp.exe`，並強制執行 `Get-AuthenticodeSignature` 驗證（**78 / 78 支 `.exe`/`.dll`/`.pyd` 均為 Valid 官方簽章**）；已於乾淨 Windows 實機驗證**不再被 Windows Defender 病毒防護攔截**。
  - **macOS arm64**：CI 自動下載 SHA-256 驗證之 `python-build-standalone` 3.12.16 並安裝 Pillow，對所有二進位／`.dylib`／`.so` 執行 ad-hoc `codesign`，解壓後以 `env -i PATH=/usr/bin:/bin` 實測載入 `tkinter` 與 `PIL.ImageFont`。
  - **Linux x86_64（`.github/workflows/build-linux.yml`、`ubuntu-22.04` / glibc 2.35）**：
    - 編譯 SDL2 + FreeType `dosbox-x`（`strip --strip-unneeded`）並封裝非核心 `.so`（含 `libxkbfile.so.1` 與 `$ORIGIN/libs` RPATH）。
    - 重編官方 `tcltk/tk` `core-9-0-4` 啟用 `--enable-xft` 取代 `python-build-standalone` 預設無 Xft 之 `libtcl9tk9.0.so`，並封裝 `libXft.so.2`；`開始遊玩_創世紀外傳繁中版.sh` 自動生成本機 `local/fontconfig.conf` 指向包內 `jf-openhuninn-2.1.ttf`，使零系統中文字型環境亦能顯示清晰繁中啟動頁。
    - `tools/wou_launcher.py` 於 Linux 下自動提高 HiDPI `tk scaling`（1.75／1.55）、支援 X11 `<Button-4>`/`<Button-5>` 滾輪與依滑鼠位置開窗（避開不規則多螢幕死角）。
    - 已於本機 Ubuntu 26.04 LTS（WSL2 / WSLg）完成 `ldd` 0 缺庫、Tk Xft 粉圓中文渲染與 SE／MD 雙作實機啟動驗證，並經真實 Linux 玩家實機測試回報 OK！
- **Stale Binary 防呆機制（`9776ed8`）**：
  - `tools/package_release.py` 打包前強制驗證 `dosbox-x` 內含 `WOU_ZH_ENABLED` 與 `WOU_ZH_GAMEPAD` 標記，且檔案 mtime 不得早於 `runtime/dosboxx/wou_zh*` 原始檔，防止跨機拉碼後誤包舊版二進位檔。
- **目前 GitHub Release 已上架資產（最新獨立頁 [`v1.0.4` Release](https://github.com/pmanyeh/Worlds-of-Ultima-for-zh/releases/tag/v1.0.4)，共 6 檔；歷史版保留於 [`v1.0.0-beta.1`](https://github.com/pmanyeh/Worlds-of-Ultima-for-zh/releases/tag/v1.0.0-beta.1)）**：
  - **`v1.0.4`（最新三平台開箱包）**：
    - `Worlds-of-Ultima-zhTW-v1.0.4-win64.zip`（29.1 MB，SHA-256 `222f22d267c50f6566d336866372c72f1167e318a5378a00571afbf23655a0d3`）：含 Roland MT-32 支援＋`user_override.conf`＋自動更新器＋隱藏系統雙游標＋100% PSF 官方簽章 Python 3.12.10/Tk＋粉圓字型＋雙作翻譯包；乾淨 PATH 隔離解壓冒煙通過。
    - `Worlds-of-Ultima-zhTW-v1.0.4-macos-arm64.zip`（39.3 MB，SHA-256 `58857c1d3724765008bfb55d664e7ea169f8af23a7bbab59f6b10c1648e08fa2`，CI Run `#49122511045`）：靜態 SDL2 + 內建 Munt MT-32 `dosbox-x`＋免安裝 Python 3.12.16/Tk/Pillow＋自動更新器＋粉圓字型＋雙作翻譯包。
    - `Worlds-of-Ultima-zhTW-v1.0.4-linux-x64.tar.gz`（48.4 MiB，SHA-256 `4c0e0b1d6093cc3bcca6f90df47189755c476f76f09a6334b602ba8092f27064`，CI Run `#49122529699`）：SDL2 + FreeType + 內建 Munt MT-32 `dosbox-x`＋Xft Tk 9.0.4 免安裝 Python 3.12.16/Pillow＋自動更新器＋粉圓字型＋雙作翻譯包。
  - **`v1.0.3`（已上架三平台）**：
    - `Worlds-of-Ultima-zhTW-v1.0.3-win64.zip`（28.3 MB，SHA-256 `f3b418875a70cef10e38a1b15b72827773b386eac6f740449c71b7a8969c264e`）
    - `Worlds-of-Ultima-zhTW-v1.0.3-macos-arm64.zip`（39.2 MB，SHA-256 `d6c9a60091a0aa1f384162b1d6dbb3a19a4381a45fb3fe2577f75c97f4b4fe72`，CI Run `#47794658497`）
    - `Worlds-of-Ultima-zhTW-v1.0.3-linux-x64.tar.gz`（48.4 MiB，SHA-256 `8dca733be419575da0319707636a4374d06c5aafcb8538d9631185672782e7d2`，CI Run `#47794663256`）
  - **`v1.0.2`／`v1.0.1`（歷史保留）**：`v1.0.2`（`win64: 3cbaabcd...`、`macos-arm64: 8321c538...`、`linux-x64: e6564e40...`）與 `v1.0.1`（`win64: 8c5e3a02...`、`macos-arm64: 0d5d2fdd...`、`linux-x64: 6e9a331a...`）皆完整保留於同一 Release 頁。
  - `README.md` 與 `docs/RELEASE_NOTES_v1.0.0-beta.1.md` 已附上 8 張實機展示截圖並同步三平台 `v1.0.4` 檔名、更新重點與操作教學。

---

## 2. 換新電腦後如何接續環境

### 必要前置準備（位於 `.gitignore`，不會隨 Git 同步）
1. **Clone 或同步專案**：
   ```powershell
   git clone https://github.com/pmanyeh/Worlds-of-Ultima-for-zh.git
   cd Worlds-of-Ultima-for-zh
   ```
2. **準備未入版控的本機資產**：
   - GOG 原版 *The Savage Empire* 與 *Martian Dreams*（**不修改原版任何檔案**）。
   - 繁體中文字型檔（`fonts/jf-openhuninn-2.1.ttf`，SIL OFL 1.1）。
   - 複製 `config/local.example.json` 為 `config/local.json`，填入該電腦實際路徑（`gog_se_dir`、`gog_md_dir`、`font_path`、`dosbox_x_exe`）。
   - （選用）延續存檔進度：複製 `local/play/se/SAVAGE/SAVEGAME/` 與 `local/play/md/MARTIAN/SAVEGAME/`。
3. **重編修補版 Windows `dosbox-x.exe`**（需 Visual Studio 2022/2026 C++ Desktop 工具組＋DOSBox-X 原始碼樹於 `build/dosbox-x-wou`）：
   ```powershell
   # 1. 冪等同步最新 runtime/dosboxx/* 並套用補丁
   python runtime/dosboxx/apply_patch.py build/dosbox-x-wou

   # 2. 先確認沒有執行中的 dosbox-x.exe，再以 MSBuild 建置（VS 2026 用 v145；VS 2022 用 v143）
   $msbuild = & "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe" -latest -requires Microsoft.Component.MSBuild -find "MSBuild\**\Bin\MSBuild.exe" | Select-Object -First 1
   & $msbuild "build\dosbox-x-wou\vs\dosbox-x.vcxproj" /p:Configuration=Release /p:Platform=x64 /p:PlatformToolset=v145 /m /nologo /v:minimal
   ```

### 常用開發、驗證與發版指令
```powershell
# 1. 重建 SE / MD 翻譯包與 manifest.json（修改 translations/*.woupack 後執行，免重編 C++）
python -m tools.wou build --game all
python -m tools.wou lint --game all

# 2. 單元測試與受版控檔案合規稽核（每次 commit 前必跑）
python -m unittest discover -s tests -v
python tools/baseline_audit.py audit-tracked

# 3. 準備 Windows 官方 PSF 簽章免安裝 Python 並打包開箱即玩 ZIP
python tools/fetch_portable_python.py --platform win64 --output build/portable-python-win64
python tools/package_release.py --version v1.0.4 --out-of-the-box --platform win64 --python-dir build/portable-python-win64

# 4. 觸發 macOS Apple Silicon / Linux x86_64 CI 建置並上架至獨立 Release v1.0.4（push v1.0.4 tag 時 macOS 亦自動觸發）
gh workflow run build-macos.yml --ref master -f version=v1.0.4 -f release_tag=v1.0.4 -f publish_release=true
gh workflow run build-linux.yml --ref master -f version=v1.0.4 -f release_tag=v1.0.4 -f publish_release=true

# 5. 啟動圖形化首頁實測（Windows / WSL2 Linux）
.\開始遊玩_創世紀外傳繁中版.bat
```

---

## 3. 下一步待驗證與待辦清單（新 Session 接續重點）

1. **追蹤 `v1.0.4` 社群實測回饋（Roland MT-32、自動更新器、隱藏雙游標）與 MSI Claw 掌機驗證**：
   - `v1.0.4` 三平台皆已上架獨立 Release 頁，追蹤 Windows／macOS／Linux 玩家使用 MT-32 與未來一鍵自動更新的實測回饋。
   - MSI Claw 切至 **Gamepad Mode** 後按 **Start** 確認「操作說明 → 手把」顯示 `已偵測到 XInput 控制器（隨插即玩）`。
   - 若多虛擬手把環境下仍出現無反應（例如某虛擬手把佔住 XInput slot 0 但無輸入），可強化 `runtime/dosboxx/wou_zh_dosbox.cpp` 中 `WOU_ZH_TickGamepad()` 的 slot 選擇邏輯：每幀掃描 slot 0..3，優先切換至有實際按鍵／搖桿輸入的 slot。
2. **macOS Apple Silicon 實機驗證 `v1.0.4` 與 Steam Deck 實機回報**：
   - 確認未裝 Python / Homebrew 的 Mac 雙擊 `開始遊玩_創世紀外傳繁中版.command` 後，直接透過包內 `python/bin/python3` 開啟深色按鈕修正後的圖形啟動頁與即時字型預覽，且自動偵測 `/Applications/*.app` 與 SDL2 手把運作正常。
   - Linux 桌機與 Ubuntu 26.04 WSL2 已驗證通過；若有 Steam Deck / SteamOS 玩家回報，可追蹤其手把映射與全螢幕表現。
3. **雙作完整通關測試與翻譯潤稿（邁向 `v1.0.0` 正式版）**：
   - 持續 SE《洪荒帝國》與 MD《火星之旅》全支線實機遊玩，記錄未翻 UI、排版裁切、滑鼠／手把互動異常或名詞潤飾建議。
   - SE 具名／部族男性 NPC 譯名候補待實玩決定：`Larrifin`（拉里芬）、`Wamap`（瓦瑪普）、`Mawalan`（馬瓦蘭）。
4. **可選後續增強**：
   - Windows 版目前為維持 100% PSF 簽章未內附未簽章 Pillow `.pyd`；若希望設定頁預覽框直接呈現使用者所選 TTF 外觀，可研究以 Windows 原生 `gdi32.AddFontResourceExW(..., FR_PRIVATE, 0)` 載入字型給 Tk Label 顯示。

---

## 4. 開發踩坑備忘（給下一位 Agent／開發者）

- **嚴守授權與資產邊界**：不可在 Git 受版控檔案硬編私人絕對路徑，不可將 GOG 原版檔、私本存檔、反編譯碼、建置輸出（`upstream/`、`private/`、`local/`、`evidence/`、`build/`、`dist/`）提交入庫；每次提交前必跑 `python tools/baseline_audit.py audit-tracked`。
- **換機或 `git pull` 後必先同步補丁並重編 `dosbox-x.exe`**：`build/dosbox-x-wou/` 不在 Git 版控內；打包前務必執行 `python runtime/dosboxx/apply_patch.py build/dosbox-x-wou` 並重新編譯（`package_release.py` 現已內建 `verify_dosbox_binary()` 防呆攔截過期或未補丁之執行檔）。
- **Windows 免安裝 Python 必須維持官方 PSF 簽章來源**：`python-build-standalone` 的 Windows `pythonw.exe` 為 `NotSigned`，在乾淨 Windows 上會被 Windows Defender 病毒防護攔截；務必維持 `tools/fetch_portable_python.py --platform win64` 由 `python.org` 官方 MSI 提取並通過全數二進位 `Get-AuthenticodeSignature` 檢查的流程。
- **Linux `python-build-standalone` 預設無 Xft（`fontsystem=x11`）**：不可省略 `.github/workflows/build-linux.yml` 中從 `tcltk/tk` `core-9-0-4` 重編 `--enable-xft` `libtcl9tk9.0.so`、封裝 `libXft.so.2` 與 `libxkbfile.so.1`（極簡 Linux / Ubuntu 26.04 / WSL2 預設缺此兩庫）、以及 `開始遊玩_創世紀外傳繁中版.sh` 生成 `local/fontconfig.conf` 的流程；否則無系統中文字型的 Linux 上 Tk 啟動頁中文會空白。
- **PowerShell 5.1 純 ASCII、`Copy-Item` 巢狀目錄與 `-File` 布林陷阱**：`scripts/play_wou_zhtw.ps1` 不可包含任何非 ASCII 字元（CP950 安全）；布林開關必須維持 `[object]` 並經 `ConvertTo-WouBool` 轉換，不可改回 `[bool]`；複製隔離工作副本時不可直接對可能已存在的 `$WorkSub` 執行 `Copy-Item -Path $SrcSub -Destination $WorkSub -Recurse`（會巢狀產生 `SAVAGE\SAVAGE`），須透過 `Sync-IsolatedWorkCopy` 逐項同步並保留 `SAVEGAME`。
- **macOS `/bin/bash 3.2` 全形標點前變數展開陷阱**：macOS 預設 bash 3.2 在 `set -u` 下遇到 `$VAR（`、`$VAR》`、`$VAR。` 等「未加大括號變數緊接非 ASCII 字元」會誤判變數名並報 `unbound variable`；在 `.sh`／`.command` 中凡變數後緊接中文或全形標點一律寫為 `${VAR}`。
- **macOS Aqua `tk.Button` 白底覆寫陷阱**：macOS Aqua 會忽略 `tk.Button` 的 `bg` 強制繪成白底膠囊，`tools/wou_launcher.py` 新增按鈕一律使用 `make_button()`（勿直接新增 `tk.Button`）。
- **macOS / Linux 壓縮包權限與 symlink 保留**：發行包必須由 `tools/package_release.py` 產出（macOS ZIP 寫入 Unix `0o100755` 與 `0o120777` symlink；Linux 採原生 `.tar.gz`），切勿用一般 Windows GUI 壓縮工具重壓，否則會破壞執行權限與 `python/`／`.dylib`／`.so` 連結。
- **遊戲內存讀檔快捷鍵**：原版快捷鍵為 `Ctrl+S` 存檔、`Ctrl+R` 讀檔、`Ctrl+Q` / `Alt+X` 離開；亦可按 `Esc`（手把 `Start`）使用內建 6+2 多槽存讀檔管理。
