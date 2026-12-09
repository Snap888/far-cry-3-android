/*
 * ac_bink.c - binkw32.dll. First boot stage: BinkOpen reports that a movie cannot be
 * opened, so the game skips its videos (intro logos, cinematics). A real decoder
 * (the game's own binkw32.dll, lifted) comes later.
 */
#include "tmrt.h"
static void shim__BinkOpen_8(void) { TM_INFO("BinkOpen(%s, %08X) -> NULL (videos not wired yet)", ARGS(0) ? ARGS(0) : "", ARG(1)); RET(0, 2); }
static void shim__BinkClose_4(void) { RET(0, 1); }
static void shim__BinkSetSoundSystem_8(void) { RET(1, 2); }
static void shim__BinkOpenDirectSound_4(void) { RET(0, 1); }
static void shim__BinkSetMemory_8(void) { RET(0, 2); }
static void shim__BinkSetSoundTrack_8(void) { RET(0, 2); }
static void shim__BinkSetVolume_12(void) { RET(0, 3); }
static void shim__BinkPause_8(void) { RET(0, 2); }
static void shim__BinkWait_4(void) { RET(0, 1); }
static void shim__BinkDoFrame_4(void) { RET(0, 1); }
static void shim__BinkNextFrame_4(void) { RET(0, 1); }
static void shim__BinkShouldSkip_4(void) { RET(0, 1); }
static void shim__BinkGetFrameBuffersInfo_8(void) { RET(0, 2); }
static void shim__BinkCopyToBuffer_28(void) { RET(0, 7); }
#define B(n, s) { "binkw32.dll", "_" #n "@" #s, shim__##n##_##s }
static const tm_shim_def bink_shims[] = {
    B(BinkOpen, 8), B(BinkClose, 4), B(BinkSetSoundSystem, 8), B(BinkOpenDirectSound, 4), B(BinkSetMemory, 8),
    B(BinkSetSoundTrack, 8), B(BinkSetVolume, 12), B(BinkPause, 8), B(BinkWait, 4), B(BinkDoFrame, 4),
    B(BinkNextFrame, 4), B(BinkShouldSkip, 4), B(BinkGetFrameBuffersInfo, 8), B(BinkCopyToBuffer, 28),
};
void ac_bink_register(void) { tm_register_shims(bink_shims, sizeof bink_shims / sizeof bink_shims[0]); }
