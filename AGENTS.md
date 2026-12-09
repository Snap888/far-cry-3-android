# Project: far-cry-3-android

Clean-room native ARM64 Android port (Lazy JIT + Self-Build AOT) of **Far Cry 3** (PC, Win32 DirectX 9, Dunia Engine 2).
x86-32 `farcry3.exe` + `FC3.dll` + `binkw32.dll` + `systemdetection.dll` → Rust/Cranelift Lazy JIT (`libacjit.a`) or local AOT bundle → `libfc3recomp.so`, portable Win32 runtime, Direct3D 9 → DXVK native 1.9.2b → Vulkan (with Mesa Turnip + custom Vulkan driver loader), XAudio2.7 + DirectSound 8 software mixer → AAudio.
No Wine/Box64/emulator.

## Source and legal boundary
- Supported build: PC DirectX 9 build (`bin/farcry3.exe`, `bin/FC3.dll`, `bin/binkw32.dll`, `bin/systemdetection.dll`, `data_win32/`).
- Never commit or publish game files, generated C (`gen/`), `work/`, `out/`, `.so`, keystores, or APKs.
- Run `python3 tools/audit_clean_tree.py` before committing.

## Layout
- `runtime/src/` — portable Win32 runtime + Far Cry 3 shims:
  - `fc2_msvcrt.c` / `fc2_msvcp80.c`: `msvcr100.dll` (219+ exports) & `msvcp100.dll` (20 exports)
  - `fc2_d3dx9.c`: `d3dx9_43.dll` (16 exports including `D3DXCreateVolumeTextureFromFileInMemoryEx`)
  - `fc3_uplay.c`: local clean-room Uplay R1 (`upc_r1_loader.dll` / `uplay_r1.dll`) save storage under `$FC3_SAVES_DIR` (`Android/media/ch.plum.fc3recomp/saves/`)
  - `fc3_win32_extra.c`: Win32 Fibers (`ConvertThreadToFiber`/`CreateFiber`/`SwitchToFiber`/`DeleteFiber`), `HeapValidate`, `OLEAUT32`, `WSOCK32`, `IPHLPAPI`, `PathCanonicalizeW`, `ToUnicodeEx`, `getnameinfo`
  - `fc3_xaudio2.c`: 32-bit XAudio2.7 COM + stereo mixer feeding `ac_dsound.c` AAudio stream
  - `ac_dsound.c`: DirectSound 8 + AAudio 48 kHz stereo output (used by Bink + XAudio2 mix hook)
  - `fc2_win32_extra.c`: Winsock2 loopback (`WSASendTo`/`WSARecvFrom`/`WSAWaitForMultipleEvents`/`WSAGetOverlappedResult`) required by Dunia `StormNetworkThread`
- `jit/` — clean-room Rust/Cranelift x86-32 → ARM64 Lazy JIT (`ACJIT004`) + AOT compiler binary
- `gfx/d3d9/` & `gfx/dxvk9/` — D3D9 guest COM bridge + DXVK 1.9.2b D3D9-only Android WSI
- `android/` — Android app (`ch.plum.fc3recomp`, EN/DE/ES/FR/IT localized launcher, Folder+ZIP+SD import, Custom Vulkan driver loader, 1-tap log export)
- `host/` — Linux x86-64 debug host (`achost`, Xvfb + Lavapipe)
- `port/RECOMP_STATUS.md` — verified host vs device status ledger

## Build
- Clean-room Lazy-JIT APK: `sh tools/build_lazy_all.sh` → `out/FarCry3-Android-<ver>-lazy.apk` + `out/SHA256SUMS.txt`
- Self-Build AOT APK (Docker): `./build.sh "/path/to/Far Cry 3"` (or ZIP)
- Device helper: `tools/device.sh install|run|shot|log|sh|stop`

## Gotchas
- Adreno 730 Qualcomm System Vulkan driver produces tiled RT / HDR bloom corruption in Dunia 2 DXVK9; `android/native/vk_driver.cpp` defaults Adreno 6xx & 7xx to bundled Mesa Turnip (`AC_VK_DRIVER=auto`) with automatic fallback to System.
- `systemdetection.dll` ships compiled with MSVC Debug `/RTCs` and pops `"Microsoft Visual C++ Debug Library"` `MessageBoxW` dialogs; `runtime/src/user32.c` returns `IDIGNORE (5)` silently for those captions.
- Far Cry 3 uses Win32 Fibers during Rook Islands (`fc3_main.dat`) loading (`fc3_win32_extra.c`) and requires working loopback `WSASendTo`/`WSARecvFrom` even for Single-Player Story.
