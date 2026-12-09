# Changelog

## v0.1.0-lazy — Initial Clean-Room Android Release (2026-12-09)

- **Clean-Room ARM64 Lazy JIT (`ACJIT004`) + Self-Build AOT (`./build.sh`):** Zero copyrighted assets or lifted code in repo/APK.
- **Full Far Cry 3 PC DX9 Runtime Support:** `MSVCR100` (219+ exports), `MSVCP100` (20 exports), `d3dx9_43.dll` (including volume textures), Win32 Fibers, Winsock2 loopback (`StormNetworkThread`), and local clean-room Uplay R1 save storage (`Android/media/ch.plum.fc3recomp/saves/`).
- **Audio:** Native 32-bit **XAudio2.7** (Dunia 2 / Wwise) + **DirectSound 8** (Bink) mixed to 48 kHz stereo AAudio.
- **Vulkan & Mobile GPU Fixes:** Auto-Turnip for Qualcomm Adreno 6xx/7xx (fixes Qualcomm System driver tiled RT / HDR bloom corruption), System default for Adreno 8xx & Mali, plus Custom Vulkan Driver import (`.zip` / `.so`).
- **Launcher:** Multilingual (EN/DE/ES/FR/IT), Folder + ZIP/ZIP64 + SD-card import, 1-tap Copy & Export Log for GitHub, default 1280×720 mobile `GamerProfile.xml` with native gamepad/touch controls.
- **Verified on Real Hardware (Tab S8 Ultra / Adreno 730):** 32–40 FPS real-time 3D gameplay (Vaas cage & Rook Islands camp escape), 57–60 FPS Bink cutscenes, working local autosave & Continue reload.
