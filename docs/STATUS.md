# Project Status (`docs/STATUS.md`)

```yaml
phase: P5
status: PASS
version: v1.0.0-beta.1 (out-of-the-box packages v1.0.1)
commit: 9776ed8 (Windows & macOS v1.0.1 out-of-the-box ZIPs with bundled portable Python 3.12 + Tk, PSF-signed Windows Python, macOS GOG .app auto-detect, rebuilt XInput dosbox-x.exe & stale-binary packager guard)
upstream_revision_manifest: docs/THIRD_PARTY_REGISTER.md
SE: PASS (100.0% displayable coverage + 1990 Taiwan manual T1 terms《洪荒帝國》+ U7/keyboard/XInput+SDL2 gamepad + stats inspector + quick heal + automap + journal + per-game Settings UI)
MD: PASS (100.0% displayable coverage + 1991 Taiwan manual T1 title《火星之旅》+ high-res Chinese title menu overlay + 6 golden intro cards + U7/keyboard/XInput+SDL2 gamepad + stats/warmth inspector + quick heal + automap + journal + per-game Settings UI)
verified_commands:
  - "MSBuild build/dosbox-x-wou/vs/dosbox-x.vcxproj Release x64 v145 (exit 0; WOU_ZH_GAMEPAD/QUICK_HEAL/COMBAT_HUD verified in binary)"
  - "python tools/fetch_portable_python.py --platform win64 --output build/portable-python-win64 (exit 0; 78/78 Windows binaries Valid PSF/Microsoft Authenticode signed)"
  - "python -m unittest discover -s tests -v (exit 0; 17/17 PASS)"
  - "python tools/baseline_audit.py audit-tracked (exit 0; 106 tracked files)"
  - "python tools/package_release.py --version v1.0.1 --out-of-the-box --platform win64 --python-dir build/portable-python-win64 (exit 0; unzipped isolated-PATH headless smoke PASS; verified clean Windows Defender pass)"
  - "GitHub Actions build-macos.yml run #46273866452 on macos-15 arm64 (exit 0; 4m53s; C++/Python tests + unzipped clean-env Tk/Pillow smoke PASS)"
artifacts:
  - "docs/HANDOFF.md"
  - "docs/STATUS.md"
  - "docs/RELEASE_NOTES_v1.0.0-beta.1.md"
  - "docs/RELEASE_CHECKLIST.md"
  - "docs/phases/P5_REPORT.md"
  - "docs/licenses/OFL-1.1-jf-openhuninn.txt"
  - "README.md"
  - "NOTICE.md"
  - "tools/wou_launcher.py"
  - "tools/fetch_portable_python.py"
  - "tools/package_release.py"
  - ".github/workflows/build-macos.yml"
  - "開始遊玩_創世紀外傳繁中版.bat"
  - "開始遊玩_創世紀外傳繁中版.command"
  - "scripts/launch_wou_zhtw.bat"
  - "scripts/play_wou_zhtw.ps1"
  - "scripts/play_wou_zhtw.sh"
  - "runtime/dosboxx/wou_zh_dosbox.cpp"
release_assets:
  tag: v1.0.0-beta.1
  win64: "Worlds-of-Ultima-zhTW-v1.0.1-win64.zip (28.3 MB, sha256:8c5e3a02c5f8b6e66fdf0c9c0935b8bb681fccf02dbfe00f9572f5e766d88b86)"
  macos_arm64: "Worlds-of-Ultima-zhTW-v1.0.1-macos-arm64.zip (39.2 MB, sha256:0d5d2fdd7e3658cfa55f86c07d58ec73e0935e4a447744f04b03536323902069)"
blockers: []
risks:
  - "Full continuous start-to-endgame human playthrough QA is ongoing (hence v1.0.0-beta.1 label)."
  - "MSI Claw handheld re-verification with rebuilt Windows v1.0.1 dosbox-x.exe and clean macOS arm64 v1.0.1 GUI verification are pending."
  - "Linux / Steam Deck compatibility is NOT_RUN."
next_phase: "PUBLIC_BETA_QA (verify handheld XInput & macOS v1.0.1 on hardware; collect full playthrough polish feedback toward v1.0.0)"
```
