# Far Cry 3 — Native Android ARM64 Port

*Also available in [German (Deutsch)](README.de.md).*

Native **clean-room ARM64 Android** port of **Far Cry 3** (PC Win32 DirectX 9, Dunia Engine 2) — running without Wine, Box64, or a PC emulator.

x86-32 `farcry3.exe` + `FC3.dll` + `binkw32.dll` + `systemdetection.dll` execute natively on ARM64 via our clean-room Rust/Cranelift **Lazy JIT** (with persistent on-device code cache) or optional **Self-Build AOT** compilation, backed by a portable Win32 runtime (`MSVCR100` / `MSVCP100` / Win32 Fibers / Winsock2 loopback / local Uplay R1 save shim), Direct3D 9 → **DXVK 1.9.2b** → Vulkan (with bundled Mesa Turnip + custom driver import), and **XAudio2.7 + DirectSound 8 → AAudio** 48 kHz stereo audio.

> **Legal & Clean-Room Notice:** This repository and all prebuilt APKs contain **zero** copyrighted game assets, binaries, shaders, or lifted game symbols. You must supply your own legally owned PC copy of Far Cry 3 (DirectX 9 build, `bin/farcry3.exe`, `bin/FC3.dll`, `data_win32/`).

---

## Real-Hardware Verification (Samsung Galaxy Tab S8 Ultra · Adreno 730 · Android 16)

| Launcher (SD-Card Auto-Detect) | Main Menu & Uplay Local Autosave |
| :---: | :---: |
| ![Launcher](docs/images/launcher.jpg) | ![Main Menu](docs/images/main-menu.jpg) |

| Real-Time 3D — Vaas Montenegro (1280×720, Turnip) | Playable 3D Camp Escape (32–40 FPS) |
| :---: | :---: |
| ![Vaas 3D](docs/images/gameplay-vaas.jpg) | ![Playable Camp](docs/images/gameplay-camp.jpg) |

- **Hardware verified:** Samsung Galaxy Tab S8 Ultra (Snapdragon 8 Gen 1, Adreno 730, Android 16)
- **Performance (Lazy JIT, 1280×720):** **32–40 FPS** in real-time 3D gameplay (Vaas cage & Rook Islands camp escape), **57–60 FPS** in Bink intro movies, **~1.13 GB RSS**, 0 crashes
- **Vulkan Driver:** Auto-Turnip automatically selects bundled **Mesa Turnip** on Qualcomm Adreno 6xx/7xx (eliminating Qualcomm System driver tiled RT / HDR bloom artifacts) and System Vulkan on Adreno 8xx & Mali, plus **Custom Vulkan Driver** import (`.zip` Adrenotools or `.so`)
- **Audio:** Native **XAudio2.7** (Dunia 2 / Wwise in-game SFX, music, dialogue) + **DirectSound 8** (Bink cutscenes) mixed to **48 kHz stereo AAudio**
- **Controls:** Native XInput gamepad + localized touch overlay (auto-hides on physical controller; touch look + left-stick movement verified in-game)
- **Accessible Saves:** Stored in plain local files at `Android/media/ch.plum.fc3recomp/saves/` (`.nomedia` included) — survives reinstalls and easy to back up

---

## Option 1: Install Prebuilt Lazy-JIT APK (Recommended)

1. Download **`FarCry3-Android-0.1.0-lazy.apk`** from [GitHub Releases](https://github.com/zwaetschge/far-cry-3-android/releases) (verify with `SHA256SUMS.txt`).
2. Install the APK on your ARM64 Android device (Android 10 / API 29+).
3. Copy your legally owned **Far Cry 3 PC** folder (`bin/` + `data_win32/`) onto your device or SD card, or import it directly in the launcher (Folder, ZIP/ZIP64, or SD-card auto-discovery in `Android/data/ch.plum.fc3recomp/files/FarCry3/`).
4. Tap **Play**! On first launch, the Lazy JIT compiles active functions on demand and caches them on disk so subsequent launches start in seconds.

### Required Game Files (PC DirectX 9 Build)
- `bin/farcry3.exe`
- `bin/FC3.dll`
- `bin/binkw32.dll`
- `bin/systemdetection.dll`
- `data_win32/common.dat` (+ `.fat`, `fc3_main.dat/.fat`, `sound*.dat/.fat`, `worlds/`, etc.)

---

## Option 2: Self-Build AOT APK (Maximum CPU Performance)

For maximum CPU performance without JIT warm-up, you can compile an ahead-of-time (AOT) ARM64 APK locally from your own PC copy using Docker:

```bash
./build.sh "/path/to/Far Cry 3"
# or from a ZIP archive:
./build.sh "/path/to/FarCry3.zip"
```

This lifts `farcry3.exe` + `FC3.dll` + `binkw32.dll` locally inside Docker (`build/Dockerfile`), builds an ARM64 AOT bundle with Lazy-JIT fallback for any uncataloged cold code, and outputs a signed 16-KiB-aligned APK to `out/`.

### Building the Clean-Room Lazy-JIT APK Yourself

```bash
sh tools/build_lazy_all.sh
```

Requires Android SDK/NDK 27 (`ANDROID_SDK`), Rust with `aarch64-linux-android` target, CMake 3.31, Ninja, and Python 3 (all preconfigured in `build/Dockerfile` and `.github/workflows/build-lazy-apk.yml`).

---

## Settings, Drivers & Diagnostics

- **Localization:** English, German, French, Italian, and Spanish (automatic via Android system language).
- **Vulkan Drivers:** `Auto (Turnip)` (Adreno 6xx/7xx → bundled Turnip, Adreno 8xx & Mali → System), `Turnip`, `System`, or `Custom` (import any Adrenotools `.zip` or arm64 `.so` via Android file picker).
- **1-Tap Log Export:** In Settings, copy or export (`ACTION_CREATE_DOCUMENT`) the full runtime log including diagnostic header (device, GPU, active Vulkan driver, settings, JIT version) for bug reports.
- **Saves:** `Android/media/ch.plum.fc3recomp/saves/slot_*.sav` (local Uplay R1 save emulation; zero online account required).

---

## License & Credits

- Original code in this repository: see [LICENSE](LICENSE).
- Third-party components (DXVK Native, pcrecomp runtime headers, Cranelift, iced-x86, libadrenotools, Mesa Turnip): see [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).
- *Far Cry 3* and *Dunia Engine* are trademarks of Ubisoft Entertainment. This is an independent, unofficial clean-room compatibility project.
