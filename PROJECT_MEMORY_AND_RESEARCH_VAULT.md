# Project Memory & Research Vault — Immersive Android Phone for SDDE with Built-In Music App (DEC-2026)

> **Purpose (Quota-Saver Permanent Reference):** Every verified reverse-engineered engine offset, Scaleform ABI struct, screenshot bug root-cause (`What, Why, How`), design decision, internet research synthesis, and folder/toolchain manifest is cached here. **Future sessions should read this file first before scanning `sdhdship.exe`, `UI.big`, or re-searching the web.**
>
> **Original Concept & Project Direction:** **razzprime23**  
> **Built, Engineered & Researched with:** **Google Antigravity**  

---

## 1. Confirmed Project Identity & Non-Negotiable Requirements
* **Project Name:** `Immersive Android Phone for SDDE with Built-In Music App (DEC-2026)`
* **Game Target:** *Sleeping Dogs: Definitive Edition* (`sdhdship.exe`, x64 DirectX 11, Wwise 2012.2, Autodesk Scaleform GFx) — universal across Steam, GOG, and Linux/Proton/Steam Deck (using AOB + RTTI resolution, **zero `.exe` downgrade**).
* **Steam Achievements:** **100% Safe & Enabled** (pure client-side DX11 overlay + WASAPI audio + Ultimate ASI Loader `dinput8.dll`; zero gameplay/stat tamper).
* **No ReShade & Low-Spec Laptop Compatibility:** All ReShade (`dxgi.dll`, `.ini` presets, shaders) permanently removed. Rendering uses lightweight GPU primitives (`~0.1 ms/frame`), compatible cleanly across integrated GPUs and dedicated laptops (`1280×720` up to `3840×2160`). `DisplaySettings.xml` configured for `1920x1080`, `Fullscreen=1`, `VSync=1`, `MotionBlur=0`.
* **Zero Copyrighted Songs Bundled:** Release packages and GitHub source contain zero `.mp3/.flac/.m4a/.wav/.ogg` files. Players add their own tracks under `plugins\PhoneMusic\<AnyPlaylistName>\`.
* **Navigation & Audio Rules:**
  * **Arrows-Only Default (`No Forced Mouse Spin`):** `↑ ↓ ← →` + `Enter` + `Backspace` + `Space` + `Tab` (`Now Playing <-> Tracklist`) + `F` (`♥ Like`) + `N` (`>+ Play Next`) + `/` or `Ctrl+F` (Search) + `PgUp/PgDn` (Queue reorder), leaving `WASD` free for walking; Gamepad (`D-Pad + A/B/X/Y/LB/RB`). Portrait Wei LCD only (v1.6.1 removed Wide Landscape). Toggle `[M]` for optional pointer cursor with raw mouse camera deltas locked.
  * **`[ESC]` Pause Behavior:** Defaults to **`PauseBehavior::Duck25`** (smooth 25% soft ambient ducking on Pause), switchable anytime (`Duck 25%` / `Mute` / `Keep 100%`), alongside live `Phone Music App` vs `Default Game Music` source switch and Multi-Select playlist workstation.
* **Music Naming Cleanliness:** Disk files stripped of piracy/site prefixes (`[iSongs.info]`, `SenSongsMp3`, `Y2meta`, bitrate tags, leading track numbers while preserving numeric titles like `1-Nenokkadine`, `24kgoldn`), plus runtime `CleanDisplayTitle` / `CleanDisplayArtist` ID3 filter in `src/library.cc`. Helper `.txt` files (`PUT-CUSTOM-PLAYLISTS-INFO`, `PUT-YOUR-SONGS-HERE`, `README`) are filtered out of custom playlist tabs.

---

## 2. Folder, Package & Toolchain Inventory

| Location | Purpose & Contents |
|---|---|
| `<RepoRoot>\musicplayer\` | **GitHub Source Repository (`C++20`):** `src/` (`audio`, `config`, `dllmain`, `hooks`, `library`, `log`, `overlay_ui`, `player_state`, `scan`, `third_party_impl`), `tests/phone_player_tests.cc`, `third_party/` (`minhook`, `imgui`, `dr_libs`, `miniaudio`, `stb`), `tools/build.ps1`, `PhoneMusicPlayer.sln`, `PhoneMusicPlayer.vcxproj` (`/utf-8` enabled), `.github/workflows/build.yml`, `README.md`, `LICENSE` (MIT), `THIRD-PARTY-NOTICES.md`. |
| `<RepoRoot>\nexus_mod_to_Publish\` | **Release Packaging Workspace:** Contains clean zip `Immersive_Android_Phone_SDDE_DEC_2026.zip`, `Nexus_Mods_Unpacked_Files\` (`dinput8.dll`, `plugins\PhoneMusicPlayer.asi`, `Install_Setup_Helper.bat/.ps1`, `tools\Organize_My_Music_Optional.ps1`, `README.txt`, notices/licenses), `HOW_THE_PHONE_MUSIC_PLAYER_WORKS_AND_UI_GUIDE.txt`, and `NEXUS_MODS_UPLOAD_GUIDE_AND_CREDITS.txt`. |
| `SDRadio` Reference (MIT) | **Historical Car-Radio Archive Reference:** Ultimate ASI Loader `dinput8.dll` & `SDRadio` reference (car-radio only; `PhoneMusicPlayer.asi` uses interior AOB `+16` specifically so it coexists cleanly with `SDRadio.asi`). |
| `<GameDir>\SleepingDogsDefinitiveEdition\` | **Game Installation Layout:** `dinput8.dll` + `plugins\PhoneMusicPlayer.asi` + `plugins\PhoneMusic\` (`<Playlist>\`, `playlists\`, `Wallpapers\`, `Photos\`, `PUT-YOUR-SONGS-HERE.txt`, `settings.ini`), optionally alongside `plugins\SDRadio.asi`. |

### Build & Compatibility Setup Prerequisites
* **GitHub CI / Visual Studio:** `PhoneMusicPlayer.sln` (`Release|x64`, `v143` toolset, `/utf-8` flag for `進口手機` + Unicode symbols). Workflow targets `windows-2025-vs2026`.
* **Local Portable Build (`llvm-mingw` UCRT):** `powershell -ExecutionPolicy Bypass -File ".\tools\build.ps1 -Test"`. Script auto-detects `x86_64-w64-mingw32-clang++.exe` in `PATH`, `LLVM_MINGW_HOME`, local `tools\llvm-mingw`, `C:\llvm-mingw`, WinGet packages, or conversation scratch toolchain. Compiles strictly with `-std=c++20 -Wall -Wextra -Werror`.
* **Steam Deck / Linux Proton:** Set Steam Launch Options to `WINEDLLOVERRIDES="dinput8=n,b" %command%`.

---

## 3. Reverse-Engineered Engine Internals (`sdhdship.exe` & `UI.big`)

### Binary Identity & Core Hooks (`src/scan.cc`, `src/hooks.cc`)
* **`sdhdship.exe` PE Reference:** Timestamp `0x543D6BB0`, `.text = 23,238,144 B`, `.rdata = 10,444,800 B` (resolved dynamically at runtime via `InspectModule`).
* **Wwise Audio & Pause Sync (`CreateAndPlayEvent`):**
  * Prologue AOB: `40 53 48 83 EC 30 80 B9 28 01 00 00 00 49 8B D8 74 24 48 8B 44 24 68 48 89 44 24 20 E8 ? ? ? ? 84 C0 74 11 8B 54 24 60 48 8B CB`
  * Interior Fallback AOB (`+16` bytes past `SDRadio`'s 5-byte `JMP`): `74 24 48 8B 44 24 68 48 89 44 24 20 E8 ? ? ? ? 84 C0 74 11 8B 54 24 60 48 8B CB`
  * Verified FNV-1 Event Hashes: `pause_game = 528278262`, `resume_game = 1565052233`, `pause_menu = 3422541661`, `resume_menu = 229034578`, `pause_all = 3864097025`, `resume_all = 3679762312`, `play_pda_click = 0x9e75334e` (`ppAudioMgr = 0x142175ED0`, `fnPlayAudioEvent = 0x140143F20`).
* **PDA State Machine (`".?AVUIHK_PDAWidget@UFG@@"`):**
  * `vt[2] = update(self, screen, elapsed)` (`0x1406411E0`), `vt[3] = handleMessage(self, screen, msgId)` (`0x14062ED50`).
  * Verified Offsets: `+0x138 mState` (`0=Idle, 1=RootMenu, 2=Contacts, 3=Messages, 4=IncomingCall, 5=OutgoingCall, 12=Camera`), `+0x148 PDARootMenuWidget::mMenuState` (`2=ActiveRoot, 4=IntroPending, 6=EnterSubmenu`), `+0x178 char* mSelectedItem` (`qString::mData` — always save/restore original pointer around temporary token injection).
  * `ResolvePdaHooks` dynamically extracts from `handleMessage` + `.text`: `fnFlashAnimateIntro` (`0x1405E3B50`), `fnFlashShowMenu` (`0x1405F0B50`), `pMsgExitOrBack` (`0x142432B74`), `pMsgAccept` (`0x142431F10`), `ppAudioMgr`, `fnPlayAudioEvent`, `fnGetUIScreenMgr` (`0x1405C1990`), `fnPushUIScreen` (`0x1405C1AF0`).
* **Pause Screen Heartbeat (`".?AVUIHKScreenPauseMenu@UFG@@"`):** `vt[3] = update` (`0x14063E8C0`), `vt[4] = handleMessage` (`0x140628BC0`). Combined with audio pause events for 100% reliable `[ESC]` ducking.
* **Input / Camera Rotation Lock (`USER32.dll` IAT):** `GetRawInputData` (`0x140a3bcfd`, 1 caller), `SetCursorPos` (`0x140a3c352`, `0x140a3c542`, 2 callers), `DirectInput8Create` (`0` camera xrefs). Hooking `GetRawInputData` (zeroing `lLastX`/`lLastY`/`usButtonFlags` on `RIM_TYPEMOUSE`) + `SetCursorPos` stops 100% of raw mouse camera spin.

### Scaleform GFx ABI & `UI.big` (`hud_pda_5.bin`) Telemetry
* **Movie Access (Game Thread Only!):** `UIScreen + 0x60 -> renderable`, `renderable + 0x140 -> movie`, `movie + 0x18 -> pRoot`.
* `pRoot` vtable slots: `+0x180 SetVariable(pRoot, path, val, setType=1)`, `+0x188 GetVariable(pRoot, outVal, path)`, `+0x1C0 Invoke(pRoot, method, pRet, pArgs, numArgs)`.
* **`GfxVal` (`0x30 = 48` bytes):** `+0x00 next`, `+0x08 prev`, `+0x10 pObjIntf`, `+0x18 type` (`0=Undef, 2=Bool, 5=Double, 6=String, 0x40=Managed`), `+0x20 value union`, `+0x28 aux`. Note: managed string (`type & 0x40`) stores `const char**` inside `u.p`! Release managed via `pObjIntf->vt[2](pObjIntf, this, u.p)`.
* **Live Scaleform Paths Read on `hkPdaUpdate`:**
  * `_root.mc_smartphone.mc_smartphoneStatus.tf_time.text` -> real HK clock (`"7:24 PM"`)
  * `_root.mc_regionIndicator.RegionName._currentframe` -> `1=NP (North Point)`, `2=CT (Central)`, `3=AB (Aberdeen)`, `4=KT (Kennedy Town)` (`Spr523`)
  * `_root.gHeatLevel` (`0..5`), `_root.gBiosAlert`, `_root.gSocialHubAlert`, `_root.gCameraAvailable`
* **Screen Chunk Names Launchable via `QueuePushScreen(mgr, name, 0)`:** `"WorldMap"`, `"GameTracker"`, `"Stats"`, `"Upgrades"`, `"FaceTracker"`, `"CaseComplete"`, `"SocialHub"`, `"Wardrobe"`, `"GarageBrowser"`, `"PhotoBrowser"`.

---

## 4. Internet & Design Research Cache (GTA / Watch Dogs / HK Culture)
* **Sleeping Dogs Lore & Culture:** HK Island districts (*North Point / 北角*, *Central / 中環*, *Aberdeen / 香港仔*, *Kennedy Town / 堅尼地城*), *Infernal Affairs* / *Hard Boiled* undercover cop-vs-Triad aesthetic (`Sun On Yee`, `HKPD`), Three-Tier progression (**Cop XP**, **Triad XP**, **Face XP**), `HK$` currency, Safe Houses, *Dragon Kick*, *Night Markets*.
* **Typography (`data\UI\Config\FontDefinition.xml`):** `$TitleFont = DINCondensedTT` (matched by Windows `bahnschrift.ttf`), `$BodyFont = Proxima Nova Lt Cyr` (`segoeui.ttf`), `$PoliceFont = Magistral Medium`, plus `Nirmala.ttc` (Telugu), `seguisym.ttf` (`0x2000–0x27BF`), and `msyh.ttc` (`進口手機`).
* **Phone UI Design Benchmark:** GTA IV clean cell menu + GTA V iFruit minimal grid + Watch Dogs 1 & 2 terminal frosted glass (`#0C1118`, specular 1px border, cyan/teal `#18E0D0` & HK neon gold `#FFF3A5` accents, zero table clutter).

---

## 5. Chronological Retrospective Log (`What, Why, How`)
1. **`[F8]` Blink Bug (`Screenshot 174113`):** `hkWndProc` toggled `WM_KEYDOWN (VK_F8)` while `hkPresent` simultaneously polled `GetAsyncKeyState(VK_F8)` on next frame, double-toggling back off. Fixed by removing `VK_F8` & `[F8]` badge completely.
2. **ReShade Fullscreen Loss & Hang (`Screenshots 161810/162044`):** ReShade 6.8 `dxgi.dll` forced exclusive fullscreen off and hung `sdhdship.exe` on exit. Removed ReShade everywhere; restored `Fullscreen=1`, `MotionBlur=0`.
3. **In-Phone Slot Overlap & Bezel Overhang (`Screenshots 21.16.20` / `21.16.51`):** `RootMenuList` only holds 4 items cleanly above helpbar (`slot4` hit `ENTER ACCEPT` & `img://Icon_highlight` overlapped our icon), and pixel LCD aperture (`1543..1803` at `1080p`) was shifted `+14..+24px`. Fixed permanently by replacing `mc_rootMenu` with a custom resolution-independent HK Android Phone Chassis (`3x3` Grid + Portrait/Landscape).
4. **Mouse Camera Spin (`Screenshot 21.17.08`):** `sdhdship.exe` reads `GetRawInputData` (`0x140a3bcfd`) + `SetCursorPos`. Fixed via Arrows-Only navigation default + MinHook RawInput/SetCursorPos lock.
5. **No `[ESC]` Pause Ducking:** `previewWhilePaused` defaulted to `true` and Pause Menus also fire `pause_menu`. Fixed via `PauseBehavior::Duck25` default + `UIHKScreenPauseMenu::update` heartbeat hook.
6. **Extra `* PUT-CUSTOM-PLAYLISTS-INFO` Tab:** Filtered helper instruction `.txt` files inside `LoadCustomPlaylists()`.

---

## 6. Future Enhancement Ideas (v2.x Roadmap — Ready Whenever Needed)
* Direct HUD memory reader (`GameStat` / `HK$` wallet balance + live Police/Triad/Face XP numerical levels right on the Android Home card).
* Quick App Shortcuts from Android Tools dock for `"Wardrobe"`, `"GarageBrowser"` (vehicular valet/custom garage view), and `"PhotoBrowser"`.
* Live FFT 5-band subtle bar equalizer driven from `AudioEngine` PCM ring-buffer inside Landscape Music view.


---

## 7. v1.3.1 Engine Internals, `SleepingDogsRemaster` Study & Screenshot Bug Fixes

### [`kygol304/SleepingDogsRemaster`](https://github.com/kygol304/SleepingDogsRemaster) Insights
* **Authentic SDDE Palette (`ui/pause_gta.as`, `ui/hud_gta.as`):** Matte obsidian `#0A0A0A` (`~86%` alpha), thin neutral frame `#5E5E5E`, warm highlight gold **`#F2B33D`** / `#FFF3A5`, crimson alert `#D9534F`, white text `#FFFFFF`, clean geometric condensed typography (`tf_header` / `DINCondensedTT` / `Bahnschrift`). Avoids bright teal/cyan boxes that clash with Hong Kong night lighting.
* **ScreenManager & `.big`/`.bix` Pattern:** Remaster uses SWF ActionScript patching (`ui_patch.py`) + Scaleform `SetVariable` (`0x90EB90`); `PhoneMusicPlayer.asi` achieves **zero `.big` file edits** (100% portable `.asi` drop-in) while matching the exact same authentic dark-obsidian + `#F2B33D` gold aesthetic natively in DX11.

### `UIScreenManager` (`0x14249c1c0`) vs Queue Loader (`0x14242ff98`)
* **`0x14242ff98` (`0x1405C1990` / `0x1405C1AF0`):** Screen stream loader/queue (`PushUIScreen(loader, name, 0)`).
* **`0x14249c1c0` (`ppScaleformScreenMgr`) & `0x140A2B8E0` (`UIScreenManager::GetScreen(mgr, name)`):** Live rendered screen & overlay manager, verified right inside `UIHK_PDAWidget::update + 0x49` (`0x140641229`):
  * Searches active stack list `mgr + 0x18` (node at `screen + 0x08`, `next` = `screen + 0x10`, `screenName` = `screen + 0x18`) AND active overlay list `mgr + 0x60`.
  * **Root cause of `Up Arrow` opening phone inside Collectibles/Stats (`22.20.45.24`, `22.21.16.100`):** `UIHK_PDAWidget::handleMessage` receives `pMsgShowPhone` (`0x142431B00`) even when `"GameTracker"`, `"Stats"`, `"WorldMap"`, or `"Upgrades"` is active over `"Hud"`. Gating `hkPdaHandleMessage` & `hkPdaUpdate` with `IsNonHudScreenOpen()` prevents `Up Arrow` from ever opening the phone over modal screens.

### Sub-App Fixes (`Reports`, `Contacts`, `Messages`, `Camera`)
* **`Smartphone_HideAll` (`0x1405E66B0`) Pitfall:** Calling `Smartphone_HideAll` destroys sub-menu Flash state (`mMenuState = 0`, `TextInbox_Hide`, pops `"SocialHub"`). Removed from `PushNativeUIScreen` and `Camera`; visibility switching now uses `_root.mc_smartphone._visible` cleanly, hiding vanilla dragon chassis whenever `state == 0` or `state == 1`.
* **`Reports` (`$HUD_SMARTPHONE_BIOS` -> `"CaseComplete"`):** Controlled by `_root.gBiosAvailable` (`0x1406377B2` checks 45 progression flags `1..0x2D`) and globals `0x142431A14` / `0x142430FFC = 4`. If `gBiosAvailable == false`, display a clean in-phone status toast rather than leaving an empty vanilla dragon frame (`22.22.36.33`); when `true`, dispatch natively and ensure `mc_smartphone._visible = false`.
* **`Camera` (`SetState11 = 0x140612640` / `gCameraAvailable = 0x1405E01C0`):** Only `1` caller in `sdhdship.exe` (`0x1404F267D`) enters scripted camera (`mState = 11 -> 12`) when Wei has camera equipped (`0x1405EE440`). In mission (`cameraAvailable == true`), trigger native camera via `mState = 11` + `pMsgShowPhone`. In free roam (`cameraAvailable == false`), open **HK Noir Camera Viewfinder (`AndroidScreen::Camera`)** to snap clean lossless `.png` screenshots straight from DX11 swapchain into `plugins\PhoneMusic\Photos\`.


---

## 8. v1.4.0 Session Findings (`online_gathered_information.txt`, `07.34.18` & `080434`/`080455` Screenshots)

* **`VERIFIED` — Why `Up Arrow` Stopped Opening Phone (`IsNonHudScreenOpen`):** `sdhdship.exe` permanently keeps `"GlobalOverlay"` active alongside `"Hud"` inside `UIScreenManager + 0x18`, so checking `topScr != hudScreen || nextNode != sentinelAddr` returned `true` on every gameplay frame. Fixed by matching explicit modal screen names (`"PauseMenu"`, `"GameTracker"`, `"Stats"`, `"WorldMap"`, `"Upgrades"`, `"CaseComplete"`, `"SocialHub"`, `"Wardrobe"`, `"GarageBrowser"`, `"PhotoBrowser"`, `"MissionRewards"`, `"MainMenu"`, `"Options*"`, `"SaveLoad"`, `"DialogBox"`, `"NISPause"`, & minigames) rather than list length.
* **`VERIFIED` — Active Mission Detection via `ProgressionTracker`:** `UIHKScreenPauseMenu::vt[1]` (`0x140634F50`) dynamically queries `ProgressionTracker::Instance()` (`0x1404AB870`) -> `GetActiveGameSlice()` (`+0x15F0`), checking `slice != nullptr && slice->mPending (+0x14B) == 0 && slice->mType (+0x10C) in {6..11}` for `CANCEL_MISSION`. Used cleanly (alongside minigames & `NISPause`) to yield custom music automatically so native game soundtracks play during any mission.
* **`VERIFIED` — Pause Behavior & UI Policy:** `[ESC]` Pause Menu (`PAUSED 暫停`) keeps zero custom UI overlays and pauses custom Phone Music smoothly (`PauseBehavior::Mute`) so game pause behavior/music remain vanilla.
* **`VERIFIED` — Double Input Isolation:** Removing `ImGuiConfigFlags_NavEnableKeyboard` and swallowing both `WM_KEYDOWN`/`WM_KEYUP`/repeats in `hkWndProc` plus matching `RIM_TYPEKEYBOARD` VKs in `hkGetRawInputData` prevents simultaneous dual-UI navigation when pressing Arrow keys.
* **`DOCUMENTED` & `DESIGNED` — 2012 Hong Kong Timeline & Visual Coherence (`online_gathered_information.txt`, `080434.png`, `080455.png`):** Fixed `"HK 5G"` -> **`"3G"`** (authentic 2012 Hong Kong setting), retained restrained 2012 Hong Kong hardware frame (`080455.png` proportions & hairline borders), and adopted `080434.png`'s clean matte espresso/obsidian + sand-gold Music Player (`Now Playing` waveform card + `Tracklist Sheet` with centered bottom capsule controls).
* **`VERIFIED` — Steam "Still Running" Exit Deadlock Fixed (`~AudioEngine` under OS Loader Lock):** During `ExitProcess(0)` -> `DLL_PROCESS_DETACH(lpReserved != nullptr)`, static global destructors (`AudioEngine::~AudioEngine()`) ran after Windows terminated secondary threads, blocking `TID 16192` permanently inside `worker.join()` / `ma_device_uninit()`. Added `AudioEngine::PrepareProcessTermination()` + `std::try_to_lock` shutdown guards in `PlayerController::Shutdown(true)` and `log::Shutdown(true)` so game quit exits instantaneously.
* **`VERIFIED` — v1.4.1 Smooth Pause/Mission Fade, Telemetry Logs & 1-Click Revert Uninstaller:** Updated `AudioEngine::DataCallback` in `src/audio.cc` so pausing (`[ESC]`) or entering an active mission smoothly ramps gain down (`~0.4s` exponential fade via `0.00022f` step before freezing frames) rather than hard-cutting. Removed `"SaveLoad"`, `"DialogBox"`, `"ScriptableList"`, `"MainMenu"` from `GetBlockingModalScreenName()`, added transition logs in `hkPdaHandleMessage` / `hkPdaUpdate`, and bundled `Uninstall_Revert_To_Vanilla.bat`/`.ps1` + Install/Revert choice inside `Install_Setup_Helper.ps1`.

---

## 9. v1.5.0 Session Findings (Native Wei Phone OS Update, Camera-Mod, Nexus Compatibility & Main Menu Fix)

* **`VERIFIED` — Nexus Community Mod Compatibility (`mods/182`, `118`, `172`, `124`):**
  * `Wei Shen's Wallpaper Phone Mod (182)` and `Fix for all clothes-outfits (124)` use `FileRedirector.asi` + `RedirectorData\UI\Hud_TexturePack.perm.bin/.temp.bin` (`SMARTPHONE_FRAME_HD`, `PHONEBK01..03`, `CELLPHONEFLIP_00000..00005` verified via `texripper.exe` `118`).
  * `SDIMEFix (172)` uses identical `dinput8.dll` (`1,198,304` B Ultimate ASI Loader) + `plugins\*.asi` + `THIRD-PARTY-NOTICES.md` layout.
  * By keeping **`_root.mc_smartphone._visible = true`** and hiding **only** `_root.mc_smartphone.mc_rootMenu._visible = false`, Wei's real physical phone chassis, native top status strip (`進口手機 | Clock | Signal | Battery`), physical Home button bezel, AND modded Mod-182 phone wallpapers stay 100% visible, with our OS update rendered cleanly *inside* Wei's LCD screen.
* **`VERIFIED` — Exact Pixel Measurements of Wei's Native Phone LCD (`2026.12.12 - 21.16.20.08.png`, `1920x1080`):**
  * Outer dark bezel: `x = 1527..1817`, `y = 446..996`; top status strip: `y = 480..500`; bottom hardware Home bezel: `y = 918..996`.
  * Inner LCD viewport (`px=1594.0, py=578.4, pscale=1.10`): `lcdLeft = px - 45*pscale` (`1544.5`), `lcdRight = px + 190*pscale` (`1803.0`), `lcdTop = py - 67*pscale` (`504.7`), `lcdBottom = py + 305*pscale` (`913.9`) scaled by `displaySize / (1920, 1080)`.
* **`VERIFIED` — Native First-Person Camera (`SDmodding/Camera-Mod` + `sdhdship.exe` Disassembly):**
  * `SDmodding/Camera-Mod` patched `FlashShowMenu` `gCameraAvailable` write (`0x1405e0267` in Steam DE, shifted `+0x1A0` from `0x5E00C7`), `CanShowCamera` (`0x1405d49c0`, unique AOB `40 53 48 83 EC 20 48 8B D9 E8 ? ? ? ? 84 C0 74 34`), and `UIHKScreenCamera` shutter update (`0x140641e40`, unique AOB).
  * `UIHKScreenCamera::Update` (`0x14063cb40`) checks `IsPhoneCameraHeld` (`0x1405ee3c0`, unique AOB `48 83 EC 28 E8 ? ? ? ? 48 85 C0 74 49 8B 15 ? ? ? ? 48 8B C8 E8 ? ? ? ? 48 85 C0 74 36 48 8B 48 60`) and pops `"Camera"` if `0`.
  * Pushing native `"Camera"` UIScreen + enabling `IsPhoneCameraHeld` & `CanShowCamera` hooks during free-roam Camera sessions puts Wei directly into native **First-Person Camera view** (`UIHKScreenCamera` zoom/focus) and captures `.png` photos cleanly via `ScreenCam_Shutter` + DX11 backbuffer snapshot to `plugins\PhoneMusic\Photos\`.
* **`VERIFIED` — Main Menu Simultaneous Double Music Bug (`2026.12.13 - 11.06.30.100.png`):**
  * *What & Why:* `hkPdaUpdate` stops ticking on `MainMenu` / `Splash`, while `hkPresent` only checked `pauseMenuHeartbeat` + `gEventPauseFlag`, so `RefreshAudioPauseLocked()` unpaused custom audio right over `MAIN MENU` music.
  * *How:* Added `PlayerController::SetFrontendMenuActive(bool)` checked periodically in `hkPresent` via `UIScreenManager` (`!mgr || !GetScreen("Hud") || GetScreen("MainMenu") || GetScreen("Splash") || GetScreen("LoadScreen")`), cleanly muting custom phone music outside live `"Hud"` gameplay.
* **`VERIFIED` — `SaveConfig` INI Duplication Bug (`settings.ini`):**
  * `WritePrivateProfileStringW` left duplicate `[PhoneMusic]` blocks (`MiniHudCorner=0` overriding `MiniHudCorner=1`). Replaced `SaveConfig` with clean `CreateFileW(CREATE_ALWAYS)` full INI serialization defaulting `MiniHudCorner=1` (`TopRight`) and `MiniHudMode=1` (`AlwaysOn`).

---

## 10. v1.5.1 Session Findings (SMS Overlap Fix, Reports Restoration, 080434 Music UI & Vanilla Mission Camera)

* **`VERIFIED` — Tran SMS & Contacts `mc_rootMenu` Overlap Bug (`12.01.07`, `12.02.05`, `12.02.40`):**
  * *What:* Opening native `Messages` (Tran's text) or `Contacts` rendered vanilla `CONTACTS / MESSAGES / REPORTS / SOCIAL HUB` text directly over top of SMS conversations and `"No Contacts"`/`"No Messages"`.
  * *Why:* `SyncPhoneVisualSnapshot()` in `src/hooks.cc` forced `_root.mc_smartphone.mc_rootMenu._visible = true` whenever `state != 1` (including `state == 2` Contacts and `state == 3` Messages), and `LaunchVanillaPhoneSubApp()` turned `mc_rootMenu._visible = true` prior to dispatch.
  * *How:* Never set `mc_rootMenu._visible = true` inside `SyncPhoneVisualSnapshot()` or `LaunchVanillaPhoneSubApp()` — keep `_root.mc_smartphone._visible = true` while forcing `_root.mc_smartphone.mc_rootMenu._visible = false` so Contacts and Messages render cleanly with zero legacy menu ghosting.
* **`VERIFIED` — Restored Police `Reports` App (`$HUD_SMARTPHONE_BIOS`, 6-App 2x3 Grid):**
  * Restored `PhoneActionRequest::Reports = 3` (`$HUD_SMARTPHONE_BIOS`) in Wei's Phone Home grid (`Music`, `Contacts`, `Messages`, `Reports`, `Camera`, `Audio`) with `biosAlert` badge dot so players never miss case progression reports, holstering cleanly when `CaseComplete` opens.
* **`VERIFIED` — 90ms `frontendActive=1` Blip & Mission Camera Untouched Rule (`PhoneMusicPlayer.log` / `12.01.46`):**
  * *What & Why:* `IsFrontendMenuActive()` previously returned `true` whenever `GetScreen("Hud") == nullptr` without checking active modal/gameplay screens (`Camera`, `CaseComplete`, `PauseMenu`, etc.), causing `~90ms` screen transitions to trigger `frontendActive=1` audio mute blips and cancel free-roam camera state. Furthermore, hooking `CanShowCamera` / `IsPhoneCameraHeld` / `ScreenCam_Shutter` risked interfering with default Camera missions.
  * *How:* Removed game Camera function hooks (`CanShowCamera` / `IsPhoneCameraHeld` / `ScreenCam_Shutter` left 100% vanilla untouched), ensured Camera during missions pushes `"Camera"` completely unmodified, routed Free-Roam Camera cleanly into `AndroidScreen::Camera` HUD-free viewfinder PNG capture (`plugins\PhoneMusic\Photos\`), and updated `IsFrontendMenuActive()` + `hkPresent()` with `GetBlockingModalScreenName() == nullptr` and a `420ms` sustained transition debounce.
* **`VERIFIED` — Minimalist `080434.png` Two-View Music UI Inside Wei's LCD (`12.02.49` / `12.03.05` Clip Fixes):**
  * Rebuilt `RenderAndroidMusicApp()` to mirror `Screenshot 2026-12-13 080434.png` inside Wei's `~258x409` LCD: View 1 (**Now Playing** — unboxed header with `<`, Playlist, `♥`; warm gold/obsidian Vinyl Album Art square; Title/Artist; clickable Golden Waveform; rounded **Capsule Dock** `[SHF | |< | ▶/|| | >| | ≡]`) <-> View 2 (**Raised Dark-Bronze Tracklist Sheet** — top drag pill, dimmed current-track strip, toggleable `/ Find` bar, `DrawEllipsizedText()` stopping cleanly at `durX - 10px` to prevent timestamp collisions, exact sheet bottom clamping above Capsule Dock so zero bottom row is clipped), and full side-by-side layout in `[R]` Wide mode.
* **`VERIFIED` — Camera Capabilities Audit, Selfie Check & Viewfinder Fixes (`12.40.28.38.png`):**
  * *Engine Reality Check:* Inspected `sdhdship.exe` strings (`SELFIE_STRINGS=0`) and `SDmodding/Camera-Mod/dllmain.cpp` (`0x5E00C7` `gCameraAvailable`, `0x5D48F0` `CanShowCamera`, `0x641CC0` `UIHKScreenCamera`). Sleeping Dogs DE has **no Selfie mode**, and **1st-person Camera** only triggers inside scripted photo missions when `ProgressionCameraComponent` attaches Wei's held-camera state (`[actor + 0xCD]`); forcing global `BaseCameraComponent` hooks conflicts with combat/vehicle/mission cameras.
  * *Viewfinder Fixes (`v1.5.2`):* Swallowed RawInput `usButtonFlags` (`Left`/`Right Click`) while keeping `lLastX`/`lLastY` camera orbit smooth in `AndroidScreen::Camera` (prevents Left Click from punching), auto-cleared `PointerMode`, rendered crisp `0.16s` `shutterFlashUntilSec` white flash, added `Saved viewfinder photo:` logging, and displayed exact PNG save path `plugins\PhoneMusic\Photos\SDDE_Photo_*.png` in the Viewfinder bottom bar (never captured into saved PNGs).

---

## 11. v1.6.0 Session Findings (Perceptual Volume Fix, Renamed Settings & Conflict-Free Custom Wallpapers)

* **`VERIFIED` — Volume Responsiveness & Key-Repeat / Click Bug Fix (`src/audio.cc`, `src/hooks.cc`, `src/overlay_ui.cc`):**
  * *What & Why:* Linear gain scaling (`volume / 100.0f`) mapped `50%` to `0.50` (`-6 dB`, barely quieter than `100%`), `hkWndProc` dropped held-arrow key repeats (`(lParam & (1<<30)) == 0`), and clicking the Settings `Volume` row only incremented `+5` even when clicking the left `<` side.
  * *How:* Switched `AudioEngine::SetUserVolume` to perceptual loudness (`pow(c, 1.85f)` -> `0%=0.0`, `25%=0.077`, `50%=0.28`, `100%=1.0`), allowed directional/volume repeats in `hkWndProc` + added global `-`/`+` hotkeys on Phone, and split Settings row click detection (`x < p0.x + 0.62*w` decrements `-1`, right side increments `+1`).
* **`VERIFIED` — Mod 182 Compatibility & Custom Phone LCD Wallpapers (`src/wallpaper.hh/.cc`, `src/overlay_ui.cc`):**
  * Inspected `Wei Shen'S Wallpaper Phone Mod 182 0.0.3` (`dinput8.dll` 6 KB legacy shim + `FileRedirector.asi` + `RedirectorData\UI\Hud_TexturePack.*`). Users running Mod 182 keep our `1.19 MB` Ultimate ASI Loader `dinput8.dll` so both `.asi` plugins load seamlessly.
  * Renamed `Audio Setup` -> **`Settings`** and added `Wallpaper` cycling (`< Mod 182 >` vs any `.png/.jpg/.jpeg/.bmp` inside `plugins\PhoneMusic\Wallpapers\`). Zero `.big`/`.bin`/Flash edits -> **zero conflicts**. Decoded via built-in Windows **WIC** (`IWICBitmapScaler` Fant capped at `<=1024px` max dimension so even `8K` `7680x4320` PNGs use `<4 MB` VRAM) and rendered cleanly with center-crop UVs matching Wei's `235:372` (`~5:8`) portrait LCD (`Wallpapers/`, `Photos/`, `playlists/` cleanly skipped by `ScanMusicLibrary`).

---

## 12. v1.6.1 Session Findings (Portrait-Only Enforcement & Vivid Wallpaper Frosted Icon Readability)

* **`VERIFIED` — Removed Wide Landscape Mode (`Screenshots 13.52.34.59.png`, `13.52.53.60.png`):**
  * *What & Why:* Pressing `R` (`Wide`) rendered a horizontal 16:9 smartphone bezel overlapping Wei Shen's upright 2012 dragon chassis in the world. Per user feedback, removed `[R]` hotkey handling, the `View` row inside Settings, `DrawPhoneChassis2012()`, and all landscape UI/toggle branches across `src/hooks.cc`, `src/player_state.cc`, and `src/overlay_ui.cc` (`PhoneLandscape` INI key kept readable as no-op for backward compatibility while portrait LCD is always enforced and verified by updated `phone_player_tests.cc`!).
* **`VERIFIED` — Custom Wallpaper Transparency & App Icon Readability (`src/overlay_ui.cc`):**
  * Lightened the Home scrim (`alpha 42` top -> `alpha 84` bottom) when displaying a custom wallpaper (while preserving `alpha 152..198` over `< Mod 182 >`), lowered outer app tile backdrop opacity (`alpha 118` unfocused / `196` focused) so custom artwork shines through clearly, and housed every vector app icon inside a crisp dark high-contrast rounded icon badge (`alpha 242`) with a fine gold accent rim and subtle drop-shadowed ivory labels so all 6 apps stay legible over any bright wallpaper.
* **`VERIFIED` — Final Publish Package Consolidated (`nexus_mod_to_Publish\`):**
  * Credited **razzprime23** for Original Idea & Direction, **Google Antigravity** for Engineering/Build/Research, and all open-source / modding contributors (`ThirteenAG`, `TsudaKageyu`, `Omar Cornut`, `mackron`, `nothings`, `aUsernameWoW`, `SDmodding`, `MirrorWntr`). Verified clean zero-audio, zero-image, zero-ReShade release packaging.
