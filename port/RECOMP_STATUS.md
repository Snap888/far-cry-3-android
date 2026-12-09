# Far Cry 3 Android — Port & Verification Ledger

**Package:** `ch.plum.fc3recomp` · **Version:** `0.1.0` (`versionCode = 1`, Lazy JIT `ACJIT004`)
**Target Build:** Far Cry 3 PC DirectX 9 (`farcry3.exe` + `FC3.dll` + `binkw32.dll` + `systemdetection.dll`, v1.06)

---

## Verification Summary

### 1. Linux Host (`achost`, Xvfb + Lavapipe) — VERIFIED
- Clean boot of `farcry3.exe` + `FC3.dll` + `binkw32.dll` + `systemdetection.dll` with **0 missing Win32/CRT/D3DX9/Uplay imports**.
- Main menu rendered cleanly at **29.3 FPS** with 48 kHz stereo DirectSound mix (`mix peak 0.197`).

### 2. Real Android Hardware (Samsung Galaxy Tab S8 Ultra · Snapdragon 8 Gen 1 · Adreno 730 · Android 16) — VERIFIED
- **APK:** `out/FarCry3-Android-0.1.0-lazy.apk` (6.9 MB, 16-KiB ELF & `zipalign -P 16 4`, v2+v3 signed, `--v4-signing-enabled false`, `audit_clean_tree.py` PASS: 0 findings).
- **SD-Card Auto-Detection & Localized Launcher:** Auto-detected 11.7 GB PC data on external SD card (`/storage/.../Android/data/ch.plum.fc3recomp/files/FarCry3`), German UI verified (`docs/images/launcher.jpg`).
- **Auto-Turnip Vulkan Driver:** Verified `AC_VK_DRIVER=auto` automatically selects bundled **Mesa Turnip** (`Turnip Adreno (TM) 730`) on Adreno 730, resolving the tiled render-target / HDR bloom artifacts seen on the stock Qualcomm System driver.
- **Full World Load & Real-Time 3D Gameplay:**
  - Loaded 3.2 GB Rook Islands world (`fc3_main.dat`) via Win32 Fibers + loopback Winsock2.
  - Opening Bink Paraglider intro: **57–60 FPS** (`48 kHz` AAudio `mix peak 0.761`).
  - Real-time 3D **Vaas Montenegro cage scene** (`docs/images/gameplay-vaas.jpg`): **33–42 FPS**, crystal-clear 1280×720 visuals, 0 visual artifacts.
  - Real-time 3D **playable Rook Islands camp escape** (`docs/images/gameplay-camp.jpg`): **32–40 FPS**, ~1.13 GB RSS, **touch camera look & left-stick movement verified in-game**.
- **Local Uplay R1 Saves:**
  - Wrote 22.8 KB autosave (`slot_5.sav` + `slot_5.name`) to `/storage/emulated/0/Android/media/ch.plum.fc3recomp/saves/`.
  - Verified full save round-trip: **CONTINUE** enabled on Main Menu (`docs/images/main-menu.jpg`) and reloaded cleanly via `UPLAY_SAVE_Read`.
- **In-Game Audio (XAudio2.7 + DirectSound 8 → AAudio):**
  - Verified `CLSID_XAudio2` (`IXAudio2` 2.7, MasteringVoice + multiple 32 kHz PCM SourceVoices + EngineCallback) mixing **480,000 frames / 10.0s (48.0 kHz)** with live `mix peak 0.200` on Main Menu alongside Bink DirectSound 8 (`mix peak 0.761`).

---

## Implemented Subsystems

| Subsystem | Implementation | Status |
| :--- | :--- | :--- |
| x86-32 → ARM64 Execution | Clean-room Rust/Cranelift Lazy JIT (`ACJIT004`) + Self-Build AOT (`build.sh`) | Verified on hardware |
| CRT (`MSVCR100` / `MSVCP100`) | 219+ MSVCR100 exports + 20 MSVCP100 exports (`fc2_msvcrt.c`, `fc2_msvcp80.c`) | Verified (0 missing imports) |
| Graphics (D3D9 → Vulkan) | DXVK 1.9.2b D3D9 + `d3dx9_43.dll` (incl. volume textures) + safe volume lock | Verified on Adreno 730 (Turnip) |
| Vulkan Driver Loader | `libadrenotools`: Auto-Turnip (Adreno 6xx/7xx), System (Adreno 8xx/Mali), Custom `.zip`/`.so` | Verified on Adreno 730 |
| In-Game Audio | Native 32-bit XAudio2.7 COM + software mixer → AAudio (`fc3_xaudio2.c`) | Verified (48 kHz, peak 0.200) |
| Cutscene Audio | DirectSound 8 (`DirectSoundCreate` + `#1`) → AAudio (`ac_dsound.c`) | Verified (48 kHz, peak 0.761) |
| World Streaming / Fibers | Win32 Fibers (`ConvertThreadToFiber`, `CreateFiber`, `SwitchToFiber`, `DeleteFiber`) | Verified (`fc3_main.dat` load) |
| Networking (`StormNetworkThread`) | Loopback `WSASendTo`/`WSARecvFrom`/`WSAWaitForMultipleEvents`/`WSAGetOverlappedResult` | Verified |
| Local Save Storage (Uplay R1) | Clean-room `upc_r1_loader.dll` / `uplay_r1.dll` (`fc3_uplay.c`) → `Android/media/.../saves/` | Verified (save & reload) |
| Input | XInput 1.3 + `GamerProfile.xml` default `UseGamePad=1` + Touch Overlay | Verified in-game |
| Launcher & Diagnostics | EN/DE/ES/FR/IT UI, Folder/ZIP/SD import, 1-tap Copy & SAF Export Log | Verified on hardware |
