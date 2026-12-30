#!/usr/bin/env python3
"""Static contract audit for FC3 graphics-preset shader-cache isolation."""
from pathlib import Path
import sys

root = Path(__file__).resolve().parent.parent
src = (root / "android/native/jni_main.c").read_text()
checks = {
    "Cache profile accepts FC3_GFX_PRESET": 'getenv("FC3_GFX_PRESET")' in src,
    "Cache profile fingerprints GamerProfile RenderProfile": "GamerProfile.xml" in src and '<RenderProfile' in src and '</RenderProfile>' in src and "profile_%08x" in src,
    "Cache profile accepts shared W64_GFX_PRESET alias": 'getenv("W64_GFX_PRESET")' in src,
    "Cache profile has deterministic default": '"default"' in src,
    "Profile component is sanitized": "safe[n++]" in src and "gfx_%s" in src,
    "Recursive mkdir uses a real NUL terminator": "*p = '\\0';" in src,
    "Cache directories are verified as directories": "S_ISDIR(st.st_mode)" in src and "stat(buf, &st)" in src,
    "Cache setup fails safely on directory errors": "retaining driver defaults" in src,
    "DXVK 1.9.2 cache is profile-isolated": 'dxvk192",' in src and '"%s/shader_cache/gfx_%s"' in src,
    "Mesa cache is profile-isolated": 'mesa",' in src and '"MESA_SHADER_CACHE_DIR"' in src,
    "Mesa cache has bounded default size": '"MESA_SHADER_CACHE_MAX_SIZE"' in src and '"1G"' in src,
    "Mesa cache is configured before Vulkan driver load": src.find("fc3_prepare_graphics_caches(g_paths[2]);") < src.find("acLoadCustomVulkanDriver(g_paths[3]);"),
    "DXVK log remains outside shader cache": 'setenv("DXVK_LOG_PATH", g_paths[2], 1)' in src,
    "JIT cache is not redirected into shader cache": '"jit-cache"' not in src[src.find("fc3_prepare_graphics_caches"):src.find("static void *boot")],
}
failed = [name for name, ok in checks.items() if not ok]
for name, ok in checks.items():
    print(("PASS" if ok else "FAIL") + ": " + name)
if failed:
    sys.exit("Shader-cache audit failed: " + ", ".join(failed))
print(f"Shader-cache audit passed ({len(checks)} checks)")
