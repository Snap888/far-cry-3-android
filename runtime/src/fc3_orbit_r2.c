/*
 * fc3_orbit_r2.c - offline compatibility surface for Ubisoft Orbit R2.
 *
 * The game imports the R2 C++ thiscall ABI, not the older Uplay R1 C API.
 * This module deliberately disables online/launcher services while providing
 * deterministic, non-crashing results for the imported methods. Savegame
 * callbacks are left uncompleted until their exact listener ABI is verified.
 * FC3 startup/exit diagnostics are emitted by the CRT and export registry.
 * no guessed vtable calls are made.
 */
#include "tmrt.h"
#include <stdint.h>

static uint32_t g_empty_wide;

static uint32_t empty_wide(void) {
    if (!g_empty_wide) {
        g_empty_wide = tm_galloc(2);
        wr16(g_empty_wide, 0);
    }
    return g_empty_wide;
}

/* OrbitClient is allocated by the game. Its observed instance is a 4-byte
 * object; keep construction/destruction bounded to that storage. */
static void shim_OrbitClient_ctor(void) {
    uint32_t self = g_ecx;
    if (self) wr32(self, 0);
    TM_INFO("Orbit R2: OrbitClient constructed in offline mode");
    RET(self, 0);
}
static void shim_OrbitClient_dtor(void) {
    TM_INFO("Orbit R2: OrbitClient destroyed");
    RET(0, 0);
}
static void shim_OrbitClient_StartLauncher(void) {
    /* FC3.dll::RunGame branches on this BOOL: TRUE means the launcher
     * handled startup and RunGame returns without entering the game.
     * Android has no Orbit launcher, so return FALSE to continue the
     * normal in-process game initialization path. */
    TM_INFO("Orbit R2: StartLauncher unavailable; continuing game startup");
    RET(0, 4);
}
static void shim_OrbitClient_Update(void) { RET(0, 0); }
static void shim_OrbitClient_GetInstallationErrorNum(void) { RET(0, 0); }
static void shim_OrbitClient_GetInstallationErrorString(void) {
    (void)ARG(0);
    RET(empty_wide(), 1);
}
static void log_listener(const char *kind, uint32_t listener) {
    if (!listener) {
        TM_WARN("Orbit R2: %s listener is NULL", kind);
        return;
    }
    uint32_t vt = rd32(listener);
    TM_INFO("Orbit R2: %s listener=%08X vtable=%08X return=%08X",
            kind, listener, vt, rd32(g_esp));
    for (int i = 0; i < 8; i++) {
        uint32_t fn = rd32(vt + (uint32_t)i * 4);
        uint32_t module = tm_loaded_module_for_addr(fn);
        const char *module_name = module ? tm_loaded_module_name(module) : NULL;
        if (module) {
            const uint8_t *code = (const uint8_t *)G2H(fn);
            TM_INFO("Orbit R2: %s listener vtable[%d]=%08X module=%s+%08X bytes=%02X %02X %02X %02X %02X %02X %02X %02X",
                    kind, i, fn, module_name ? module_name : "?", fn - module,
                    code[0], code[1], code[2], code[3], code[4], code[5], code[6], code[7]);
        } else {
            TM_INFO("Orbit R2: %s listener vtable[%d]=%08X (not in loaded module)",
                    kind, i, fn);
        }
    }
}
static void shim_OrbitClient_GetSavegameList(void) {
    uint32_t listener = ARG(1);
    TM_INFO("Orbit R2: GetSavegameList args id=%u listener=%08X flags=%u", ARG(0), listener, ARG(2));
    log_listener("savegame-list", listener);
    RET(0, 3);
}
static void shim_OrbitClient_GetSavegameWriter(void) {
    uint32_t listener = ARG(1);
    TM_INFO("Orbit R2: GetSavegameWriter args slot=%u listener=%08X flags=%u mode=%u overwrite=%u",
            ARG(0), listener, ARG(2), ARG(3), ARG(4));
    log_listener("savegame-writer", listener);
    RET(0, 5);
}
static void shim_OrbitClient_GetSavegameReader(void) {
    uint32_t listener = ARG(1);
    TM_INFO("Orbit R2: GetSavegameReader args slot=%u listener=%08X flags=%u mode=%u",
            ARG(0), listener, ARG(2), ARG(3));
    log_listener("savegame-reader", listener);
    RET(0, 4);
}
static void shim_SavegameInfo_GetSize(void) { RET(0, 0); }
static void shim_SavegameInfo_GetSavegameId(void) { RET(0, 0); }
static void shim_SavegameInfo_GetName(void) { RET(empty_wide(), 0); }
static void shim_SavegameWriter_SetName(void) {
    char name[256];
    tm_w2u(ARG(0), name, sizeof name);
    TM_INFO("Orbit R2: SavegameWriter::SetName(%s)", name);
    RET(1, 1);
}
static void shim_SavegameWriter_Write(void) {
    uint32_t listener = ARG(1), data = ARG(2), size = ARG(3);
    TM_WARN("Orbit R2: SavegameWriter::Write writer=%08X listener=%08X data=%08X size=%u",
            g_ecx, listener, data, size);
    log_listener("savegame-write", listener);
    RET(0, 4);
}
static void shim_SavegameWriter_Close(void) { RET(1, 1); }
static void shim_SavegameReader_Read(void) {
    uint32_t listener = ARG(0), offset = ARG(1), data = ARG(2), size = ARG(3);
    TM_WARN("Orbit R2: SavegameReader::Read reader=%08X listener=%08X offset=%u data=%08X size=%u",
            g_ecx, listener, offset, data, size);
    log_listener("savegame-read", listener);
    RET(0, 5);
}
static void shim_SavegameReader_Close(void) { RET(0, 0); }

static const tm_shim_def orbit_r2_shims[] = {
    { "ubiorbitapi_r2_loader.dll", "??0OrbitClient@orbitclient@mg@@QAE@XZ", shim_OrbitClient_ctor },
    { "ubiorbitapi_r2_loader.dll", "??1OrbitClient@orbitclient@mg@@QAE@XZ", shim_OrbitClient_dtor },
    { "ubiorbitapi_r2_loader.dll", "?StartLauncher@OrbitClient@orbitclient@mg@@QAE_NIIPBD0@Z", shim_OrbitClient_StartLauncher },
    { "ubiorbitapi_r2_loader.dll", "?Update@OrbitClient@orbitclient@mg@@QAEXXZ", shim_OrbitClient_Update },
    { "ubiorbitapi_r2_loader.dll", "?GetInstallationErrorNum@OrbitClient@orbitclient@mg@@QAEIXZ", shim_OrbitClient_GetInstallationErrorNum },
    { "ubiorbitapi_r2_loader.dll", "?GetInstallationErrorString@OrbitClient@orbitclient@mg@@QAEPAGPBD@Z", shim_OrbitClient_GetInstallationErrorString },
    { "ubiorbitapi_r2_loader.dll", "?GetSavegameList@OrbitClient@orbitclient@mg@@QAEXIPAVIGetSavegameListListener@23@I@Z", shim_OrbitClient_GetSavegameList },
    { "ubiorbitapi_r2_loader.dll", "?GetSavegameWriter@OrbitClient@orbitclient@mg@@QAEXIPAVIGetSavegameWriterListener@23@II_N@Z", shim_OrbitClient_GetSavegameWriter },
    { "ubiorbitapi_r2_loader.dll", "?GetSavegameReader@OrbitClient@orbitclient@mg@@QAEXIPAVIGetSavegameReaderListener@23@II@Z", shim_OrbitClient_GetSavegameReader },
    { "ubiorbitapi_r2_loader.dll", "?GetSize@SavegameInfo@orbitclient@mg@@QAEIXZ", shim_SavegameInfo_GetSize },
    { "ubiorbitapi_r2_loader.dll", "?GetSavegameId@SavegameInfo@orbitclient@mg@@QAEIXZ", shim_SavegameInfo_GetSavegameId },
    { "ubiorbitapi_r2_loader.dll", "?GetName@SavegameInfo@orbitclient@mg@@QAEPBGXZ", shim_SavegameInfo_GetName },
    { "ubiorbitapi_r2_loader.dll", "?SetName@SavegameWriter@orbitclient@mg@@QAE_NPAG@Z", shim_SavegameWriter_SetName },
    { "ubiorbitapi_r2_loader.dll", "?Write@SavegameWriter@orbitclient@mg@@QAEXIPAVISavegameWriteListener@23@PAXI@Z", shim_SavegameWriter_Write },
    { "ubiorbitapi_r2_loader.dll", "?Close@SavegameWriter@orbitclient@mg@@QAEX_N@Z", shim_SavegameWriter_Close },
    { "ubiorbitapi_r2_loader.dll", "?Read@SavegameReader@orbitclient@mg@@QAEXIPAVISavegameReadListener@23@IPAXI@Z", shim_SavegameReader_Read },
    { "ubiorbitapi_r2_loader.dll", "?Close@SavegameReader@orbitclient@mg@@QAEXXZ", shim_SavegameReader_Close },
};

void fc3_orbit_r2_register(void) {
    tm_register_shims(orbit_r2_shims, sizeof orbit_r2_shims / sizeof orbit_r2_shims[0]);
}
