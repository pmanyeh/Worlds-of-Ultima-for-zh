# Worlds of Ultima 繁體中文化 `v1.0.4`（Windows ＋ macOS ＋ Linux 開箱即玩版）

> **首次安裝、完整 8 大現代化功能圖文導覽、GOG 原版免費領取連結、macOS Gatekeeper 解除與快捷鍵／手把速查表**，請參閱前一版完整說明：
> - [**`v1.0.0-beta.1` 完整發布說明與安裝教學**](https://github.com/pmanyeh/Worlds-of-Ultima-for-zh/releases/tag/v1.0.0-beta.1)
> - [**專案首頁 README.md**](https://github.com/pmanyeh/Worlds-of-Ultima-for-zh/blob/master/README.md)

---

## 本版（`v1.0.4`）更新內容

1. **Roland MT-32 原生音樂支援與進階 `user_override.conf` 持久設定**
   - 啟動器設定頁「二、語言、畫面與音樂音效」新增 **音樂裝置** 選擇（2×2 排版，高 DPI 不裁切）：
     - **AdLib 原版音樂（預設）**
     - **Roland MT-32（內建 Munt）**：支援瀏覽並即時驗證 MT-32 / CM-32L ROM 資料夾（`MT32_CONTROL.ROM` + `MT32_PCM.ROM` 或 `CM32L_*`，亦支援放於 `local/mt32-roms` 自動偵測），Windows / macOS / Linux 三平台皆已內建 Munt 模擬。
     - **Roland MT-32（外部 MIDI）**：可留空使用系統預設 MIDI 或填入 DOSBox-X `midiconfig`。
     - **靜音（關閉音樂與音效）**
   - 切換為 Roland MT-32 時會自動同步隔離工作副本內的 `CONFIG.SE`／`CONFIG.MD`（絕不修改原版 GOG 資料夾），確保《洪荒帝國》與《火星之旅》從標題選單進入主遊戲皆全程使用 Roland 音效。
   - 補譯 SE／MD 遊戲內 Roland 初始化訊息（`Initializing Roland...done!` → **「正在初始化 Roland 音源……完成！」**）。
   - 新增持久自訂設定檔 **`local/play/{se,md}/user_override.conf`**（可於設定頁第四節一鍵開啟編輯）：每次啟動會以 `-conf` 疊加套用於自動生成的設定檔之後，進階玩家自訂 `[midi]`、`[mixer]`、`[sblaster]` 等 DOSBox-X 參數不再於重啟時被覆寫。

2. **起始頁「檢查更新」與一鍵自動就地更新**
   - 首頁新增「**檢查更新**」按鈕並支援啟動時背景靜默檢查（6 小時快取、離線自動略過，可於更新視窗自由關閉）。
   - 發現新版本時於首頁顯示更新橫幅，點擊可檢視更新內容並執行「**立即自動更新並重啟**」：下載前強制驗證 `.sha256` 與套件內 `SHA256SUMS.txt`，於啟動器退出後透過獨立腳本僅更新程式與譯文，**完整保留 `local/` 所有存檔、多槽存檔、探索地圖、冒險日誌、`user_override.conf` 以及 `config/` 個人設定**（Git 開發目錄或唯讀資料夾自動防呆，改提供手動下載頁連結）。

3. **遊戲畫面內自動隱藏系統游標（修正雙游標重疊）**
   - 於三平台啟動腳本啟用 DOSBox-X 原生 `[dos] int33 hide host cursor when polling=true`：滑鼠移入遊戲畫面內時自動隱藏作業系統游標、僅顯示遊戲內游標（開啟 `Esc`／背包／隊伍／地圖／日誌等高解析介面時顯示專屬高解析游標）；滑鼠移出遊戲視窗或移至上方選單列時系統游標自動無縫恢復，無需鎖定滑鼠。

---

## 下載對應版本（三平台開箱即玩）

| 作業系統 | 下載檔名 | 解壓根目錄啟動入口 |
|---|---|---|
| **Windows 10 / 11 (x64)** | `Worlds-of-Ultima-zhTW-v1.0.4-win64.zip` | `開始遊玩_創世紀外傳繁中版.bat` |
| **macOS Apple Silicon (M1–M4, arm64)** | `Worlds-of-Ultima-zhTW-v1.0.4-macos-arm64.zip` | `開始遊玩_創世紀外傳繁中版.command` |
| **Linux (x86_64 / Steam Deck)** | `Worlds-of-Ultima-zhTW-v1.0.4-linux-x64.tar.gz` | `開始遊玩_創世紀外傳繁中版.sh` |

> **從舊版（`v1.0.1`～`v1.0.3`）升級提醒**：
> - 解壓 `v1.0.4` 後，將舊版資料夾中的 **`local/`**（含全部存檔、多槽存檔、地圖與日誌）與 **`config/local.json`、`config/user_settings.json`** 複製進新版資料夾即可無縫延續進度（或直接覆蓋舊版程式檔，切勿刪除 `local/`）。
> - 升級至 `v1.0.4` 後，未來有新版本時即可直接在啟動器首頁一鍵自動更新！
> - 詳細三平台安裝步驟、macOS `xattr -cr .` 指令與常見問題，請參閱 [**`v1.0.0-beta.1` 完整說明**](https://github.com/pmanyeh/Worlds-of-Ultima-for-zh/releases/tag/v1.0.0-beta.1)。
