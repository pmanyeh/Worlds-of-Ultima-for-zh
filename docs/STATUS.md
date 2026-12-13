# Project Status (`docs/STATUS.md`)

```yaml
phase: P5
status: PASS
version: v1.0.4 (tri-platform out-of-the-box Release v1.0.4: Windows x64 + macOS arm64 + Linux x86_64; v1.0.3/v1.0.2/v1.0.1 preserved under v1.0.0-beta.1)
commit: 07a0601 (v1.0.4: Roland MT-32 support + user_override.conf + Roland init zh-TW + auto-updater + host cursor auto-hide; tri-platform v1.0.4 published)
upstream_revision_manifest: docs/THIRD_PARTY_REGISTER.md
SE: PASS (100.0% displayable coverage + 1990 Taiwan manual T1 terms《洪荒帝國》+ U7/keyboard/XInput+SDL2 gamepad + stats inspector + quick heal + automap + journal + per-game Settings UI)
MD: PASS (100.0% displayable coverage + 1991 Taiwan manual T1 title《火星之旅》+ high-res Chinese title menu overlay + 6 golden intro cards + U7/keyboard/XInput+SDL2 gamepad + stats/warmth inspector + quick heal + automap + journal + per-game Settings UI)
verified_commands:
  - "python -m tools.wou build --game all && python -m tools.wou lint --game all (exit 0; SE 3731 / MD 5878 entries; errors=0)"
  - "python -m unittest discover -s tests -v (exit 0; 31 tests / 30 Windows PASS, 1 Unix-only skipped)"
  - "python tools/wou_launcher.py --headless-smoke (exit 0)"
  - "python tools/baseline_audit.py audit-tracked (exit 0; 110+ tracked files)"
  - "python tools/package_release.py --version v1.0.4 --out-of-the-box --platform win64 --python-dir build/portable-python-win64 --allow-stale-dosbox (exit 0; isolated-PATH unzip GUI + updater + content smoke PASS; sha256:222f22d267c50f6566d336866372c72f1167e318a5378a00571afbf23655a0d3)"
  - "Live Windows MT-32 verification with real MT32_CONTROL.ROM + MT32_PCM.ROM (SE LCD-Message 'Origin Sound System!' + MD MPU-401 330h + Chinese overlay active)"
  - "GitHub Actions build-macos.yml run #49122511045 on macos-15 arm64 (exit 0; in-tree MT-32 + C++/Python/updater tests + packaging + clean-env Tk/Pillow smoke + v1.0.4 Release upload PASS)"
  - "GitHub Actions build-linux.yml run #49122529699 on ubuntu-22.04 x64 (exit 0; in-tree MT-32 + Tk 9.0.4 Xft + C++/Python/updater tests + Xvfb smoke + v1.0.4 Release upload PASS)"
  - "Live wou_updater.py check across win64/macos-arm64/linux-x64 against v1.0.4 Release (all 3 platforms + .sha256 verified)"
artifacts:
  - "docs/HANDOFF.md"
  - "docs/STATUS.md"
  - "docs/RELEASE_NOTES_v1.0.4.md"
  - "docs/RELEASE_NOTES_v1.0.0-beta.1.md"
  - "docs/RELEASE_CHECKLIST.md"
  - "docs/phases/P5_REPORT.md"
  - "docs/licenses/OFL-1.1-jf-openhuninn.txt"
  - "README.md"
  - "NOTICE.md"
  - "tools/wou_launcher.py"
  - "tools/wou_updater.py"
  - "tools/fetch_portable_python.py"
  - "tools/package_release.py"
  - ".github/workflows/build-macos.yml"
  - ".github/workflows/build-linux.yml"
  - "開始遊玩_創世紀外傳繁中版.bat"
  - "開始遊玩_創世紀外傳繁中版.command"
  - "開始遊玩_創世紀外傳繁中版.sh"
  - "scripts/launch_wou_zhtw.bat"
  - "scripts/play_wou_zhtw.ps1"
  - "scripts/play_wou_zhtw.sh"
  - "runtime/dosboxx/wou_zh_dosbox.cpp"
release_assets:
  tag: v1.0.4 (dedicated release; v1.0.3/v1.0.2/v1.0.1 preserved under v1.0.0-beta.1)
  win64_v104: "Worlds-of-Ultima-zhTW-v1.0.4-win64.zip (29.1 MB, sha256:222f22d267c50f6566d336866372c72f1167e318a5378a00571afbf23655a0d3)"
  macos_arm64_v104: "Worlds-of-Ultima-zhTW-v1.0.4-macos-arm64.zip (39.3 MB, sha256:58857c1d3724765008bfb55d664e7ea169f8af23a7bbab59f6b10c1648e08fa2)"
  linux_x64_v104: "Worlds-of-Ultima-zhTW-v1.0.4-linux-x64.tar.gz (48.4 MiB, sha256:4c0e0b1d6093cc3bcca6f90df47189755c476f76f09a6334b602ba8092f27064)"
  win64_v103: "Worlds-of-Ultima-zhTW-v1.0.3-win64.zip (28.3 MB, sha256:f3b418875a70cef10e38a1b15b72827773b386eac6f740449c71b7a8969c264e)"
  macos_arm64_v103: "Worlds-of-Ultima-zhTW-v1.0.3-macos-arm64.zip (39.2 MB, sha256:d6c9a60091a0aa1f384162b1d6dbb3a19a4381a45fb3fe2577f75c97f4b4fe72)"
  linux_x64_v103: "Worlds-of-Ultima-zhTW-v1.0.3-linux-x64.tar.gz (48.4 MiB, sha256:8dca733be419575da0319707636a4374d06c5aafcb8538d9631185672782e7d2)"
  win64_v102: "Worlds-of-Ultima-zhTW-v1.0.2-win64.zip (28.3 MB, sha256:3cbaabcd6f09d981093e1948c89e27d78639f6c1e9f037bf0c7595df54dbb5fd)"
  macos_arm64_v102: "Worlds-of-Ultima-zhTW-v1.0.2-macos-arm64.zip (39.2 MB, sha256:8321c53829ee93f39814e49c0bf56cdfa081e1c2941ceb53c8eecb9e3cde400c)"
  linux_x64_v102: "Worlds-of-Ultima-zhTW-v1.0.2-linux-x64.tar.gz (48.4 MiB, sha256:e6564e407fcbe2ffe800689d35c895f63cda693c612a3b8918bdfe68f38204c9)"
  win64_v101: "Worlds-of-Ultima-zhTW-v1.0.1-win64.zip (28.3 MB, sha256:8c5e3a02c5f8b6e66fdf0c9c0935b8bb681fccf02dbfe00f9572f5e766d88b86)"
  macos_arm64_v101: "Worlds-of-Ultima-zhTW-v1.0.1-macos-arm64.zip (39.2 MB, sha256:0d5d2fdd7e3658cfa55f86c07d58ec73e0935e4a447744f04b03536323902069)"
  linux_x64_v101: "Worlds-of-Ultima-zhTW-v1.0.1-linux-x64.tar.gz (48.6 MiB, sha256:6e9a331a008006ab843d88a57e27269b4bbad5b8e72d7d894e22c799af8c4e8b)"
blockers: []
risks:
  - "Full continuous start-to-endgame human playthrough QA is ongoing (hence v1.0.0-beta.1 label)."
  - "MSI Claw handheld re-verification with rebuilt Windows v1.0.1 dosbox-x.exe and clean macOS arm64 v1.0.1 GUI verification are pending."
next_phase: "PUBLIC_BETA_QA (collect Windows/macOS/Linux full playthrough polish feedback toward v1.0.0)"
```
