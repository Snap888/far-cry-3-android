# Far Cry 3 Android — Shader and pipeline cache

The native startup configures persistent graphics caches before the game starts.

## Cache layout

```text
<userdir>/
  shader_cache/
    gfx_default/
      dxvk192/   # DXVK 1.9.2b D3D9 pipeline/state cache
      mesa/      # Mesa Turnip shader cache
    gfx_low/
      dxvk192/
      mesa/
    gfx_medium/
      dxvk192/
      mesa/
    gfx_high/
      dxvk192/
      mesa/
```

The actual namespace is derived automatically from the `<RenderProfile>` section
of the user's `GamerProfile.xml` (FNV-1a fingerprint), so in-game quality and
resolution changes select a new namespace on the next launch. This does not
rewrite or otherwise modify the profile. An explicit `FC3_GFX_PRESET` override
is supported; `W64_GFX_PRESET` is accepted as a compatibility fallback. If the
profile cannot be read, the port uses `gfx_default`. The value is sanitized to
letters, digits, underscores and hyphens before it becomes a directory name.

Example development override (set before native startup):

```text
FC3_GFX_PRESET=high
```

This only selects a cache namespace. It does not change Far Cry 3's graphics
settings or generate/modify GamerProfile.xml.

## Shared data

- Lazy-JIT code cache remains in its existing `jit-cache` location.
- Game archives, PAK/resource caches and save data remain shared.
- DXVK logs remain in the user directory, not in the shader cache.
- Existing legacy DXVK cache files in the user directory are left untouched;
  the new profile namespaces warm independently.

DXVK 1.9.2b is the current FC3 backend. A DXVK 2.6.9 directory is not created
because that backend is not integrated into this branch.

## Validation

Run:

```sh
python3 tools/audit_shader_cache.py
```

The audit checks the profile input, safe path component, DXVK/Mesa isolation,
and that the JIT cache and DXVK logs are not redirected. Runtime reuse still
needs device confirmation: launch once, restart, and check DXVK's cache load
and save messages in `fc3recomp.log` / `stderr.log`.
