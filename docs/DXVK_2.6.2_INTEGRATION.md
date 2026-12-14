# DXVK 2.6.2 integration track

Target branch: `DXVK_2.6.2` (created from `mod_2`).

## Pinned upstream

- Project: https://github.com/doitsujin/dxvk
- Version: `v2.6.2`
- Commit: `9d6f54a1ade20d1d27dd421024717a636f3d8c68`
- Android target: `arm64-v8a`, D3D9-only, native Vulkan WSI.
- Keep the existing Android DXVK Native `1.9.2b` path available as a rollback option.

## Integration invariants

1. Never link the 1.9.2b and 2.6.2 object sets into one process image: their DXVK symbols and global state must not collide.
2. The launcher selection must be persisted and applied before the game runtime is loaded.
3. Both backends must use the same selected Vulkan driver loader (System / bundled Turnip / Custom) and the same Android Surface lifecycle.
4. Keep per-backend configuration, logs, and pipeline cache paths separate so A/B test results cannot contaminate one another.
5. Report the selected backend and its exact upstream revision in the diagnostics header and DXVK log.
6. Keep all launcher strings synchronized across values, values-de, values-es, values-fr, values-it and values-ru.

## Build and test

The existing Build mod test APK workflow now also runs for pushes to this branch. It fetches and verifies the official DXVK 2.6.2 source alongside the existing Android-native 1.9.2b source. The current APK target still links 1.9.2b only; the second backend is not yet packaged or selectable.

The final test build must package both ARM64 runtime variants and verify their ELF dependencies, JNI exports, APK contents, signature/alignment, and startup selection. Device validation will compare startup, first frame, rendering correctness, texture formats, FPS/frame time, Vulkan driver, and crash logs between the two versions.

## Compatibility audit (upstream v2.6.2)

The upstream tag is signed and resolves to commit `9d6f54a1ade20d1d27dd421024717a636f3d8c68`. Its D3D9 entry point remains `Direct3DCreate9`, but its build system and platform layer differ from the existing Android-native 1.9.2b port:

- Upstream v2.6.2 uses Meson source manifests (`src/d3d9/meson.build`, `src/vulkan/meson.build`, `src/wsi/meson.build`), not the existing CMake source globs.
- Upstream's WSI manifest has Win32, SDL2/3 and GLFW implementations; it does not provide the Android WSI implementation used by this port. `gfx/dxvk9/android_wsi.cpp` is written against the older DXVK WSI interfaces and cannot simply be compiled against 2.6.2.
- Upstream `LibraryLoader` resolves `libvulkan.so` through `LoadLibraryA`; the current custom/Turnip injection hook in this port must be adapted to the 2.6.2 loader API.
- Therefore the current static `ac_dxvk9` target cannot be switched to upstream 2.6.2 by changing only a source path. The 2.6.2 WSI and Vulkan-loader adaptation must be implemented and built as a separate shared backend before exposing a working launcher selector. A UI-only selector would be misleading and is intentionally not shipped.

Next implementation boundary: build an isolated `libdxvk262.so` with a 2.6.2-specific Android WSI and injected Vulkan loader, then route D3D9 creation and window lifecycle to the selected backend. Keep 1.9.2b statically linked as the fallback.
