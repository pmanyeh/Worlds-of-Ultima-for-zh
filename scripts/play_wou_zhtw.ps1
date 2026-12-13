<#
.SYNOPSIS
    Worlds of Ultima zh-TW High-Res Launcher (0-byte modification to GOG originals)

.DESCRIPTION
    Verifies GOG EXE SHA-256, launches The Savage Empire (SE) or Martian Dreams (MD)
    in an isolated player working copy (local\play\{se,md}), and reads optional user
    preferences from config\user_settings.json (for future Settings UI integration).

    Supported options:
      -Mode zh|en            (Traditional Chinese high-res vs pure English fallback)
      -Scale 2x|3x|4x|5x     (Default: 4x = 1280x800 native 28px CJK; 2x=640x400, 3x=960x600, 5x=1600x1000)
      -Width / -Height       (Optional explicit window size, overrides -Scale windowresolution)
      -Fullscreen            (Launch in fullscreen mode)
      -HudLabels:$false      (Disable optional HUD lever/icon/menu Chinese labels)
      -DisableIme:$false     (Keep Windows Chinese IME active on start; default disables IME for hotkeys)
      -ControlScheme u7|classic (Default: u7 = Ultima VII mouse controls; classic = original 1990 mouse)
      -DirectGame            (Skip official title menu SAVAGE.EXE/MARTIAN.EXE, boot GAME.EXE)
      -BackupSaves           (Create timestamped SAVEGAME backup before launch)

.EXAMPLE
    .\scripts\play_wou_zhtw.ps1 -Game se
    .\scripts\play_wou_zhtw.ps1 -Game md -Scale 3x
    .\scripts\play_wou_zhtw.ps1 -Game se -Fullscreen
    .\scripts\play_wou_zhtw.ps1 -Game md -Mode en
#>
[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)]
    [ValidateSet("se", "md")]
    [string]$Game,

    [ValidateSet("zh", "en")]
    [string]$Mode = "zh",

    [ValidateSet("", "2x", "3x", "4x", "5x")]
    [string]$Scale = "",

    [int]$Width = 0,

    [int]$Height = 0,

    [switch]$Fullscreen,

    [object]$HudLabels = $true,

    [object]$DisableIme = $true,

    [ValidateSet("", "u7", "classic")]
    [string]$ControlScheme = "",

    [object]$U7Drag = $true,

    [object]$U7AutoWalk = $true,

    [object]$U7DblClick = $true,

    [object]$HoverTooltip = $true,

    [object]$CombatHud = $true,

    [object]$ContextMenu = $true,

    [object]$QuickHeal = $true,

    [object]$GamepadEnabled = $true,

    [string]$TitleFontPath = "",

    [switch]$DirectGame,

    [switch]$BackupSaves,

    [object]$CheatDebugKeys = $false,

    [object]$CheatGodMode = $false,

    [object]$CheatNoClip = $false,

    [ValidateSet("", "adlib", "mt32", "midi", "none")]
    [string]$MusicDevice = "",

    [string]$Mt32RomDir = "",

    [string]$MidiConfig = "",

    [string]$GameDir = "",

    [string]$FontPath = "",

    [string]$DosboxExe = "",

    [string]$WorkDir = ""
)

Set-StrictMode -Version Latest
$ErrorActionPreference = "Stop"

function ConvertTo-WouBool {
    param([object]$Val, [bool]$Default = $false)
    if ($null -eq $Val) { return $Default }
    if ($Val -is [bool]) { return $Val }
    if ($Val -is [int] -or $Val -is [long]) { return ([long]$Val -ne 0) }
    $s = ([string]$Val).Trim().ToLowerInvariant()
    if ($s -in @("1", "true", "`$true", "yes", "on")) { return $true }
    if ($s -in @("0", "false", "`$false", "no", "off", "")) { return $false }
    return $Default
}

$HudLabels      = ConvertTo-WouBool $HudLabels $true
$DisableIme     = ConvertTo-WouBool $DisableIme $true
$U7Drag         = ConvertTo-WouBool $U7Drag $true
$U7AutoWalk     = ConvertTo-WouBool $U7AutoWalk $true
$U7DblClick     = ConvertTo-WouBool $U7DblClick $true
$HoverTooltip   = ConvertTo-WouBool $HoverTooltip $true
$CombatHud      = ConvertTo-WouBool $CombatHud $true
$ContextMenu    = ConvertTo-WouBool $ContextMenu $true
$QuickHeal      = ConvertTo-WouBool $QuickHeal $true
$GamepadEnabled = ConvertTo-WouBool $GamepadEnabled $true
$CheatDebugKeys = ConvertTo-WouBool $CheatDebugKeys $false
$CheatGodMode   = ConvertTo-WouBool $CheatGodMode $false
$CheatNoClip    = ConvertTo-WouBool $CheatNoClip $false

$Root = (Resolve-Path (Join-Path $PSScriptRoot "..")).Path

# Known GOG EXE SHA-256 allowlist (Route A: 0 bytes modified)
$KnownHashes = @{
    se = @{
        subdir        = "SAVAGE"
        config_file   = "CONFIG.SE"
        game_exe      = "GAME.EXE"
        game_sha256   = "19d1b76efdd14b70122d99b74243e37456602a34f8123644a37c2f0ef0ff2122"
        launch_exe    = "SAVAGE.EXE"
        launch_sha256 = "764e75a02eb904b5a954706e6fb02c61f29d7f248e8f6dfcc6cbce3be3d5a90e"
        title         = "The Savage Empire (SE)"
    }
    md = @{
        subdir        = "MARTIAN"
        config_file   = "CONFIG.MD"
        game_exe      = "GAME.EXE"
        game_sha256   = "c96758de1fb64ed223ca818762c82039d9420adca1a9d6a06a95ee9c515df8f3"
        launch_exe    = "MARTIAN.EXE"
        launch_sha256 = "15e781a05d2db61cfc72e6ae5c8d84e16767efd6c0300b2bded69d444828c38c"
        title         = "Martian Dreams (MD)"
    }
}

$Info = $KnownHashes[$Game]

# 1. Load optional config/local.json and config/user_settings.json
$LocalCfg = $null
$LocalCfgPath = Join-Path $Root "config\local.json"
if (Test-Path $LocalCfgPath) {
    try {
        $LocalCfg = Get-Content -Raw -Encoding UTF8 $LocalCfgPath | ConvertFrom-Json
    } catch {
        Write-Warning "Failed to parse config/local.json: $($_.Exception.Message)"
    }
}

$UserCfg = $null
$UserCfgPath = Join-Path $Root "config\user_settings.json"
if (Test-Path $UserCfgPath) {
    try {
        $UserCfg = Get-Content -Raw -Encoding UTF8 $UserCfgPath | ConvertFrom-Json
    } catch {
        Write-Warning "Failed to parse config/user_settings.json: $($_.Exception.Message)"
    }
}

# Resolve per-game settings block from config/user_settings.json (supports v2 per-game and v1 flat)
$GameCfg = $null
if ($UserCfg) {
    if ($UserCfg.PSObject.Properties["games"] -and $UserCfg.games -and $UserCfg.games.PSObject.Properties[$Game]) {
        $GameCfg = $UserCfg.games.$Game
    } else {
        $GameCfg = $UserCfg
    }
}

# Apply user_settings.json defaults (explicit CLI parameters always win)
if (!$PSBoundParameters.ContainsKey("Mode") -and $GameCfg -and $GameCfg.PSObject.Properties["mode"] -and ![string]::IsNullOrWhiteSpace([string]$GameCfg.mode)) {
    $m = ([string]$GameCfg.mode).ToLowerInvariant()
    if ($m -eq "zh" -or $m -eq "en") { $Mode = $m }
}
if ([string]::IsNullOrWhiteSpace($Scale)) {
    if ($GameCfg -and $GameCfg.PSObject.Properties["scale"] -and ![string]::IsNullOrWhiteSpace([string]$GameCfg.scale)) {
        $Scale = [string]$GameCfg.scale
    } else {
        $Scale = "4x"
    }
}
if ($Width -le 0 -and $GameCfg -and $GameCfg.PSObject.Properties["window_width"]) {
    $Width = [int]$GameCfg.window_width
}
if ($Height -le 0 -and $GameCfg -and $GameCfg.PSObject.Properties["window_height"]) {
    $Height = [int]$GameCfg.window_height
}
$UseFullscreen = [bool]$Fullscreen
if (!$PSBoundParameters.ContainsKey("Fullscreen") -and $GameCfg -and $GameCfg.PSObject.Properties["fullscreen"]) {
    $UseFullscreen = [bool]$GameCfg.fullscreen
}
if (!$PSBoundParameters.ContainsKey("HudLabels") -and $GameCfg -and $GameCfg.PSObject.Properties["hud_labels"]) {
    $HudLabels = [bool]$GameCfg.hud_labels
}
if (!$PSBoundParameters.ContainsKey("DisableIme") -and $GameCfg -and $GameCfg.PSObject.Properties["disable_ime_on_start"]) {
    $DisableIme = [bool]$GameCfg.disable_ime_on_start
}
if ([string]::IsNullOrWhiteSpace($ControlScheme)) {
    if ($GameCfg -and $GameCfg.PSObject.Properties["control_scheme"] -and ![string]::IsNullOrWhiteSpace([string]$GameCfg.control_scheme)) {
        $ControlScheme = ([string]$GameCfg.control_scheme).ToLowerInvariant()
    } else {
        $ControlScheme = "u7"
    }
}
if ($ControlScheme -ne "u7" -and $ControlScheme -ne "classic") {
    $ControlScheme = "u7"
}
if (!$PSBoundParameters.ContainsKey("U7Drag") -and $GameCfg -and $GameCfg.PSObject.Properties["u7_drag"]) {
    $U7Drag = [bool]$GameCfg.u7_drag
}
if (!$PSBoundParameters.ContainsKey("U7AutoWalk") -and $GameCfg -and $GameCfg.PSObject.Properties["u7_autowalk"]) {
    $U7AutoWalk = [bool]$GameCfg.u7_autowalk
}
if (!$PSBoundParameters.ContainsKey("U7DblClick") -and $GameCfg -and $GameCfg.PSObject.Properties["u7_dblclick"]) {
    $U7DblClick = [bool]$GameCfg.u7_dblclick
}
if (!$PSBoundParameters.ContainsKey("HoverTooltip") -and $GameCfg -and $GameCfg.PSObject.Properties["hover_tooltip"]) {
    $HoverTooltip = [bool]$GameCfg.hover_tooltip
}
if (!$PSBoundParameters.ContainsKey("CombatHud") -and $GameCfg -and $GameCfg.PSObject.Properties["combat_hud"]) {
    $CombatHud = [bool]$GameCfg.combat_hud
}
if (!$PSBoundParameters.ContainsKey("ContextMenu") -and $GameCfg -and $GameCfg.PSObject.Properties["context_menu"]) {
    $ContextMenu = [bool]$GameCfg.context_menu
}
if (!$PSBoundParameters.ContainsKey("QuickHeal") -and $GameCfg -and $GameCfg.PSObject.Properties["quick_heal"]) {
    $QuickHeal = [bool]$GameCfg.quick_heal
}
if (!$PSBoundParameters.ContainsKey("GamepadEnabled") -and $GameCfg -and $GameCfg.PSObject.Properties["gamepad_enabled"]) {
    $GamepadEnabled = [bool]$GameCfg.gamepad_enabled
}
if (!$PSBoundParameters.ContainsKey("DirectGame") -and $GameCfg -and $GameCfg.PSObject.Properties["direct_game"] -and [bool]$GameCfg.direct_game) {
    $DirectGame = $true
}
if (!$PSBoundParameters.ContainsKey("BackupSaves") -and $GameCfg -and $GameCfg.PSObject.Properties["backup_saves"] -and [bool]$GameCfg.backup_saves) {
    $BackupSaves = $true
}
if (!$PSBoundParameters.ContainsKey("CheatDebugKeys") -and $GameCfg -and $GameCfg.PSObject.Properties["cheat_debug_keys"]) {
    $CheatDebugKeys = [bool]$GameCfg.cheat_debug_keys
}
if (!$PSBoundParameters.ContainsKey("CheatGodMode") -and $GameCfg -and $GameCfg.PSObject.Properties["cheat_god_mode"]) {
    $CheatGodMode = [bool]$GameCfg.cheat_god_mode
}
if (!$PSBoundParameters.ContainsKey("CheatNoClip") -and $GameCfg -and $GameCfg.PSObject.Properties["cheat_noclip"]) {
    $CheatNoClip = [bool]$GameCfg.cheat_noclip
}
if ([string]::IsNullOrWhiteSpace($GameDir) -and $GameCfg -and $GameCfg.PSObject.Properties["game_dir"] -and ![string]::IsNullOrWhiteSpace([string]$GameCfg.game_dir)) {
    $GameDir = [string]$GameCfg.game_dir
}
if ([string]::IsNullOrWhiteSpace($FontPath) -and $GameCfg -and $GameCfg.PSObject.Properties["font_path"] -and ![string]::IsNullOrWhiteSpace([string]$GameCfg.font_path)) {
    $FontPath = [string]$GameCfg.font_path
}
if ([string]::IsNullOrWhiteSpace($TitleFontPath) -and $GameCfg -and $GameCfg.PSObject.Properties["title_font_path"] -and ![string]::IsNullOrWhiteSpace([string]$GameCfg.title_font_path)) {
    $TitleFontPath = [string]$GameCfg.title_font_path
}
if ([string]::IsNullOrWhiteSpace($MusicDevice)) {
    if ($GameCfg -and $GameCfg.PSObject.Properties["music_device"] -and ![string]::IsNullOrWhiteSpace([string]$GameCfg.music_device)) {
        $MusicDevice = ([string]$GameCfg.music_device).ToLowerInvariant()
    } else {
        $MusicDevice = "adlib"
    }
}
if ($MusicDevice -notin @("adlib", "mt32", "midi", "none")) {
    $MusicDevice = "adlib"
}
if ([string]::IsNullOrWhiteSpace($Mt32RomDir) -and $GameCfg -and $GameCfg.PSObject.Properties["mt32_rom_dir"] -and ![string]::IsNullOrWhiteSpace([string]$GameCfg.mt32_rom_dir)) {
    $Mt32RomDir = [string]$GameCfg.mt32_rom_dir
}
if ([string]::IsNullOrWhiteSpace($Mt32RomDir) -and $LocalCfg -and $LocalCfg.PSObject.Properties["mt32_rom_dir"] -and ![string]::IsNullOrWhiteSpace([string]$LocalCfg.mt32_rom_dir)) {
    $Mt32RomDir = [string]$LocalCfg.mt32_rom_dir
}
if ([string]::IsNullOrWhiteSpace($Mt32RomDir)) {
    $DefaultRomDir = Join-Path $Root "local\mt32-roms"
    if (Test-Path -Path $DefaultRomDir -PathType Container) { $Mt32RomDir = $DefaultRomDir }
}
if ([string]::IsNullOrWhiteSpace($MidiConfig) -and $GameCfg -and $GameCfg.PSObject.Properties["midi_config"] -and ![string]::IsNullOrWhiteSpace([string]$GameCfg.midi_config)) {
    $MidiConfig = [string]$GameCfg.midi_config
}

# 2. Resolve GOG game directory
if ([string]::IsNullOrWhiteSpace($GameDir)) {
    if ($LocalCfg) {
        $prop = if ($Game -eq "se") { "gog_se_dir" } else { "gog_md_dir" }
        if ($LocalCfg.PSObject.Properties[$prop]) {
            $GameDir = [string]$LocalCfg.$prop
        }
    }
}
if ([string]::IsNullOrWhiteSpace($GameDir)) {
    $DefaultGog = if ($Game -eq "se") {
        "C:\GOG Games\The Savage Empire"
    } else {
        "C:\GOG Games\Martian Dreams"
    }
    if (Test-Path $DefaultGog) { $GameDir = $DefaultGog }
}

# 3. Resolve patched DOSBox-X executable
if ([string]::IsNullOrWhiteSpace($DosboxExe)) {
    $Candidates = @(
        (Join-Path $Root "dosbox-x\dosbox-x.exe"),
        (Join-Path $Root "build\dosbox-x-wou\bin\x64\Release\dosbox-x.exe")
    )
    foreach ($c in $Candidates) {
        if (Test-Path $c) { $DosboxExe = $c; break }
    }
}
if ([string]::IsNullOrWhiteSpace($DosboxExe) -or !(Test-Path $DosboxExe)) {
    Write-Host "[ERROR] Patched dosbox-x.exe not found." -ForegroundColor Red
    Write-Host "Check dosbox-x\dosbox-x.exe or build\dosbox-x-wou\bin\x64\Release\dosbox-x.exe, or pass -DosboxExe."
    exit 3
}

# 4. Resolve Traditional Chinese font
if ($Mode -eq "zh") {
    if ([string]::IsNullOrWhiteSpace($FontPath)) {
        if ($LocalCfg -and $LocalCfg.PSObject.Properties["font_path"]) {
            $FontPath = [string]$LocalCfg.font_path
        }
    }
    if ([string]::IsNullOrWhiteSpace($FontPath) -or !(Test-Path $FontPath)) {
        $BundledFont = Join-Path $Root "fonts\jf-openhuninn-2.1.ttf"
        if (Test-Path $BundledFont) { $FontPath = $BundledFont }
    }
    if ([string]::IsNullOrWhiteSpace($FontPath) -or !(Test-Path $FontPath)) {
        Write-Host "[ERROR] Traditional Chinese font not found (recommended: jf-openhuninn-2.1.ttf)." -ForegroundColor Red
        Write-Host "Set font_path in config\local.json or place jf-openhuninn-2.1.ttf in fonts\."
        exit 4
    }
}

function Resolve-GameSubdir {
    param([string]$BaseDir, [string]$SubdirName)
    if ([string]::IsNullOrWhiteSpace($BaseDir) -or !(Test-Path $BaseDir)) { return "" }
    $direct = Join-Path $BaseDir $SubdirName
    if (Test-Path -Path $direct -PathType Container) { return $direct }
    if ((Split-Path -Leaf $BaseDir).ToUpperInvariant() -eq $SubdirName.ToUpperInvariant() -and (Test-Path -Path $BaseDir -PathType Container)) {
        return $BaseDir
    }
    return ""
}

function Test-ExeSha256 {
    param([string]$Dir, [string]$ExeName, [string]$ExpectedSha)
    $p = Join-Path $Dir $ExeName
    if (!(Test-Path -Path $p -PathType Leaf)) { return $false }
    $actual = (Get-FileHash -Algorithm SHA256 -Path $p).Hash.ToLowerInvariant()
    return ($actual -eq $ExpectedSha)
}

function Sync-IsolatedWorkCopy {
    param([string]$SrcSub, [string]$WorkSub, [string]$WorkDir)
    New-Item -ItemType Directory -Force -Path $WorkDir | Out-Null
    New-Item -ItemType Directory -Force -Path $WorkSub | Out-Null
    foreach ($item in @(Get-ChildItem -Path $SrcSub -Force)) {
        if ($item.Name.ToUpperInvariant() -eq "SAVEGAME") { continue }
        $dst = Join-Path $WorkSub $item.Name
        if ($item.PSIsContainer) {
            if (Test-Path $dst) { Remove-Item -Path $dst -Recurse -Force }
            Copy-Item -Path $item.FullName -Destination $dst -Recurse -Force
        } else {
            Copy-Item -Path $item.FullName -Destination $dst -Force
        }
    }
    $InitSaveSrc = Join-Path $SrcSub "SAVEGAME"
    $WorkSaveDst = Join-Path $WorkSub "SAVEGAME"
    if ((Test-Path -Path $InitSaveSrc -PathType Container) -and !(Test-Path -Path $WorkSaveDst)) {
        Copy-Item -Path $InitSaveSrc -Destination $WorkSaveDst -Recurse -Force
    }
    $InitSaveDst = Join-Path $WorkDir "SAVEGAME_INIT"
    if ((Test-Path -Path $InitSaveSrc -PathType Container) -and !(Test-Path -Path $InitSaveDst)) {
        Copy-Item -Path $InitSaveSrc -Destination $InitSaveDst -Recurse -Force
    }
}

# 5. Prepare isolated player working copy (separate from automated test local\work-copy; NEVER touches GOG dir)
if ([string]::IsNullOrWhiteSpace($WorkDir)) {
    $WorkDir = Join-Path $Root "local\play\$Game"
}
$WorkSub = Join-Path $WorkDir $Info.subdir
$SrcSub = Resolve-GameSubdir -BaseDir $GameDir -SubdirName $Info.subdir
$WorkGamePath = Join-Path $WorkSub $Info.game_exe
$WorkLaunchPath = Join-Path $WorkSub $Info.launch_exe

$NeedsInit = !(Test-Path -Path $WorkGamePath -PathType Leaf) -or (!$DirectGame -and !(Test-Path -Path $WorkLaunchPath -PathType Leaf))
if ($NeedsInit) {
    if ([string]::IsNullOrWhiteSpace($SrcSub)) {
        if ([string]::IsNullOrWhiteSpace($GameDir) -or !(Test-Path $GameDir)) {
            Write-Host "[ERROR] GOG directory not found for $($Info.title)." -ForegroundColor Red
            Write-Host "Use the Launcher Settings page, or copy config\local.example.json to config\local.json and set gog_${Game}_dir."
        } else {
            Write-Host "[ERROR] Missing $($Info.subdir) subfolder in GOG dir: $(Join-Path $GameDir $Info.subdir)" -ForegroundColor Red
        }
        exit 2
    }
    Write-Host "[INIT] Creating clean isolated player copy (original GOG dir untouched): $WorkDir" -ForegroundColor Cyan
    Sync-IsolatedWorkCopy -SrcSub $SrcSub -WorkSub $WorkSub -WorkDir $WorkDir
} elseif ($Mode -eq "zh") {
    $WorkGameOk = Test-ExeSha256 -Dir $WorkSub -ExeName $Info.game_exe -ExpectedSha $Info.game_sha256
    $WorkLaunchOk = $DirectGame -or (Test-ExeSha256 -Dir $WorkSub -ExeName $Info.launch_exe -ExpectedSha $Info.launch_sha256)
    if ((!$WorkGameOk -or !$WorkLaunchOk) -and ![string]::IsNullOrWhiteSpace($SrcSub)) {
        $SrcGameOk = Test-ExeSha256 -Dir $SrcSub -ExeName $Info.game_exe -ExpectedSha $Info.game_sha256
        $SrcLaunchOk = $DirectGame -or (Test-ExeSha256 -Dir $SrcSub -ExeName $Info.launch_exe -ExpectedSha $Info.launch_sha256)
        if ($SrcGameOk -and $SrcLaunchOk) {
            Write-Host "[SYNC] Refreshing stale isolated copy from verified GOG dir (preserving SAVEGAME): $WorkDir" -ForegroundColor Cyan
            Sync-IsolatedWorkCopy -SrcSub $SrcSub -WorkSub $WorkSub -WorkDir $WorkDir
        }
    }
}

# 6. Verify EXE SHA-256 (Version Guard) - check both launcher EXE and GAME.EXE so in-game hooks match too
$ExeName = if ($DirectGame) { $Info.game_exe } else { $Info.launch_exe }
$VerifyTargets = @()
if (!$DirectGame) {
    $VerifyTargets += @{ name = $Info.launch_exe; sha = $Info.launch_sha256 }
}
$VerifyTargets += @{ name = $Info.game_exe; sha = $Info.game_sha256 }

foreach ($vt in $VerifyTargets) {
    $TargetExePath = Join-Path $WorkSub $vt.name
    if (!(Test-Path -Path $TargetExePath -PathType Leaf)) {
        Write-Host "[ERROR] Missing executable in working copy: $TargetExePath" -ForegroundColor Red
        exit 5
    }
    $ActualSha = (Get-FileHash -Algorithm SHA256 -Path $TargetExePath).Hash.ToLowerInvariant()
    if ($ActualSha -ne $vt.sha) {
        Write-Host "[REJECT] Unsupported or modified $($vt.name) (SHA-256 mismatch):" -ForegroundColor Yellow
        Write-Host "  Path    : $TargetExePath"
        Write-Host "  Expected: $($vt.sha)"
        Write-Host "  Actual  : $ActualSha"
        Write-Host "Refusing to hook unknown binary. Check your GOG directory in Settings, or pass -Mode en to launch unmodified English mode."
        if ($Mode -eq "zh") { exit 6 }
    }
}

# 7. Optional timestamped SAVEGAME backup
$SaveDir = Join-Path $WorkSub "SAVEGAME"
if ($BackupSaves -and (Test-Path $SaveDir)) {
    $Stamp = Get-Date -Format "yyyyMMdd_HHmmss"
    $BackupDest = Join-Path $WorkDir "SAVEGAME_BACKUP_$Stamp"
    Copy-Item -Path $SaveDir -Destination $BackupDest -Recurse -Force
    Write-Host "[BACKUP] Saved backup to: $BackupDest" -ForegroundColor Green
}

# 8. Resolve window resolution, scaler & output backend
# Note: DOSBox-X VGA Mode 13h is already double-scanned to 640x400, so:
#   normal2x        -> 640x400  (2x native, 14px CJK)
#   normal2x forced -> 1280x800 (4x native, 28px CJK!)
# For 3x/5x/custom/fullscreen, render native 1280x800 (normal2x forced) + OpenGL window scaling.
switch ($Scale) {
    "2x" { $DefW = 640;  $DefH = 400;  $Scaler = "normal2x";        $OutBackend = "surface" }
    "3x" { $DefW = 960;  $DefH = 600;  $Scaler = "normal2x forced"; $OutBackend = "opengl"  }
    "5x" { $DefW = 1600; $DefH = 1000; $Scaler = "normal2x forced"; $OutBackend = "opengl"  }
    default { $DefW = 1280; $DefH = 800; $Scaler = "normal2x forced"; $OutBackend = "surface" }
}
$FinalW = if ($Width -gt 0)  { $Width }  else { $DefW }
$FinalH = if ($Height -gt 0) { $Height } else { $DefH }
if ($UseFullscreen -or ($FinalW -ne $DefW) -or ($FinalH -ne $DefH)) {
    $OutBackend = "opengl"
    if ($FinalW -ge 960) { $Scaler = "normal2x forced" }
}
$WinRes = if ($OutBackend -eq "surface") { "original" } else { "${FinalW}x${FinalH}" }
$DispRes = "${FinalW}x${FinalH}"
$FsStr  = if ($UseFullscreen) { "true" } else { "false" }
$ImeStr = if ($DisableIme) { "false" } else { "true" }

$ConfPath = Join-Path $WorkDir "play_${Game}_${Mode}_${Scale}.conf"
$OverrideConfPath = Join-Path $WorkDir "user_override.conf"
$HasCustomMidiOverride = $false
if (Test-Path -Path $OverrideConfPath -PathType Leaf) {
    try {
        $ovText = Get-Content -Raw -Encoding UTF8 $OverrideConfPath
        if ($ovText -match '(?im)^\s*mididevice\s*=\s*(?!none\s*$)\S+') {
            $HasCustomMidiOverride = $true
        }
    } catch { }
}

# Sync isolated CONFIG.SE / CONFIG.MD music driver (never touches GOG original dir).
# Note: MD's MARTIAN.EXE invokes GAME.EXE with zero CLI args, so CONFIG.MD is the
# only reliable way for both title menu and main game to use Roland MT-32 / AdLib.
$WorkGameCfgPath = Join-Path $WorkSub $Info.config_file
if ($MusicDevice -eq "mt32" -or $MusicDevice -eq "midi") {
    [System.IO.File]::WriteAllText($WorkGameCfgPath, "v m r330 `r`n", [System.Text.Encoding]::ASCII)
} elseif ($MusicDevice -eq "none") {
    [System.IO.File]::WriteAllText($WorkGameCfgPath, "v m n `r`n", [System.Text.Encoding]::ASCII)
} elseif (!$HasCustomMidiOverride) {
    [System.IO.File]::WriteAllText($WorkGameCfgPath, "v m a388 `r`n", [System.Text.Encoding]::ASCII)
}

$MidiLines = @("[midi]", "mpu401=intelligent")
if ($MusicDevice -eq "mt32") {
    $MidiLines += "mididevice=mt32"
    if (![string]::IsNullOrWhiteSpace($Mt32RomDir)) {
        $MidiLines += "mt32.romdir=$($Mt32RomDir.Trim())"
    }
    $MidiLines += "mt32.thread=true"
} elseif ($MusicDevice -eq "midi") {
    $MidiLines += "mididevice=default"
    if (![string]::IsNullOrWhiteSpace($MidiConfig)) {
        $MidiLines += "midiconfig=$($MidiConfig.Trim())"
    }
} else {
    $MidiLines += "mididevice=default"
}
$MidiSection = $MidiLines -join "`r`n"

$LogDir = Join-Path $Root "local\logs"
New-Item -ItemType Directory -Force -Path $LogDir | Out-Null
$WouLogPath = Join-Path $LogDir "wou_zh_${Game}.log"

$ConfContent = @"
# Auto-generated on each launch by play_wou_zhtw.ps1 -- DO NOT EDIT THIS FILE DIRECTLY.
# To add persistent custom DOSBox-X settings (e.g. [midi], [mixer], [sblaster]), create:
#   user_override.conf  (in this same folder)

[sdl]
output=$OutBackend
fullscreen=$FsStr
fullresolution=desktop
windowresolution=$WinRes
autolock=false

[dosbox]
machine=svga_s3
memsize=16
ime=$ImeStr

[dos]
int33 hide host cursor when polling=true

[render]
aspect=false
scaler=$Scaler

[cpu]
core=normal
cycles=6000

[mixer]
nosound=false

$MidiSection

[autoexec]
mount c "$WorkDir"
c:
cd \$($Info.subdir)
$ExeName
"@
$Utf8NoBom = New-Object System.Text.UTF8Encoding($false)
[System.IO.File]::WriteAllText($ConfPath, $ConfContent, $Utf8NoBom)

# 9. Configure WOU_ZH environment variables and launch
$PackSe = Join-Path $Root "translations\se\wou_zhtw.woupack"
$PackMd = Join-Path $Root "translations\md\wou_zhtw.woupack"

$env:WOU_ZH_ENABLED     = if ($Mode -eq "zh") { "1" } else { "0" }
$env:WOU_ZH_FONT        = $FontPath
$env:WOU_ZH_PACK_SE     = $PackSe
$env:WOU_ZH_PACK_MD     = $PackMd
$env:WOU_ZH_HUD_LABELS     = if ($HudLabels) { "1" } else { "0" }
$env:WOU_ZH_DISABLE_IME    = if ($DisableIme) { "1" } else { "0" }
$env:WOU_ZH_CONTROL_SCHEME = $ControlScheme
$env:WOU_ZH_U7_DRAG          = if ($U7Drag) { "1" } else { "0" }
$env:WOU_ZH_U7_AUTOWALK      = if ($U7AutoWalk) { "1" } else { "0" }
$env:WOU_ZH_U7_DBLCLICK      = if ($U7DblClick) { "1" } else { "0" }
$env:WOU_ZH_HOVER_TOOLTIP    = if ($HoverTooltip) { "1" } else { "0" }
$env:WOU_ZH_COMBAT_HUD       = if ($CombatHud) { "1" } else { "0" }
$env:WOU_ZH_CONTEXT_MENU     = if ($ContextMenu) { "1" } else { "0" }
$env:WOU_ZH_QUICK_HEAL       = if ($QuickHeal) { "1" } else { "0" }
$env:WOU_ZH_GAMEPAD          = if ($GamepadEnabled) { "1" } else { "0" }
$env:WOU_ZH_CHEAT_DEBUG_KEYS = if ($CheatDebugKeys) { "1" } else { "0" }
$env:WOU_ZH_CHEAT_GOD_MODE   = if ($CheatGodMode) { "1" } else { "0" }
$env:WOU_ZH_CHEAT_NOCLIP     = if ($CheatNoClip) { "1" } else { "0" }
if (![string]::IsNullOrWhiteSpace($TitleFontPath) -and (Test-Path $TitleFontPath)) {
    $env:WOU_ZH_TITLE_FONT = $TitleFontPath
} elseif (Test-Path Env:WOU_ZH_TITLE_FONT) {
    Remove-Item Env:WOU_ZH_TITLE_FONT
}
$env:WOU_ZH_LOG            = $WouLogPath
$env:WOU_ZH_WORK_DIR       = $WorkDir
$env:WOU_ZH_SAVE_DIR       = $SaveDir
$env:WOU_ZH_TOPICS_FILE    = (Join-Path $WorkDir "discovered_topics.txt")
$env:WOU_ZH_RAW_CAPTURE    = "0"

$ModeLabel = if ($Mode -eq "zh") { "zh-TW High-Res ($DispRes, scaler=$Scaler, FS=$FsStr, Controls=$ControlScheme, Music=$MusicDevice, HudLabels=$HudLabels, DisableIME=$DisableIme)" } else { "Original English Mode ($DispRes, Music=$MusicDevice)" }
Write-Host "============================================================" -ForegroundColor Cyan
Write-Host " Launching $($Info.title) -- $ModeLabel" -ForegroundColor Cyan
Write-Host " Executable: $ExeName (SHA-256 verified)" -ForegroundColor Cyan
if ($ControlScheme -eq "u7") {
    Write-Host " Controls (U7): RMB=Move/Cancel, LMB=Look, DblClick=Talk/Use/Equip, Drag=Move/Get/Drop" -ForegroundColor Gray
}
Write-Host " Tips: Click red keywords, wheel to scroll history, F5-F9 quick bar" -ForegroundColor Gray
$DosboxArgs = @("-conf", "`"$ConfPath`"")
if (Test-Path -Path $OverrideConfPath -PathType Leaf) {
    Write-Host " Override  : $OverrideConfPath" -ForegroundColor Gray
    $DosboxArgs += @("-conf", "`"$OverrideConfPath`"")
}
Write-Host "============================================================" -ForegroundColor Cyan

$Proc = Start-Process -FilePath $DosboxExe -ArgumentList $DosboxArgs -Wait -PassThru
$ExitCode = if ($null -ne $Proc -and $null -ne $Proc.ExitCode) { [int]$Proc.ExitCode } else { 0 }
exit $ExitCode
