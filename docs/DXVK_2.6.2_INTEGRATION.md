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
