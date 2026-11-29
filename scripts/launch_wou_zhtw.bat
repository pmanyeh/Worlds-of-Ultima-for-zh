@echo off
REM Worlds of Ultima Traditional Chinese Front-Page Launcher (SE + MD)
setlocal
chcp 65001 >nul 2>&1
cd /d "%~dp0.."
set "PYTHONPATH="
set "PYTHONHOME="
if exist "%~dp0..\python\pythonw.exe" (
    start "" "%~dp0..\python\pythonw.exe" "%~dp0..\tools\wou_launcher.py" %*
    goto :eof
)
if exist "%~dp0..\python\python.exe" (
    "%~dp0..\python\python.exe" "%~dp0..\tools\wou_launcher.py" %*
    goto :eof
)
where pythonw >nul 2>&1
if %errorlevel%==0 (
    start "" pythonw "%~dp0..\tools\wou_launcher.py" %*
    goto :eof
)
where python >nul 2>&1
if %errorlevel%==0 (
    python "%~dp0..\tools\wou_launcher.py" %*
    goto :eof
)
echo.
echo ====================================================================
echo  [提示] 系統尚未安裝 Python 3，無法開啟圖形化啟動器。
echo.
echo  您依然可以直接雙擊以下腳本遊玩（免裝 Python，僅需 Windows 內建 PowerShell）：
echo    - 洪荒帝國 (SE)：scripts\play_se_zhtw.bat
echo    - 火星之旅 (MD)：scripts\play_md_zhtw.bat
echo.
echo  若欲使用圖形化啟動與各作獨立設定介面，請安裝 Python 3 (python.org)。
echo ====================================================================
echo.
pause
endlocal
