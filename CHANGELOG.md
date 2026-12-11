## 2026-12-11 — Complete Orbit save reads synchronously

- Changed `SavegameReader::Read` to invoke its completion listener immediately after copying the requested bytes. FC3's save deserializer waits for each chunk callback; leaving it queued can stall or fail loading when the worker does not pump `OrbitClient::Update`, the same callback-lifecycle issue already fixed for campaign preview.
- Added before/after callback diagnostics including request ID and copied byte count. Save payloads and localization resources are unchanged.

## 2026-12-11 — Fix legacy save index line endings

- Fixed `saves.ini` generation in `runtime/src/fc3_uplay.c`: the section header and each `SaveNNN` entry now end with real newline characters instead of literal `\\n` text. The malformed index could prevent the classic FC3 save loader from parsing the compatibility mirror even when Orbit R2 enumeration and byte reads succeeded.
- This is a targeted metadata/index fix; save payload bytes and localization resources are unchanged.

## 2026-12-11 — FC3 legacy save discovery path

- Corrected the compatibility mirror destination for the classic FC3 save-menu scanner. Numeric Orbit R2 saves remain authoritative under `Documents/My Games/Far Cry 3/<product>/<id>.sav`; the legacy `SaveNNN.sav` files and `saves.ini` are now published under the guest `C:\\ProgramData\\Orbit\\<product>` path, which maps to `g_user_dir/ProgramData/Orbit/<product>` on Android.
- The mirror is written through a temporary file and atomic rename, and the index is regenerated from the legacy directory after save creation, enumeration, or removal.
- **Direct reader path:** The campaign-preview worker can call `GetSavegameReader` without calling `GetSavegameList`; successful direct reads now also publish the corresponding legacy `SaveNNN.sav` and regenerate `saves.ini`. This closes the path observed in the device log where enumeration never occurred.
- **Campaign preview callback completion:** The updated device log showed `GetSavegameReader` returning a valid 22,774-byte reader but leaving its listener callback queued; no subsequent `OrbitClient::Update` dispatch appeared. The reader now invokes its listener immediately on the requesting guest thread, matching the already-working immediate save-list callback path, so the campaign-preview worker can finish its read request.
- No save payload is modified and no localization strings changed.

- **Save-list display names (`runtime/src/fc3_uplay.c`):** Treat empty or zero-length `.name` metadata as missing, synthesize a deterministic `Save <id>` label, explicitly terminate UTF-16 strings, and log the returned name prefix. This prevents valid save slots from being discarded by menu code due to empty display names.

- **Load-game menu save discovery (`runtime/src/fc3_uplay.c`):** When Orbit R2 enumerates numeric `<id>.sav` files, initialize the classic Orbit compatibility mirror (`SaveNNN.sav` plus `saves.ini`) for every discovered save before delivering the list callback. This makes saves created before the compatibility index existed discoverable by front-end code that scans the legacy layout. No save payload format or user-visible strings changed.

- **Orbit Save-List / Reader Diagnostics (`runtime/src/fc3_uplay.c`):** Trace each `SavegameInfo` accessor, UTF-16 save-name prefix, reader callback queue, byte-range read (offset/requested/copied/total), and reader close. This distinguishes list parsing, campaign-preview reads, and actual load-game data reads without changing save contents or callback payloads. No user-visible strings changed.

## 2026-12-11
- Added targeted diagnostics for the lifted systemdetection.dll: mapped image/entry/export addresses, explicit AOT skip reason when its dispatch table is absent, and caller RVA on dynamic LoadLibrary/GetProcAddress probes originating inside the module, and resolution of both lifted exports.
- Added the explicit strings.h declaration for the caller-module comparison used by the diagnostics.
- No runtime behavior or user-visible strings changed.

## 2026-12-11

- **FC3 Event Poll + Orbit Callback Diagnostics (`runtime/src/thread.c`, `runtime/src/fc3_uplay.c`):** Log the mobile event-poll worker's initial event/work fields (`+0xC4` / `+0xCC`) and state, plus Orbit callback enqueue, null-listener drops, request IDs, login-details requests, and callback dispatch batches. Diagnostic-only; no save paths, callback payloads, game behavior, or localization strings changed.

## 2026-12-11

- **FC3 Worker Dispatch Diagnostics (`runtime/src/thread.c`):** Added per-thread logging of the worker object's `vtable+0x18` implementation, `vtable+0x30`, and object state at `+0x30`, including module/RVA and relative-JMP target bytes. This distinguishes the actual worker method from the event-tracing thunk at `vtable+0x34`; diagnostics only, no game behavior changes.

- Extended FC3 worker diagnostics to decode an initial relative JMP in the virtual method and dump the resolved target's code bytes, plus a longer window of the common worker helper. This is diagnostic-only; no game behavior, save paths, or localization strings changed.

# Changelog

## Unreleased — FC3 Worker Target Diagnostics (2026-12-10)

- Added 48-byte code dumps for the virtual worker method selected at vtable+0x34 and the shared FC3.dll+0x4C140 dispatcher. This captures the next layer below the common thread-entry thunk without changing execution.

## Unreleased — FC3 Virtual Thread Dispatch Diagnostics (2026-12-10)

- Extended the guarded FC3.dll thread-entry dump at RVA 0x4C3E0 to include 64 bytes of machine code, the object's vtable pointer, the virtual method at vtable+0x34, and the relative target of the following CALL.
- Logs module/RVA information for both targets so the LoadingScreen, EchoVoiceThread, and campaign-preview worker paths can be traced precisely without changing execution.

## Unreleased — FC3 Thread Context Diagnostics (2026-12-10)

- Added a guarded dump of the shared FC3.dll thread-entry bytes at RVA 0x4C3E0 and the first 64 bytes of each worker context. This distinguishes the common entry stub from its per-thread task payload without changing worker execution.

## Unreleased — Guest Thread Diagnostics (2026-12-10)

- Added guest thread entry/return diagnostics with loaded-module name, module RVA, parameter, and x86 register state. This makes early-return paths in campaign/save-preview worker threads observable without changing their execution behavior.

## Unreleased — Orbit Save Enumeration Compatibility (2026-12-10)

- Added a non-destructive compatibility mirror in the active Orbit product directory: successful saves are also exposed as `SaveNNN.sav` and indexed in `saves.ini`, while the existing numeric `<id>.sav` / `<id>.name` files remain intact.
- Removing a save also removes its legacy mirror and rebuilds the index.
- This addresses a format mismatch found during diagnostics; actual in-game Continue/Load visibility still requires device-side verification.

## v0.1.1-lazy — XAudio2.7 / DARE Audio, Echo Fix & AAudio Fallback (2026-12-09)

- **Fixed Silent / Broken In-Game Audio (`runtime/src/fc3_xaudio2.c`):**
  - **Per-Destination Send Graph & 5.1 → Stereo Downmix:** Implemented `IXAudio2Voice::SetOutputVoices`, `CreateSourceVoice`/`CreateSubmixVoice` send-list parsing, submix bus volume propagation, and per-destination `SetOutputMatrix` storage with ITU 5.1/7.1 → stereo downmix (preserving Center dialogue, LFE, and Surround channels). Previously `SetOutputMatrix` ignored `pDestVoice` and overwrote dry bus gains with low-level aux/reverb sends (`peak 0.001` near-silence) while dropping non-L/R channels.
  - **Accurate Source-Rate `SamplesPlayed` & Looping Callbacks:** Fixed `IXAudio2SourceVoice::GetState().SamplesPlayed` advancing at 48 kHz output rate instead of source sample rate (32 kHz, 1.5× cursor drift), added `loop_len` wrapping with fractional phase preservation, and wired `OnBufferStart`, `OnLoopEnd`, and `OnStreamEnd` voice callbacks required by Ubisoft DARE's infinite-looping (`loop_count = 255`, 90 ms / 11520-byte) circular streaming buffers.
  - **Clean Resampling:** Replaced nearest-neighbor `32 kHz → 48 kHz` resampling with linear interpolation and added `kHz` / `q_min..q_max` / underrun telemetry.
- **Fixed 90 ms Repeating Menu/In-Game Audio Echo (`runtime/src/fc3_xaudio2.c`, `runtime/src/loader.c`, `runtime/src/core.c`, `runtime/src/k32_core.c`, `runtime/src/k32_file.c`):**
  - **Exact `OnBufferStart` & Real-Time AAudio Pacing:** Fire `OnBufferStart` before mixing frame 0 (eliminating the 170-sample play-cursor phase offset) and drive the XAudio2 mixer via an AAudio-signaled condition variable targeting `1920` frames (40 ms, `<` half of DARE's 90 ms ring buffer) so the mixer never burst-laps DARE's circular streaming buffers.
  - **Lock-Free Audio COM, Sync & File I/O (`TM_PARALLEL_JIT=1`):** Registered lowercase `com.ixaudio2*`, `com.idirectsound*`, Win32 sync primitives (`WaitForSingleObject*`, `WaitForMultipleObjects`, `SetEvent`, `ResetEvent`, `ReleaseSemaphore`, `ReleaseMutex`), and file I/O (`ReadFile*`, `WriteFile*`, `SetFilePointer*`) as lock-free shims, and released `tm_machine_lock` around blocking `pread`/`read`/`pwrite`/`write` syscalls so SD-card / streaming reads never stall DARE's audio refill thread or XAudio2 callbacks.
- **Android 15/16 AAudio Fallback (`runtime/src/ac_dsound.c`):** Added automatic `PERFORMANCE_MODE_LOW_LATENCY` → `PERFORMANCE_MODE_NONE` fallback on open failure or >300 ms MMAP callback stall, plus a minimum 40 ms (`>= 1920`-frame) output buffer.
- **Hardware-Verified (Tab S8 Ultra / Adreno 730, Android 16):** Verified Main Menu, Bink cutscenes, and real-time 3D Rook Island gameplay (`48.0 kHz`, `0` underruns, `0` dropouts across 160 s WAV capture, `0/399` 90 ms repeat chunks vs `+0.74` before fix).

## v0.1.0-lazy — Initial Clean-Room Android Release (2026-12-09)

- **Clean-Room ARM64 Lazy JIT (`ACJIT004`) + Self-Build AOT (`./build.sh`):** Zero copyrighted assets or lifted code in repo/APK.
- **Full Far Cry 3 PC DX9 Runtime Support:** `MSVCR100` (219+ exports), `MSVCP100` (20 exports), `d3dx9_43.dll` (including volume textures), Win32 Fibers, Winsock2 loopback (`StormNetworkThread`), and local clean-room Uplay R1 save storage (`Android/media/ch.plum.fc3recomp/saves/`).
- **Audio:** Native 32-bit **XAudio2.7** (Dunia 2 / Wwise) + **DirectSound 8** (Bink) mixed to 48 kHz stereo AAudio.
- **Vulkan & Mobile GPU Fixes:** Auto-Turnip for Qualcomm Adreno 6xx/7xx (fixes Qualcomm System driver tiled RT / HDR bloom corruption), System default for Adreno 8xx & Mali, plus Custom Vulkan Driver import (`.zip` / `.so`).
- **Launcher:** Multilingual (EN/DE/ES/FR/IT), Folder + ZIP/ZIP64 + SD-card import, 1-tap Copy & Export Log for GitHub, default 1280×720 mobile `GamerProfile.xml` with native gamepad/touch controls.
- **Verified on Real Hardware (Tab S8 Ultra / Adreno 730):** 32–40 FPS real-time 3D gameplay (Vaas cage & Rook Islands camp escape), 57–60 FPS Bink cutscenes, working local autosave & Continue reload.

## 2026-12-11
- Added targeted diagnostics for Far Cry 3's mobile event handle (0x378): event set/reset operations and timed wait results now include caller address and guest thread ID. This is observational only and does not change synchronization behavior.

## 2026-12-11
- Fixed the Win32 UPLAY_USER_GetCredentials ABI used during Far Cry 3 startup: write the credentials string into the caller-provided output buffer and complete the supplied OVERLAPPED structure. The previous no-argument return-value shim left the game's output and completion result unset, preventing the startup state machine from reliably reaching Orbit save-list enumeration.
- Corrected UPLAY overlapped polling/result semantics so incomplete operations remain pending and completed operations expose their result.

## Save-menu callback delivery

- Deliver the initial Orbit `GetSavegameList` listener callback immediately after the save entries are enumerated. The previous queued delivery could remain pending until the first in-game Orbit update (often triggered by a checkpoint save), leaving the load-game menu without its save list during startup.
- Other Orbit operations retain their queued callback behavior; save file paths, IDs, and serialization are unchanged.
