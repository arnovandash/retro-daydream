# retro-daydream

Standalone VR retro gaming & virtual environment frontend for the **Lenovo Mirage Solo** (Google Daydream). Built with native C/C++, OpenGL ES 3.0, and the Google VR NDK (`gvr-android-sdk`) with `libretro` virtual CRT emulation, 3DoF raycast lightgun support, and swappable environments. The engine (`core/`) is modular and platform-agnostic, so it can be ported to other headsets (e.g., OpenXR / Quest / desktop) with a thin platform adapter.

> **No bootloader unlock or root required.** Runs on stock Android 8.0 Daydream OS (sideload via `adb install` or community stores like Opendream) and prompts for storage permission on first launch.
>
> **Disclaimer:** This project is vibe coded for personal use. No support is provided, and things are almost guaranteed to break — use at your own risk.

## Screenshots

| Dark Lounge + World-Space Menu | Neon Lounge + Time Crisis (GunCon) | Neon Lounge + Elemental Gearbolt |
|---|---|---|
| ![Dark Lounge with Curved CRT, 3D handles, and Dear ImGui VR menu](docs/screenshots/lounge-menu-sonic.png) | ![Neon Lounge with 3DoF raycast lightgun aiming in Time Crisis](docs/screenshots/neon-lounge-time-crisis.png) | ![Live 3DoF lightgun gameplay on curved CRT in Elemental Gearbolt](docs/screenshots/neon-lounge-lightgun-action.png) |
| *Dark Lounge with Curved CRT, cyan/magenta 3D Yaw/Pitch rotation handles, and the world-space Dear ImGui VR menu (`Genesis Plus GX` — Sonic & Knuckles).* | *Neon Lounge environment with 3DoF raycast lightgun aiming (`PCSX-ReARMed` — Time Crisis GunCon).* | *Live 3DoF lightgun gameplay on the curved CRT (`PCSX-ReARMed` — Elemental Gearbolt).* |

## Current Features

### Emulation & Cores
- **4 Bundled `arm64-v8a` `libretro` Cores:**
  - **NES:** `fceumm` (`.zip`, `.nes`)
  - **SNES:** `snes9x` (`.zip`, `.sfc`, `.smc`)
  - **Sega Genesis / Mega Drive & Sega CD:** `genesis_plus_gx` (`.zip`, `.md`, `.gen`, `.bin`, `.chd`, `.cue`, `.m3u`)
  - **PlayStation 1:** `pcsx_rearmed` (`.chd`, `.cue` + `.bin`, `.m3u`, with Sony PS1 BIOS boot logo enabled by default)
- **Decoupled 60 Hz Emulation Thread:** Head tracking locked at 75 Hz via `GvrLayout` async reprojection while `libretro` cores run at native FPS with double-buffered RGBA texture uploads and automatic **Pause-on-Menu** (pauses emulation and flushes audio while the VR menu is open).
- **Save/Load States & Auto-SRAM:** 5 quick save-state slots per game (`/sdcard/RetroDaydream/states/`) and automatic SRAM save/load (`/sdcard/RetroDaydream/saves/`).
- **Live Core Options:** Edit core settings in VR, save **Global Core Defaults** (`config/core_*.opt`), and save/clear **Per-Game Overrides** (`config/game_*.opt`).

### Multiple Screen Types, Environments & 3D Positioning
- **Multiple Screen Types:** Switch live between **Curved CRT** (with optional CRT scanlines shader), **Flat Projector**, and **No Screen** (environment-only mode).
- **4 VR Environments:** Procedural **Lounge**, synthwave **Neon Lounge** (furniture silhouettes + glowing pink/cyan LED strips & grid), **Void**, and stereo **Passthrough / See-Through** (`gvr_beta_set_see_through_config` when enabled in Daydream *Settings → Beta features*).
- **3D TV Positioning & Handles:** Grab the screen to move, depth-slide, or scale it, toggle **Face Me on Drag**, rotate directly with **cyan (Yaw)** and **magenta (Pitch)** 3D handles or sliders, and save/load **Room Profiles (`P1–P4`)** with a selectable **Startup Default**.

### 3DoF Raycast Lightgun
- **CRT-Warp-Compensated Raycasting (`RETRO_DEVICE_LIGHTGUN` + `RETRO_DEVICE_POINTER` fallback):** Accurate aiming across both **Curved CRT** and **Flat Projector** screens.
- **Flush `4 mm` VR Crosshair & Port Pickers:** Toggleable reticle locked to the laser tip, **Port 1 / Port 2** controller device pickers in the Game tab, and auto-configuration for PS1 GunCon / Konami Justifier (with Port 2 joypad routing) and Sega CD lightgun titles.
- **Wand + Gamepad Controls:** Touchpad click to shoot, off-screen/bottom to reload, top for Start, left/right for Aux A/B, plus Xbox gamepad buttons (`R2` trigger, `Start`, `Select`, `A`/`L1` reload/Aux A, `X`/`R1` Aux B).

### Spatial Audio
- **6DoF TV-Anchored Binaural Audio:** Real-time OpenSL ES stereo spatializer with ITD, ILD, contralateral head-shadow & behind-head low-pass filtering, inverse-distance rolloff + air absorption, and TVCorner-inspired 8-tap early reflections + damped diffuse stereo room tail (toggleable in **Display & Room** and saved in Room Profiles; room reverb disabled in Void).
- **Low-Latency OpenSL ES Tuning:** 256-frame buffers, `SL_ANDROID_PERFORMANCE_LATENCY`, linear resampling, and a 70 ms ring-buffer latency cap.

### World-Space VR Menu, Screenshots, Hotkeys & Notifications
- **World-Space Dear ImGui Menu:** Grabbable `800×600` OpenGL ES 3.0 FBO 4-tab panel (**Library**, **Game**, **Display & Room**, **Core Options**) navigable with both the **Daydream 3DoF laser pointer** (including **touchpad swipe scrolling**) and a **Bluetooth gamepad**. Launches onto a CRT test pattern with the Library menu open, and automatically rescans `/sdcard/RetroDaydream/roms/*` once storage permissions are accepted on first run.
- **PNG Screenshots:** Saved to `/sdcard/RetroDaydream/screenshots/shot_<epoch_ms>.png` via the top-right camera icon in the menu tab bar (keeps menu open), the Game tab button, or `Select + D-Pad Up`.
- **Gamepad Hotkeys:** `Start + Select` (or `L1 + R1 + Start`) Menu, `Select + D-Pad Up` Screenshot, `Select + R1` Save State, `Select + L1` Quickload, `Select + D-Pad Left / Right` Switch Save Slot (1–5).
- **Head-Locked VR Toast Notifications:** On-screen alerts for save/load/slot changes, screenshots, Daydream wand connect/disconnect, and Bluetooth ACL controller/headset connect/disconnect.

## Prerequisites

- **Headset:** Lenovo Mirage Solo (`VR-1541F`, Android 8.0 / API 26, USB Debugging enabled) + Daydream 3DoF controller + paired Bluetooth gamepad (e.g., Xbox One controller).
- **Build Machine (macOS / Linux):**
  - JDK 17 or 21
  - Android SDK (`platforms;android-26`, `platforms;android-34`, `build-tools;34.0.0`+, `platform-tools`)
  - Android NDK `25.2.9519653` & CMake `3.22.1`
  - `curl`, `unzip`, `tar`

## Quick Start: Installing a Release APK

1. Sideload the APK from [Releases](https://github.com/arnovandash/retro-daydream/releases) (or install via Opendream).
2. Copy your ROMs (and PS1/Sega CD BIOS files if needed) into `/sdcard/RetroDaydream/` (see [Device Storage Layout](#device-storage-layout-sdcardretrodaydream) below).
3. Launch **Retro Daydream** from Daydream Home and accept the storage permission prompt on first run — your ROMs will scan automatically.

## Building from Source

1. **Fetch third-party SDKs, cores, and Dear ImGui** (gitignored):
   ```bash
   ./scripts/fetch_gvr_sdk.sh
   ./scripts/fetch_libretro_cores.sh
   ./scripts/fetch_imgui.sh
   ```

2. **Point Gradle to your Android SDK** in `platform/android_gvr/local.properties`:
   ```properties
   sdk.dir=/Users/<you>/Library/Android/sdk
   ```

3. **Build the debug APK:**
   ```bash
   cd platform/android_gvr
   ./gradlew --no-daemon assembleDebug
   ```

4. **Install and launch:**
   ```bash
   adb install -r app/build/outputs/apk/debug/app-debug.apk
   adb shell am start -n com.retrodaydream.app/.RetroDaydreamActivity
   ```
   *(Optional: pass `adb install -r -g ...` if you want `adb` to pre-grant storage permissions instead of clicking through the first-run prompt.)*

## Controls

| Action | Daydream 3DoF Controller | Bluetooth Gamepad (e.g. Xbox One) |
|---|---|---|
| **Open / Close Menu** | App button | `Start + Select` (or `L1 + R1 + Start`) |
| **Navigate / Scroll Menu** | Point laser + Touchpad click / swipe up-down to scroll | D-pad / Left Stick / `A` (confirm) / `B` (back) / `LB` & `RB` (tabs) |
| **Move / Scale Menu** | Grab menu title bar + move; slide up/down = depth | — |
| **Move / Scale / Rotate TV** *(Menu open or TV Move Mode)* | Grab TV to move (slide up/down = depth, left/right = scale); grab cyan/magenta handles for Yaw/Pitch | — |
| **In-Game Controls** | Lightgun aim + trigger/reload (when Lightgun Mode is active) | D-pad / Left Stick, `A/B/X/Y`, `L1/R1/L2/R2`, `View/Select`, `Menu/Start` |
| **Gamepad Hotkeys** | — | `Select + D-Pad Up` (Screenshot), `Select + R1` (Save State), `Select + L1` (Quickload), `Select + D-Pad Left/Right` (Switch Slot 1–5) |

> **Passthrough tip:** To use **Passthrough** mode, enable *Settings → Beta features → Turn on see-through mode* in Daydream Home first.

## Device Storage Layout (`/sdcard/RetroDaydream/`)

```text
/sdcard/RetroDaydream/
├── roms/
│   ├── nes/               # .zip, .nes
│   ├── snes/              # .zip, .sfc, .smc
│   ├── genesis/           # .zip, .md, .gen, .bin
│   ├── segacd/            # .chd, .cue, .m3u
│   ├── ps1/               # .chd, .cue (+ .bin), .m3u
│   └── ps1_lightgun/      # .chd, .cue, .m3u
├── bios/                  # Console BIOS files (scph5501.bin, bios_CD_U.bin, etc.)
├── saves/                 # Auto-saved SRAM (.srm)
├── states/                # Quick save-state slots (.state1 .. .state5)
├── profiles/              # Room profiles (profile_1.cfg .. profile_4.cfg, default.cfg)
├── config/                # Core defaults (core_*.opt) & per-game overrides (game_*.opt)
├── screenshots/           # PNG captures (shot_<epoch_ms>.png)
└── environments/<name>/   # (M4) .glb + scene.json
```

## Repository Layout

```text
retro-daydream/
├── core/                  # Platform-agnostic C++ engine (AppController, renderer, CRT shader, VrMenu, LibretroHost, RoomProfile, screenshot, math)
├── platform/
│   ├── android_gvr/       # Android Gradle + CMake + GvrLayout JNI wrapper + OpenSL ES audio
│   └── desktop_sdl/       # Optional macOS SDL2/GLFW preview harness (planned)
├── scripts/               # Fetch scripts for GVR SDK v1.200, libretro arm64-v8a cores, Dear ImGui v1.91.5
├── third_party/           # Downloaded SDKs/headers (gitignored)
└── assets/                # Built-in resources
```

## Roadmap

- [x] **M0:** Mirage Solo `adb` baseline (`arm64-v8a`, Android 8.0 / API 26, Adreno 540 OpenGL ES 3.2, VrCore 1.23).
- [x] **M1:** GVR NDK Hello-World (`GvrLayout` + OpenGL ES 3.0 + 6DoF + procedural lounge / void / passthrough + curved CRT + 3DoF laser pointer).
- [x] **M2:** `libretro` Virtual TV (4 bundled cores + Sega CD, decoupled 60 Hz thread, OpenSL ES stereo, Bluetooth gamepad, world-space Dear ImGui menu, 5 save/load state slots, Core Options + per-game overrides, 3D rotation + Yaw/Pitch handles, Neon Lounge, Room Profiles `P1–P4`).
- [x] **M3:** 3DoF Daydream wand raycast lightgun (`RETRO_DEVICE_LIGHTGUN` for NES Zapper / SNES Super Scope / PS1 GunCon / Sega CD, CRT-warp-compensated curved-surface raycast, auto-GunCon/Justifier + Port 2 joypad routing), pause-on-menu, PNG screenshots, gamepad hotkeys, and head-locked VR toast notifications.
- [x] **M4 (Audio):** 6DoF TV-anchored binaural spatial audio in `OpenSlAudio` (ITD/ILD, head shadow, inverse-distance rolloff, and TVCorner-style early reflections + damped stereo tail; toggleable in **Display & Room**).
- [ ] **M4 (Environments):** Swappable `.glb` + `scene.json` environments (`cgltf`).
- [ ] **TODO:** Sort out lightgun game controls (e.g., Sega CD *Mad Dog McCree* / Justifier & Menacer start/trigger/menu-select buttons — Player 1 crosshair tracks the laser properly, but buttons aren't starting the game yet).

## License

Copyright © 2026 Arno van Wyk. Licensed under the **GNU General Public License v3.0** — see [LICENSE](LICENSE) for the full text.

- **Google VR SDK Linking Exception:** As an additional permission under GPL v3 §7, you are permitted to link this work with the Google VR NDK (`libgvr.so`) library and distribute the resulting Android APK.
- **Third-Party Components:** SDKs and `libretro` cores fetched by `scripts/` (Dear ImGui, Google VR SDK, `libretro` headers, and cores such as `snes9x`, `genesis_plus_gx`, `fceumm`, and `pcsx_rearmed`) are not included in this repository and retain their own respective licenses (note that some cores such as `snes9x` and `genesis_plus_gx` carry non-commercial restrictions).
