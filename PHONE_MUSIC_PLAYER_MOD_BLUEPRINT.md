# In-Game Phone Music App for SDDE (Sleeping Dogs: Definitive Edition) DEC-2026 — Engineering Blueprint

**Original Concept & Direction:** razzprime23  
**Architecture & Built With:** Google Antigravity  
**Project Workspace:** `<RepoRoot>\`
**Target Game:** *Sleeping Dogs: Definitive Edition* (`sdhdship.exe`, x64 DirectX 11 + Wwise 2012.2 + Autodesk Scaleform GFx)
**Target Release Platform:** Nexus Mods & GitHub (`PhoneMusicPlayer.asi` via `dinput8.dll` / Ultimate ASI Loader — 100% Steam Achievements safe)

---

## 1. Feasibility & Ecosystem Check (Verified Across Internet / GitHub / Nexus Mods)

### Is this mod possible?
**Yes — 100% possible**, and there is currently **no existing Nexus Mods release** that gives Wei Shen a working on-foot/in-game **Phone Music Player**.
- Existing mods on Nexus Mods & GitHub only cover **car radio stations** (`SDRadio` by aUsernameWoW, `Imperial Radio`, `PointBlank Records`) or combat BGM swaps (`Combat Music Mod`).
- Inside the game engine (`sdhdship.exe`), Wei Shen's car radio is hard-gated to vehicles via `Radio::TurnOffRadio` (`ms_player_radio` -> `radio_off`, `-96 dB` on bus `radio_car`) when stepping out of a vehicle.
- Meanwhile, Wei Shen's in-game phone (`UIHK_PDAWidget` inside `UIHKScreenHud`) runs a full C++ state machine paired with an **Autodesk Scaleform GFx** movie (`Scaleform::GFx::Movie* mMovie`) and root menu widget (`UIHK_PDARootMenuWidget`).

### Existing Open-Source Building Blocks (MIT / Open Source Reference)
You do not need to reverse-engineer the whole engine from scratch. Four verified repositories map out every piece required:
1. **`aUsernameWoW/sleeping-dogs-custom-radio` (`SDRadio`)** — Pattern-scans `sdhdship.exe` (no fragile single-version addresses), hooks Wwise 2012.2 `AK::SoundEngine` / custom soundbank registration (`core/bank.cc`, `core/stream_io.cc`), decodes MP3/FLAC/WAV (`dr_libs`), OGG (`stb_vorbis`), and `.m4a`/AAC (`Media Foundation`), and hooks `TiDoGame::EnterAudioState` (`pause_game` / `resume_game`).
2. **`SDmodding/SDK` (`theory` branch)** — Header definitions verified for `UIHKScreenHud`, `UIHK_PDAWidget`, `UIHK_PDARootMenuWidget`, `Radio`, `Scaleform::GFx::Movie`, and HUD radio widget.
3. **`SDmodding/Camera-Mod`** — Live example showing how `dllmain.cpp` hooks into `UIHK_PDARootMenuWidget` / `CanUseCamera` inside the in-game phone using `MinHook`.
4. **`SDmodding/UIScreenConv` + `SDmodding/FileRedirector`** — Needed *only* if you go the native Flash `.swf`/`.gfx` phone icon path (`UI.big` -> `.perm.bin` -> `.swf` -> edit -> `.bin` -> `RedirectorData\`).
5. **`sneakyevil/SD-ModMenu`** — Demonstrates clean DirectX 11 `IDXGISwapChain::Present` overlay UI inside SDDE (`sdhdship.exe`).

---

## 2. Two Architecture Options (Implemented Hybrid Native Scaleform Path vs Offline SWF Editing)

### Architecture Option A (Implemented DEC-2026): Live Native Scaleform Phone Slot + In-Bezel DX11 LCD App (Zero `FileRedirector.asi` Needed!)
How it works seamlessly right inside Wei Shen's phone without touching `.big` files on disk:
1. **Runtime Scaleform Menu Injection (`Smartphone_AddMenuItem`):**
   - Hook `Flash_SmartphoneAnimateIntro` and `Flash_SmartphoneShowMenu` (resolved dynamically via `UIHK_PDAWidget::handleMessage` AOBs).
   - Inject **`MUSIC`** directly into `RootMenuList` via Scaleform `GFx::Movie::Invoke("Smartphone_AddMenuItem", ["MUSIC", "img://Icon_highlight"])` + `Smartphone_Refresh()` on the game UI thread, and draw a crisp glossy cyber-HK vector music icon directly inside Wei's `64x64` slot box.
2. **In-Bezel Phone Glass UI + Authentic PDA Audio (`0x9e75334e`):**
   - Hook `UIHK_PDAWidget::handleMessage` (`vt[3]`) + `UIHK_PDAWidget::update` (`vt[2]`) via MSVC RTTI.
   - Selecting `MUSIC` plays the engine's genuine `play_pda_click` SFX, calls `Smartphone_HideAll()`, preserves Wei's real `Smartphone_Frame_HD` bezel, dragon wallpaper, status bar, and helpbar, and renders the portrait Music App + optional `[+]` PoliceOS Slide Drawer via DX11 (`ImGui`) directly inside the live glass aperture (`hud_pda_5.bin` coordinates scaled live across all resolutions).
   - **Zero `.big` / `.swf` conflicts** with `SDRadio.asi`, HD HUD mods, or custom texture packs — **zero external `FileRedirector.asi` dependency** and **zero separate hotkey overlay** needed!

### Architecture Option B: Native Scaleform Phone Icon + Custom Submenu (Advanced v2.0 Polish)
If you want a literal new **Music icon inside the 3D phone screen itself**:
1. Extract the HUD/PDA `UIScreenChunk` `.bin` screen from `UI.big` (using SDDE archive/BigFile extractor tools + `SDmodding/UIScreenConv`).
2. Convert `.bin` -> `.swf` with `UIScreenConv`.
3. Edit the ActionScript 2/3 & vector icon in **JPEXS Free Flash Decompiler (FFDec)** to add a "Music" app entry in `PDARootMenu` that dispatches a custom `fscommand` / UI message hash (`msgId`).
4. Repack `.swf` -> `.perm.bin` (plus empty `.temp.bin`) and place under `RedirectorData\UI\...` loaded by `SDmodding/FileRedirector`.
5. Intercept the `msgId` inside `UIHK_PDAWidget::handleMessage` in C++ and render either Scaleform list text or a lightweight DX11 song picker overlay over the open phone screen.

---

## 3. Audio Engine Design (How Music Plays Smoothly On-Foot AND In-Car)

To feel like an official Rockstar/United Front feature and run smoothly at 60 FPS with zero stutter:

| Concern | How to Handle Cleanly |
|---|---|
| **Audio Bus Routing** | Route decoded PCM through **Wwise `master_music`** (NOT `radio_car`, which hard-mutes to `-96 dB` when stepping out of cars!). Optionally check `Radio::PlayerInVehicle()` (`Radio::TurnOffRadio()`) so car radio automatically mutes when your Phone Player is actively playing. |
| **Pause / Cutscene Ducking** | Hook `TiDoGame::EnterAudioState` (same pattern `SDRadio` uses for `pause_game` / `resume_game`) so opening Pause/Map pauses playback cleanly, and lower volume (~25–30%) automatically during `STATE_INCOMING_CALL` / `STATE_OUTGOING_CALL` (`UIHK_PDAWidget::mState`) or cutscenes! |
| **Zero-Stutter Streaming Thread** | Decode audio on a dedicated low-overhead background worker thread with a small lock-free ring buffer (~0.5–1.5 MB RAM, ~2–3 seconds ahead). **Never decode MP3/FLAC on the DX11 render thread or game main thread**—this guarantees zero frame drops across integrated and dedicated GPUs. |
| **Format Compatibility** | Bundle header-only `dr_mp3.h`, `dr_flac.h`, `dr_wav.h` (`dr_libs`) + `stb_vorbis.c` (`stb`) + Windows `Media Foundation` (`mfreadwrite.h`) for `.m4a` AAC — identical proven pipeline used by `SDRadio Build 93`. Skip `.mp4`/`.opus` cleanly or transcode via FFmpeg. |
| **Optional Headphone Bonus** | While on foot, swap/blend a mild clean hi-fi stereo mix, or detect entering a car to offer "Seamless Phone Bluetooth -> Car Stereo" handoff! |

---

## 4. Compatibility Rule for Nexus Mods (CRITICAL!)

Do **NOT** distribute a mod that requires players to downgrade `sdhdship.exe`!
- **`SDmodding/SDK` uses hardcoded Steam v1.0 RVAs** (e.g., `0x5E9520`, `0x5EB3C0`). Mods compiled with raw hardcoded RVAs (`Camera-Mod`, `SD-ModMenu`) **crash** on latest Steam (`sdhdship.exe`) or GOG versions unless users download a downgraded `v1.0` exe.
- **Better Engineering (`SDRadio` Pattern Scanning Approach):**
  - Instead of fixed RVAs, resolve target functions at DLL attach time via **AOB / byte-signature scanning** (like `SDRadio`'s `core/scan.cc` + `core/hooks.cc`).
  - Ship cleanly via **ThirteenAG's Ultimate ASI Loader (`dinput8.dll` x64)** + `plugins\PhoneMusicPlayer.asi`.
  - Include PDB crash minidump / clean file logging (`plugins\PhoneMusicPlayer.log`) so Nexus Mods users can report any issue cleanly.

---

## 5. Exact Prerequisites & Local Build Requirements

To compile an `.asi` (x64 Windows DLL) mod cleanly on Windows (either via Visual Studio / MSVC or portable `llvm-mingw`):

### A. Software Tools to Install
1. **Visual Studio 2022 Community (Free)** (or Visual Studio Build Tools 2022)
   - Required Workload: **"Desktop development with C++"**
   - Components: **MSVC v143 - VS 2022 C++ x64/x86 build tools**, **Windows 10/11 SDK** (`10.0.22621.0` or latest)
   - Exact Project Target verified from `SDRadio` & `SDmodding/SDK-Playground`: `Platform = x64`, `Configuration = Release`, `PlatformToolset = v143`, `ConfigurationType = DynamicLibrary (.dll renamed to .asi)`, `CharacterSet = MultiByte` (or Unicode-safe Win32).
2. **Reverse-Engineering / Signature Verification Tools (Optional for Option B or New Hooks):**
   - **Ghidra** (free NSA x64 disassembler) or **IDA Free** + `sneakyevil` public v1.0 debug symbols (`SDmodding/TheoryEngine` references) to inspect `UIHK_PDAWidget` / `TiDoGame` byte signatures.
   - **JPEXS Free Flash Decompiler (FFDec)** + **`SDmodding/UIScreenConv`** + **`SDmodding/FileRedirector`** *(only needed for Option B native SWF icon modding)*.

### B. C++ Libraries (Zero Heavy Package Managers Needed)
All of these are lightweight header/source drops:
- **`TsudaKageyu/minhook`** — Clean x64 inline function detouring (`MH_CreateHook`, `MH_EnableHook`).
- **`ocornut/imgui`** (`imgui_impl_dx11.cpp`, `imgui_impl_win32.cpp`) — Zero-lag DirectX 11 overlay UI (~0.1 ms GPU cost, stable 60 FPS).
- **`mackron/dr_libs`** (`dr_mp3.h`, `dr_flac.h`, `dr_wav.h`) + **`nothings/stb`** (`stb_vorbis.c`) — Single-header audio decoders.
- **Windows SDK built-in libs** (`d3d11.lib`, `dxgi.lib`, `mfplat.lib`, `mfreadwrite.lib`, `mfuuid.lib`).
- **`ThirteenAG/Ultimate-ASI-Loader`** (`dinput8.dll` x64 — already installed in your game folder alongside `SDRadio`!).

---

## 6. Smooth 60 FPS Performance Budget Guardrails

To guarantee **zero FPS drops or stutters** while playing across all hardware tiers:
1. **Never allocate/free heap memory every frame inside `IDXGISwapChain::Present`** — build the sorted/filtered track list ONCE on background startup scan (in a background `std::thread`, never blocking game boot!).
2. **Do not load album cover art PNG/JPGs lazily mid-driving** — if showing cover art, decode at most 1 thumbnail asynchronously on track change resized to small `128x128` texture on GPU.
3. **Skip heavy `.mp4` / invalid containers on startup scan** — validate headers cleanly so broken files never hitch the audio thread.
4. **Keep DX11 Render Passes clean** — avoid D3D11 resource leaks in `Present` / `ResizeBuffers` (always release temporary RTVs cleanly before game alt-tab/resolution change; pure vanilla rendering keeps Fullscreen 100% stable).

---

## 7. Completed Build -> Test -> Nexus Mods Release Status (DEC-2026)

1. **Milestone 1 — Minimal "Hello ASI" + Pattern Scanner & Log (Completed)**
   - Built `PhoneMusicPlayer.asi` (`x64 / Release`), verified log confirms game base address, AOB hooks, & clean attach without touching Steam Achievements or forcing windowed mode.
2. **Milestone 2 — Background Audio Engine + Hotkey Control**
   - Port/adapt ring-buffered audio stream + Wwise `master_music` routing + `pause_game` hook. Verify smooth on-foot + in-car playback + zero FPS impact using `F9`/`F10` debug hotkeys.
3. **Milestone 3 — Phone (`UIHK_PDAWidget`) State Detection + DX11 Phone UI**
   - Hook `IDXGISwapChain::Present` + `WndProc` + scan `UIHKScreenHud::PDA` `mState` (`STATE_ROOT_MENU` vs `STATE_IDLE` vs `STATE_INCOMING_CALL`).
   - Open your Music Player UI cleanly when Wei opens his phone, auto-pause/duck during calls, close when Wei puts the phone away.
4. **Milestone 4 — Packaging & Publishing on Nexus Mods**
   - Package clean ZIP structure matching Vortex / Manual users:
     - `plugins/PhoneMusicPlayer.asi`
     - `plugins/PhoneMusicPlayer/PUT-YOUR-MUSIC-HERE.txt`
     - `plugins/PhoneMusicPlayer-THIRD-PARTY-NOTICES.md` (MIT/Public Domain notices for MinHook, Dear ImGui, `dr_libs`, `stb_vorbis`, plus clear credit to `aUsernameWoW/SDRadio` and `SDmodding/SDK` research!)
     - Optional `dinput8.dll` (`Ultimate ASI Loader`) with note on compatibility if user already has `SDRadio`.
   - **Milestone 4 — Final Packaging (Completed):** Clean zero-song standalone ZIP (`In_Game_Phone_Music_App_SDDE_DEC_2026.zip`) verified alongside `SDRadio.asi` (dual AOB hook immune to prologue patches), Pause Settings Audio Controls (`Phone Music App` vs `Default Game Music`), Search, `Multi-Select` playlist builder, and 100% Steam Achievements safety.
