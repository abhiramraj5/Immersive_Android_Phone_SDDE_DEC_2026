# Immersive Android Phone for SDDE with Built-In Music App (DEC-2026)

> **Original Concept & Project Direction:** **razzprime23**  
> **Built, Engineered & Researched with:** **Google Antigravity**

A universal client-side Hong Kong Android Smartphone & Audio overhaul plugin (`PhoneMusicPlayer.asi`, x64) for *Sleeping Dogs: Definitive Edition* (`sdhdship.exe`), built to run smoothly on all laptop specs (`720p`–`4K`, zero shaders):

- **Universal Build Compatibility:** Dynamic AOB scanning (compatible alongside `SDRadio.asi`) + MSVC RTTI `UIHK_PDAWidget` & `UIHKScreenPauseMenu` hooks + `USER32!GetRawInputData` / `SetCursorPos` camera-spin lock — **zero `.exe` downgrade required**, **zero `.big` HUD conflicts**, and **100% safe for Steam Achievements**.
- **Authentic 2012 Hong Kong Phone OS Update (`進口手機 · 3G`, Preserves Wei's Original Hardware Chassis & Wallpaper Mods):**
  - Renders cleanly *inside* Wei Shen's real in-game phone LCD screen (`_root.mc_smartphone._visible = true`), keeping his 2012 phone hardware frame, top clock/signal/battery strip, physical Home bezel, and **Wei Shen's Wallpaper Phone Mod (182)** backgrounds intact while upgrading only the portrait LCD screen seamlessly (no overlapping horizontal phone frame).
  - **Arrows-Only Navigation & High-Contrast Focus (`↑ ↓ ← →` + `Enter` + `Backspace`):** Unmistakable high-contrast gold selection frames across Home tiles, Transport Capsule (`SHF`, `|<`, `Play`, `>|`, `≡` View), Playlist tabs, `/ Find`, and Song rows — without mouse camera spin (`[M]` optional pointer lock) or background double-input.
  - **Clean 6-App Launcher:** Open **Music** (two-view Now Playing album art + waveform & spacious Tracklist Sheet), native **Contacts**, native **Messages** (zero menu overlap!), Police **Reports** (`CaseComplete` story/case progression), **Camera** (100% vanilla untouched in Camera Missions; clean Free-Roam Photo Viewfinder with shutter flash + mouse orbit saving full-res PNGs straight into `SleepingDogsDefinitiveEdition\plugins\PhoneMusic\Photos\`), and **Settings**.
  - **Custom Mobile Wallpapers & Perceptual Volume Fix:** Drop `.png`, `.jpg`, `.jpeg`, or `.bmp` images into `plugins\PhoneMusic\Wallpapers\` (no images bundled; recommended portrait ratio `235:372` / `~5:8` or standard `9:16` `1080×1920` — auto center-cropped cleanly & capped at `1024px` VRAM safe) and switch live inside **Settings -> Wallpaper** (`< Mod 182 >` preserves **Mod 182** textures cleanly via Ultimate ASI Loader `dinput8.dll` with zero game-file conflicts; frosted translucent app tiles keep custom wallpapers vivid and all 6 icons razor-sharp!). Includes perceptual volume curve + held arrow repeat & `+`/`-` shortcuts!
- **Top-Right Now-Playing HUD & Clean Screen Separation:**
  - Displays current Music Player track info cleanly in the **top-right corner** (never blocking the bottom-left minimap or game notifications).
  - **Main Menu & Cutscene Clean Mute:** Automatically pauses custom audio outside live HUD gameplay so Sleeping Dogs' Main Menu theme plays alone with zero overlap.
- **Vanilla Pause Smooth Fade & Mission Soundtrack Yielding:**
  - **Pause (`[ESC]`):** Clean vanilla `PAUSED 暫停` menu (zero pause overlays) — custom Phone Music smoothly fades down (~0.4 s) into native pause audio and fades cleanly back when resuming.
  - **Active Missions & Minigames:** Automatically fades & yields custom Phone Music whenever entering ANY Story Mission, Police Case, Favor, Drug Bust, Race, Event, or Minigame (`ProgressionTracker::GetActiveMaster`) so *Sleeping Dogs*' original mission music plays uninterrupted.
- **100% Non-Destructive & 1-Click Reversible:** Zero `.exe`, `.big`, `.bix`, or savegame edits; includes `Uninstall_Revert_To_Vanilla.bat` (and Install/Revert menu inside `Install_Setup_Helper.bat`) to safely restore the original 2012 phone while preserving your music & other `.asi` plugins.
- **Zero copyrighted music bundled** — users add their own tracks into `plugins\PhoneMusic\<YourPlaylist>\`.

## Installation (Release ZIP)
1. Download `Immersive_Android_Phone_SDDE_DEC_2026_v1.6.2.zip` from **Releases** (or Nexus Mods).
2. Extract anywhere and run `Install_Setup_Helper.bat` (or copy `dinput8.dll` and `plugins/` into your `SleepingDogsDefinitiveEdition/` folder).
3. Drop your own `.mp3`, `.flac`, `.m4a`, `.wav`, or `.ogg` files into `plugins/PhoneMusic/<YourPlaylist>/`.
4. Launch the game and press **Up Arrow** (or **D-Pad Up**) in Free Roam to open Wei's phone. Run `Uninstall_Revert_To_Vanilla.bat` anytime to revert cleanly.

## Building From Source
- **Visual Studio 2022 / 2026 & GitHub Actions:** `PhoneMusicPlayer.sln` (`Release | x64`, `v143` toolset, `/utf-8`)
- **Portable `llvm-mingw` UCRT:** `powershell -ExecutionPolicy Bypass -File .\tools\build.ps1 -Test` (auto-detects `x86_64-w64-mingw32-clang++` in `PATH`, `LLVM_MINGW_HOME`, `tools\llvm-mingw\`, `C:\llvm-mingw\`, or WinGet)

## Steam Deck / Linux Proton Note
Add Steam Launch Option: `WINEDLLOVERRIDES="dinput8=n,b" %command%` so Proton loads `dinput8.dll` (Ultimate ASI Loader) natively.

## License
Licensed under the **MIT License** — see [`LICENSE`](LICENSE) and [`THIRD-PARTY-NOTICES.md`](THIRD-PARTY-NOTICES.md).

See [`what really cause of this and what are fixed.txt`](what%20really%20cause%20of%20this%20and%20what%20are%20fixed.txt), [`PROJECT_MEMORY_AND_RESEARCH_VAULT.md`](PROJECT_MEMORY_AND_RESEARCH_VAULT.md), [`THIRD-PARTY-NOTICES.md`](THIRD-PARTY-NOTICES.md), and [`LICENSE`](LICENSE).
