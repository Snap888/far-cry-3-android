/*
 * fc3_uplay.c - Clean-room Uplay R1 (upc_r1_loader.dll / uplay_r1.dll) shim for Far Cry 3.
 * All UPLAY_* exports are __cdecl on Win32 x86.
 * Local save files are persisted in $FC3_SAVES_DIR (or <user_dir>/saves) as slot_<id>.sav + .name.
 */
#define _GNU_SOURCE
#include "tmrt.h"
#include <stdio.h>
#include <errno.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <strings.h>
#include <ctype.h>
#include <dirent.h>
#include <sys/stat.h>
#include <unistd.h>
#include <pthread.h>

extern char g_user_dir[1024];

/* UPLAY_Overlapped (32-bit): { uint32_t reserved0; uint32_t isCompleted; uint32_t result; } */
static void mark_overlapped(uint32_t ov_va, uint32_t result) {
    if (!ov_va) return;
    wr32(ov_va + 0, 1u);
    wr32(ov_va + 4, 1u); /* isCompleted = 1 */
    wr32(ov_va + 8, result);
}

static void saves_root(char *out, size_t cap) {
    const char *env = getenv("FC3_SAVES_DIR");
    if (env && *env) snprintf(out, cap, "%s", env);
    else snprintf(out, cap, "%s/saves", g_user_dir[0] ? g_user_dir : "/tmp/fc3-user");
    char tmp[1024]; snprintf(tmp, sizeof tmp, "%s", out);
    for (char *p = tmp + 1; *p; p++) {
        if (*p == '/') { *p = 0; mkdir(tmp, 0755); *p = '/'; }
    }
    mkdir(tmp, 0755);
}

static void slot_path(uint32_t slot_id, const char *ext, char *out, size_t cap) {
    char root[1024]; saves_root(root, sizeof root);
    snprintf(out, cap, "%s/slot_%u.%s", root, slot_id, ext);
}

typedef struct {
    int used;
    uint32_t slot_id;
    uint32_t mode; /* 0 = read, 1 = write */
    FILE *fp;
} fc3_save_handle;

#define MAX_SAVE_HANDLES 32
static fc3_save_handle g_saves[MAX_SAVE_HANDLES];
static pthread_mutex_t g_uplay_mu = PTHREAD_MUTEX_INITIALIZER;
static uint32_t g_uplay_name_va = 0;
static uint32_t g_uplay_acct_va = 0;
static uint32_t g_uplay_last_err = 0;

static void shim_UPLAY_Start(void) {
    uint32_t app_id = ARG(0), flags = ARG(1);
    TM_INFO("UPLAY_Start(appId=%u, flags=0x%x) -> 0 (OK)", app_id, flags);
    RETC(0); /* UPLAY_START_OK = 0 */
}

static void shim_UPLAY_Init(void) {
    TM_INFO("UPLAY_Init() -> 1 (OK)");
    RETC(1); /* BOOL TRUE */
}

static void shim_UPLAY_Startup(void) {
    TM_INFO("UPLAY_Startup -> 0 (OK)");
    RETC(0);
}

static void shim_UPLAY_Quit(void) {
    TM_INFO("UPLAY_Quit()");
    RETC(1);
}

static void shim_UPLAY_Update(void) {
    RETC(1);
}

static void shim_UPLAY_GetNextEvent(void) {
    /* Return 0 (no pending Uplay events) */
    RETC(0);
}

static void shim_UPLAY_GetLastError(void) {
    uint32_t out_str = ARG(0);
    if (out_str) {
        static uint32_t empty_va = 0;
        if (!empty_va) empty_va = tm_gstrdup("");
        wr32(out_str, empty_va);
    }
    RETC(g_uplay_last_err);
}

static void shim_UPLAY_HasOverlappedOperationCompleted(void) {
    uint32_t ov = ARG(0);
    uint32_t completed = ov ? (rd32(ov + 4) ? 1u : 0u) : 1u;
    TM_TRACE("UPLAY_HasOverlappedOperationCompleted(ov=%08X) -> %u", ov, completed);
    RETC(completed);
}

static void shim_UPLAY_GetOverlappedOperationResult(void) {
    uint32_t ov = ARG(0), out_res = ARG(1);
    if (!ov || !rd32(ov + 4)) {
        TM_TRACE("UPLAY_GetOverlappedOperationResult(ov=%08X) -> pending", ov);
        RETC(0);
    }
    uint32_t res = rd32(ov + 8);
    if (out_res) wr32(out_res, res);
    TM_INFO("UPLAY_GetOverlappedOperationResult(ov=%08X) -> %u", ov, res);
    RETC(1);
}

static void shim_UPLAY_USER_GetNameUtf8(void) {
    if (!g_uplay_name_va) g_uplay_name_va = tm_gstrdup("Player");
    RETC(g_uplay_name_va);
}

static void shim_UPLAY_USER_GetAccountIdUtf8(void) {
    if (!g_uplay_acct_va) g_uplay_acct_va = tm_gstrdup("00000000-0000-4000-8000-000000000001");
    RETC(g_uplay_acct_va);
}

static void shim_UPLAY_ACH_EarnAchievement(void) {
    mark_overlapped(ARG(1), 0);
    RETC(1);
}

static void shim_UPLAY_PRODUCT_GetProductList(void) {
    /* Keep the current ABI/result unchanged until the game's product-list
     * structure is confirmed. This trace tells us whether FC3 reaches this
     * legacy UPLAY path before it requests Orbit save enumeration. */
    uint32_t ov = ARG(0), out_list = ARG(1), flags = ARG(2);
    TM_INFO("uplay: UPLAY_PRODUCT_GetProductList ENTER ov=%08X out=%08X flags=%08X",
            ov, out_list, flags);
    if (out_list) {
        uint32_t list_va = tm_galloc(8);
        wr32(list_va + 0, 0);
        wr32(list_va + 4, 0);
        wr32(out_list, list_va);
        TM_INFO("uplay: UPLAY_PRODUCT_GetProductList -> count=0 list=%08X", list_va);
    } else {
        TM_WARN("uplay: UPLAY_PRODUCT_GetProductList called with NULL outList");
    }
    mark_overlapped(ov, 0);
    TM_INFO("uplay: UPLAY_PRODUCT_GetProductList COMPLETE ov=%08X", ov);
    RETC(1);
}

static void shim_UPLAY_PRODUCT_ReleaseProductList(void) {
    uint32_t list_va = ARG(0);
    if (list_va) tm_gfree(list_va);
    RETC(1);
}

static void shim_UPLAY_WIN_ReleaseRewardList(void) {
    uint32_t list_va = ARG(0);
    if (list_va) tm_gfree(list_va);
    RETC(1);
}

/* UPLAY_SAVE_GetSavegames(outListPtr*, overlapped*) */
static void shim_UPLAY_SAVE_GetSavegames(void) {
    uint32_t out_list_ptr = ARG(0), ov = ARG(1);
    char root[1024]; saves_root(root, sizeof root);
    TM_INFO("uplay: UPLAY_SAVE_GetSavegames ENTER out=%08X ov=%08X root=%s",
            out_list_ptr, ov, root);

    uint32_t ids[64];
    uint32_t sizes[64];
    char names[64][128];
    uint32_t count = 0;

    DIR *d = opendir(root);
    if (d) {
        struct dirent *de;
        while ((de = readdir(d)) && count < 64) {
            unsigned sid = 0;
            TM_TRACE("uplay: save directory entry '%s'", de->d_name);
            if (sscanf(de->d_name, "slot_%u.sav", &sid) == 1) {
                char p[1200]; snprintf(p, sizeof p, "%s/%s", root, de->d_name);
                struct stat st;
                if (stat(p, &st) == 0 && st.st_size > 0) {
                    ids[count] = (uint32_t)sid;
                    sizes[count] = (uint32_t)st.st_size;
                    snprintf(names[count], sizeof names[count], "Save %u", sid);
                    char np[1200]; slot_path((uint32_t)sid, "name", np, sizeof np);
                    FILE *nf = fopen(np, "rb");
                    if (nf) {
                        size_t nr = fread(names[count], 1, sizeof names[count] - 1, nf);
                        names[count][nr] = 0;
                        while (nr > 0 && (names[count][nr-1] == '\n' || names[count][nr-1] == '\r'))
                            names[count][--nr] = 0;
                        fclose(nf);
                    }
                    count++;
                }
            }
        }
        closedir(d);
    }

    if (out_list_ptr) {
        uint32_t list_va = tm_galloc(8);
        wr32(list_va + 0, count);
        if (count > 0) {
            uint32_t arr_va = tm_galloc(count * 4);
            for (uint32_t i = 0; i < count; i++) {
                /* struct UPLAY_SAVE_Game (32-bit): { uint32_t id; const char *nameUtf8; uint32_t size; } */
                uint32_t g_va = tm_galloc(12);
                wr32(g_va + 0, ids[i]);
                wr32(g_va + 4, tm_gstrdup(names[i]));
                wr32(g_va + 8, sizes[i]);
                wr32(arr_va + i * 4, g_va);
            }
            wr32(list_va + 4, arr_va);
        } else {
            wr32(list_va + 4, 0);
        }
        wr32(out_list_ptr, list_va);
    }
    TM_INFO("uplay: UPLAY_SAVE_GetSavegames COMPLETE -> %u save(s), root=%s", count, root);
    mark_overlapped(ov, 0);
    RETC(1);
}

static void shim_UPLAY_SAVE_ReleaseGameList(void) {
    uint32_t list_va = ARG(0);
    if (list_va) {
        uint32_t count = rd32(list_va + 0);
        uint32_t arr_va = rd32(list_va + 4);
        if (arr_va && count <= 256) {
            for (uint32_t i = 0; i < count; i++) {
                uint32_t g_va = rd32(arr_va + i * 4);
                if (g_va) {
                    uint32_t nm = rd32(g_va + 4);
                    if (nm) tm_gfree(nm);
                    tm_gfree(g_va);
                }
            }
            tm_gfree(arr_va);
        }
        tm_gfree(list_va);
    }
    RETC(1);
}

/* UPLAY_SAVE_Open(slotId, mode, outHandle*, overlapped*) */
static void shim_UPLAY_SAVE_Open(void) {
    uint32_t slot_id = ARG(0), mode = ARG(1), out_h = ARG(2), ov = ARG(3);
    char p[1200]; slot_path(slot_id, "sav", p, sizeof p);
    FILE *fp = fopen(p, mode == 0 ? "rb" : "wb");
    if (!fp) {
        TM_WARN("UPLAY_SAVE_Open(slot=%u, mode=%u): fopen(%s) failed", slot_id, mode, p);
        if (out_h) wr32(out_h, 0);
        mark_overlapped(ov, 2 /* UPLAY_OVERLAPPED_RESULT_Failed / NotFound */);
        RETC(1);
    }
    uint32_t handle = 0;
    pthread_mutex_lock(&g_uplay_mu);
    for (int i = 1; i < MAX_SAVE_HANDLES; i++) {
        if (!g_saves[i].used) {
            g_saves[i].used = 1;
            g_saves[i].slot_id = slot_id;
            g_saves[i].mode = mode;
            g_saves[i].fp = fp;
            handle = (uint32_t)i;
            break;
        }
    }
    pthread_mutex_unlock(&g_uplay_mu);
    if (!handle) {
        fclose(fp);
        if (out_h) wr32(out_h, 0);
        mark_overlapped(ov, 2);
        RETC(0);
    }
    if (out_h) wr32(out_h, handle);
    TM_INFO("UPLAY_SAVE_Open(slot=%u, mode=%u) -> handle=%u", slot_id, mode, handle);
    mark_overlapped(ov, 0);
    RETC(1);
}

/* UPLAY_SAVE_Close(handle) */
static void shim_UPLAY_SAVE_Close(void) {
    uint32_t h = ARG(0);
    pthread_mutex_lock(&g_uplay_mu);
    if (h >= 1 && h < MAX_SAVE_HANDLES && g_saves[h].used) {
        if (g_saves[h].fp) fclose(g_saves[h].fp);
        g_saves[h].used = 0;
        g_saves[h].fp = NULL;
    }
    pthread_mutex_unlock(&g_uplay_mu);
    RETC(1);
}

/* UPLAY_SAVE_SetName(handle, nameUtf8) */
static void shim_UPLAY_SAVE_SetName(void) {
    uint32_t h = ARG(0);
    const char *name = ARGS(1);
    pthread_mutex_lock(&g_uplay_mu);
    if (h >= 1 && h < MAX_SAVE_HANDLES && g_saves[h].used && name) {
        char np[1200]; slot_path(g_saves[h].slot_id, "name", np, sizeof np);
        FILE *nf = fopen(np, "wb");
        if (nf) { fwrite(name, 1, strlen(name), nf); fclose(nf); }
    }
    pthread_mutex_unlock(&g_uplay_mu);
    RETC(1);
}

/* UPLAY_SAVE_Write(handle, numBytes, bufPtrPtr, overlapped) — bufPtrPtr is void**! */
static void shim_UPLAY_SAVE_Write(void) {
    uint32_t h = ARG(0), nbytes = ARG(1), buf_pp = ARG(2), ov = ARG(3);
    uint32_t buf_va = buf_pp ? rd32(buf_pp) : 0;
    uint32_t res = 2;
    pthread_mutex_lock(&g_uplay_mu);
    if (h >= 1 && h < MAX_SAVE_HANDLES && g_saves[h].used && g_saves[h].fp && buf_va) {
        size_t nw = fwrite(G2H(buf_va), 1, nbytes, g_saves[h].fp);
        fflush(g_saves[h].fp);
        if (nw == nbytes) res = 0;
        TM_INFO("UPLAY_SAVE_Write(h=%u, slot=%u, bytes=%u) -> %s",
                h, g_saves[h].slot_id, nbytes, res == 0 ? "OK" : "ERR");
    }
    pthread_mutex_unlock(&g_uplay_mu);
    mark_overlapped(ov, res);
    RETC(1);
}

/* UPLAY_SAVE_Read(handle, numBytes, offset, outBufPtrPtr, outBytesRead, overlapped) — outBufPtrPtr is void**! */
static void shim_UPLAY_SAVE_Read(void) {
    uint32_t h = ARG(0), nbytes = ARG(1), off = ARG(2), buf_pp = ARG(3), out_n = ARG(4), ov = ARG(5);
    uint32_t buf_va = buf_pp ? rd32(buf_pp) : 0;
    uint32_t res = 2;
    uint32_t nread = 0;
    pthread_mutex_lock(&g_uplay_mu);
    if (h >= 1 && h < MAX_SAVE_HANDLES && g_saves[h].used && g_saves[h].fp && buf_va) {
        fseek(g_saves[h].fp, (long)off, SEEK_SET);
        nread = (uint32_t)fread(G2H(buf_va), 1, nbytes, g_saves[h].fp);
        res = 0;
        TM_INFO("UPLAY_SAVE_Read(h=%u, slot=%u, req=%u, off=%u) -> read=%u",
                h, g_saves[h].slot_id, nbytes, off, nread);
    }
    pthread_mutex_unlock(&g_uplay_mu);
    if (out_n) wr32(out_n, nread);
    mark_overlapped(ov, res);
    RETC(1);
}

/* UPLAY_SAVE_Remove(slotId, overlapped) */
static void shim_UPLAY_SAVE_Remove(void) {
    uint32_t slot_id = ARG(0), ov = ARG(1);
    char p[1200], np[1200];
    slot_path(slot_id, "sav", p, sizeof p);
    slot_path(slot_id, "name", np, sizeof np);
    unlink(p);
    unlink(np);
    TM_INFO("UPLAY_SAVE_Remove(slot=%u)", slot_id);
    mark_overlapped(ov, 0);
    RETC(1);
}

static void shim_UPLAY_OVERLAY_Show(void) { mark_overlapped(ARG(1), 0); RETC(1); }
static void shim_UPLAY_PARTY_Noop(void) { RETC(0); }

static void shim_UPLAY_ACH_GetAchievements(void) {
    /* UPLAY_ACH_GetAchievements(filter, acctId, outList*, overlapped*) */
    uint32_t out_list = ARG(2), ov = ARG(3);
    if (out_list) {
        uint32_t list_va = tm_galloc(8);
        wr32(list_va + 0, 0);
        wr32(list_va + 4, 0);
        wr32(out_list, list_va);
    }
    mark_overlapped(ov, 0);
    RETC(1);
}
static void shim_UPLAY_USER_GetCredentials(void) {
    /*
     * FC3.dll passes a writable char buffer (not char**) and an
     * UPLAY_Overlapped structure. The game later treats [this+0x70]
     * as an inline NUL-terminated UTF-8 string.
     */
    uint32_t out_credentials = ARG(0), ov = ARG(1);
    static const char credentials[] = "offline_player";
    if (out_credentials)
        memcpy(G2H(out_credentials), credentials, sizeof credentials);
    mark_overlapped(ov, 0);
    TM_INFO("UPLAY_USER_GetCredentials(out=%08X, ov=%08X) -> '%s' (complete)",
            out_credentials, ov, credentials);
    RETC(1);
}
static void shim_UPLAY_USER_GetCdKeys(void) {
    /* UPLAY_USER_GetCdKeys(outList*, overlapped*) */
    uint32_t out_list = ARG(0), ov = ARG(1);
    if (out_list) {
        uint32_t list_va = tm_galloc(8);
        wr32(list_va + 0, 0);
        wr32(list_va + 4, 0);
        wr32(out_list, list_va);
    }
    mark_overlapped(ov, 0);
    RETC(1);
}
static void shim_UPLAY_AVATAR_GetAvatarIdForCurrentUser(void) { RETC(0); }
static void shim_UPLAY_AVATAR_GetBitmap(void) {
    /* UPLAY_AVATAR_GetBitmap(avatarId, size, outRgba*, overlapped*) */
    if (ARG(2)) wr32(ARG(2), 0);
    mark_overlapped(ARG(3), 2 /* Failed/NotFound */);
    RETC(1);
}
static void shim_UPLAY_Release(void) {
    uint32_t ptr = ARG(0);
    if (ptr) tm_gfree(ptr);
    RETC(1);
}
static void shim_UPLAY_USER_IsConnected(void) {
    static int logged = 0;
    if (!logged) { logged = 1; TM_INFO("UPLAY_USER_IsConnected() -> 1 (local session)"); }
    RETC(1);
}
static void shim_UPLAY_USER_IsInOfflineMode(void) { RETC(1); }
static void shim_UPLAY_PARTY_Init(void) { RETC(1); }
static void shim_UPLAY_PARTY_IsPartyLeader(void) { RETC(1); }
static void shim_UPLAY_PARTY_SetUserData(void) { RETC(1); }
static void shim_UPLAY_PARTY_GetFullMemberList(void) {
    uint32_t out_list = ARG(0);
    if (out_list) {
        uint32_t list_va = tm_galloc(8);
        wr32(list_va + 0, 0);
        wr32(list_va + 4, 0);
        wr32(out_list, list_va);
    }
    RETC(1);
}
static void shim_UPLAY_FRIENDS_Init(void) { RETC(1); }
static void shim_UPLAY_FRIENDS_GetFriendList(void) {
    /* UPLAY_FRIENDS_GetFriendList(filter, outList*) */
    uint32_t out_list = ARG(1);
    if (out_list) {
        uint32_t list_va = tm_galloc(8);
        wr32(list_va + 0, 0);
        wr32(list_va + 4, 0);
        wr32(out_list, list_va);
    }
    RETC(1);
}
static void shim_UPLAY_SetGameSession(void) { RETC(1); }
static void shim_UPLAY_ClearGameSession(void) { RETC(1); }

#define U(n) { "upc_r1_loader.dll", #n, shim_##n }, { "uplay_r1.dll", #n, shim_##n }, { "uplay_r1_loader.dll", #n, shim_##n }
static const tm_shim_def fc3_uplay_shims[] = {
    U(UPLAY_Init),
    U(UPLAY_Start),
    U(UPLAY_Startup),
    U(UPLAY_Quit),
    U(UPLAY_Update),
    U(UPLAY_GetNextEvent),
    U(UPLAY_GetLastError),
    U(UPLAY_HasOverlappedOperationCompleted),
    U(UPLAY_GetOverlappedOperationResult),
    U(UPLAY_Release),
    U(UPLAY_SetGameSession),
    U(UPLAY_ClearGameSession),
    U(UPLAY_USER_GetNameUtf8),
    { "upc_r1_loader.dll",   "UPLAY_USER_GetUsernameUtf8", shim_UPLAY_USER_GetNameUtf8 },
    { "uplay_r1.dll",        "UPLAY_USER_GetUsernameUtf8", shim_UPLAY_USER_GetNameUtf8 },
    { "uplay_r1_loader.dll", "UPLAY_USER_GetUsernameUtf8", shim_UPLAY_USER_GetNameUtf8 },
    U(UPLAY_USER_GetAccountIdUtf8),
    U(UPLAY_USER_GetCredentials),
    U(UPLAY_USER_GetCdKeys),
    U(UPLAY_USER_IsConnected),
    U(UPLAY_USER_IsInOfflineMode),
    U(UPLAY_ACH_GetAchievements),
    U(UPLAY_ACH_EarnAchievement),
    U(UPLAY_AVATAR_GetAvatarIdForCurrentUser),
    U(UPLAY_AVATAR_GetBitmap),
    U(UPLAY_FRIENDS_Init),
    U(UPLAY_FRIENDS_GetFriendList),
    U(UPLAY_PARTY_Init),
    U(UPLAY_PARTY_IsPartyLeader),
    U(UPLAY_PARTY_SetUserData),
    U(UPLAY_PARTY_GetFullMemberList),
    U(UPLAY_PRODUCT_GetProductList),
    U(UPLAY_PRODUCT_ReleaseProductList),
    U(UPLAY_WIN_ReleaseRewardList),
    U(UPLAY_SAVE_GetSavegames),
    U(UPLAY_SAVE_ReleaseGameList),
    U(UPLAY_SAVE_Open),
    U(UPLAY_SAVE_Close),
    U(UPLAY_SAVE_SetName),
    U(UPLAY_SAVE_Write),
    U(UPLAY_SAVE_Read),
    U(UPLAY_SAVE_Remove),
    U(UPLAY_OVERLAY_Show),
    { "upc_r1_loader.dll",   "UPLAY_PARTY_InvitePartyToGame", shim_UPLAY_PARTY_Noop },
    { "uplay_r1.dll",        "UPLAY_PARTY_InvitePartyToGame", shim_UPLAY_PARTY_Noop },
    { "uplay_r1_loader.dll", "UPLAY_PARTY_InvitePartyToGame", shim_UPLAY_PARTY_Noop },
    { "upc_r1_loader.dll",   "UPLAY_PARTY_SetGuest",          shim_UPLAY_PARTY_Noop },
    { "uplay_r1.dll",        "UPLAY_PARTY_SetGuest",          shim_UPLAY_PARTY_Noop },
    { "uplay_r1_loader.dll", "UPLAY_PARTY_SetGuest",          shim_UPLAY_PARTY_Noop },
};
#undef U

/* ------------------------------------------------ ubiorbitapi_r2_loader.dll (Orbit R2) */
typedef struct {
    int used;
    uint32_t listener;
    int nargs;
    uint32_t args[5];
} fc3_orbit_cb;

#define ORBIT_MAX_CBS  128
#define ORBIT_MAX_RW   32
#define ORBIT_MAX_INFO 64
#define ORBIT_H_READER 0x6F010000u
#define ORBIT_H_WRITER 0x6F020000u
#define ORBIT_H_INFO   0x6F030000u

static fc3_orbit_cb g_orbit_cbs[ORBIT_MAX_CBS];
static uint32_t g_orbit_next_req_id = 1;
static uint32_t g_orbit_impl;
static pthread_mutex_t g_orbit_mu = PTHREAD_MUTEX_INITIALIZER;

static void orbit_queue_cb(uint32_t listener, int nargs, uint32_t a0, uint32_t a1, uint32_t a2, uint32_t a3, uint32_t a4) {
    if (!listener) {
        TM_WARN("orbit: callback enqueue skipped (NULL listener) nargs=%d args=%08X,%08X,%08X,%08X,%08X",
                nargs, a0, a1, a2, a3, a4);
        return;
    }
    pthread_mutex_lock(&g_orbit_mu);
    for (int i = 0; i < ORBIT_MAX_CBS; i++) {
        if (!g_orbit_cbs[i].used) {
            g_orbit_cbs[i].used = 1;
            g_orbit_cbs[i].listener = listener;
            g_orbit_cbs[i].nargs = nargs;
            g_orbit_cbs[i].args[0] = a0; g_orbit_cbs[i].args[1] = a1; g_orbit_cbs[i].args[2] = a2;
            g_orbit_cbs[i].args[3] = a3; g_orbit_cbs[i].args[4] = a4;
            pthread_mutex_unlock(&g_orbit_mu);
            TM_INFO("orbit: callback ENQUEUE slot=%d listener=%08X nargs=%d args=%08X,%08X,%08X,%08X,%08X",
                    i, listener, nargs, a0, a1, a2, a3, a4);
            return;
        }
    }
    pthread_mutex_unlock(&g_orbit_mu);
    TM_WARN("orbit: callback queue full listener=%08X nargs=%d", listener, nargs);
}

static void orbit_invoke_listener(uint32_t listener, int nargs, const uint32_t *a) {
    /*
     * Orbit listeners are C++ interfaces: their vtable methods use __thiscall.
     * tm_call_guest() is a plain cdecl/stdcall-style guest call and does not
     * establish ECX as the listener object. Setting g_ecx around that call is
     * not sufficient because the guest-call trampoline owns/restores its CPU
     * register context. Use the dedicated thiscall entry point instead.
     */
    uint32_t vt = listener ? rd32(listener) : 0;
    uint32_t fn = vt ? rd32(vt) : 0;
    TM_INFO("orbit: dispatch listener=%08X vtable=%08X method0=%08X nargs=%d request=%08X",
            listener, vt, fn, nargs, nargs > 0 ? a[0] : 0);
    if (vt) {
        TM_TRACE("orbit: listener vtable slots %08X %08X %08X %08X",
                 rd32(vt), rd32(vt + 4), rd32(vt + 8), rd32(vt + 12));
    }
    if (!fn) {
        TM_WARN("orbit: cannot dispatch listener callback (listener=%08X vtable=%08X)", listener, vt);
        return;
    }
    switch (nargs) {
    case 1: tm_call_guest_this(fn, listener, 1, a[0]); break;
    case 2: tm_call_guest_this(fn, listener, 2, a[0], a[1]); break;
    case 3: tm_call_guest_this(fn, listener, 3, a[0], a[1], a[2]); break;
    case 4: tm_call_guest_this(fn, listener, 4, a[0], a[1], a[2], a[3]); break;
    case 5: tm_call_guest_this(fn, listener, 5, a[0], a[1], a[2], a[3], a[4]); break;
    default: tm_call_guest_this(fn, listener, 0); break;
    }
}

static void orbit_mkdir_p(const char *path) {
    char tmp[1060];
    snprintf(tmp, sizeof tmp, "%s", path);
    for (char *p = tmp + 1; *p; p++) {
        if (*p == '/') { *p = 0; mkdir(tmp, 0755); *p = '/'; }
    }
    mkdir(tmp, 0755);
}

/* Orbit R2 normally receives a numeric product id, but the PC release can
 * override the on-disk save namespace through bin/orbit_api.ini:
 *   [Orbit]
 *   GameId = save_farcry3
 * The Android shim used to ignore this setting and always wrote /orbit/<prod>.
 * That made saves invisible to builds expecting the configured GameId folder.
 */
/* Orbit's legacy INI GameId is numeric. A non-numeric value such as
 * "save_farcry3" deliberately converts to product id 0; it is NOT a folder
 * name. This matches the PC Orbit workaround and the game's own API calls.
 */
/* FC3.dll passes the authoritative numeric product id (46). Do not
 * reinterpret orbit_api.ini GameId strings or remap saves to product 0. */
static void orbit_config_product_id(uint32_t prod, char *out, size_t cap) {
    snprintf(out, cap, "%u", prod);
}

/* One-time, non-destructive migration from the old numeric directory. */
static void orbit_migrate_legacy(uint32_t prod, const char *base, const char *target, const char *game_id) {
    char legacy[1200];
    snprintf(legacy, sizeof legacy, "%s/%u", base, prod);
    if (!strcmp(legacy, target) || !strcmp(game_id, "")) return;
    DIR *d = opendir(legacy);
    if (!d) return;
    struct dirent *de;
    unsigned copied = 0;
    while ((de = readdir(d)) != NULL) {
        size_t n = strlen(de->d_name);
        if (n < 5 || (strcmp(de->d_name + n - 4, ".sav") && strcmp(de->d_name + n - 5, ".name"))) continue;
        char src[1400], dst[1400];
        snprintf(src, sizeof src, "%s/%s", legacy, de->d_name);
        snprintf(dst, sizeof dst, "%s/%s", target, de->d_name);
        struct stat st;
        if (stat(dst, &st) == 0) continue;
        FILE *in = fopen(src, "rb");
        if (!in) continue;
        FILE *outf = fopen(dst, "wb");
        if (!outf) { fclose(in); continue; }
        char buf[16384]; size_t nr;
        int ok = 1;
        while ((nr = fread(buf, 1, sizeof buf, in)) > 0) {
            if (fwrite(buf, 1, nr, outf) != nr) { ok = 0; break; }
        }
        if (ferror(in)) ok = 0;
        fflush(outf);
        fclose(in); fclose(outf);
        if (ok) copied++;
        else unlink(dst);
    }
    closedir(d);
    if (copied) TM_INFO("orbit: migrated %u legacy save file(s) from %s to %s", copied, legacy, target);
}

static void orbit_saves_dir(uint32_t prod, char *out, size_t cap) {
    char base[1024];
    const char *env_dir = getenv("FC3_SAVES_DIR");
    if (env_dir && *env_dir) {
        snprintf(base, sizeof base, "%s", env_dir);
    } else {
        /* g_user_dir is the app-private .../files/user directory. */
        snprintf(base, sizeof base,
                 "%s/Users/Player/Documents/My Games/Far Cry 3",
                 g_user_dir[0] ? g_user_dir : "/tmp/fc3-user");
    }
    snprintf(out, cap, "%s/%u", base, prod);
    orbit_mkdir_p(out);
    TM_INFO("orbit: saves directory prod=%u path=%s", prod, out);
}

static void orbit_save_path(uint32_t prod, uint32_t id, const char *ext, char *out, size_t cap) {
    char dir[1060];
    orbit_saves_dir(prod, dir, sizeof dir);
    snprintf(out, cap, "%s/%u.%s", dir, id, ext);
}

/*
 * The game has two distinct save paths:
 *   - Orbit R2 API data: Documents/My Games/Far Cry 3/<product>/<id>.sav
 *   - FC3's legacy game-side scanner: ProgramData/Orbit/<product>/SaveNNN.sav
 *
 * k32_file.c maps guest C:\\ProgramData to g_user_dir/ProgramData. Keep the
 * R2 files authoritative, but mirror them into the exact legacy guest path
 * used by FC3's classic save-menu scanner. Writing the mirror beside the R2
 * files (as older code did) does not make it visible at C:\\ProgramData.
 */
static void orbit_sync_legacy_layout(uint32_t prod, uint32_t changed_id, int remove_save) {
    char src[1200], dir[1060], dst[1200], index_path[1200], tmp_path[1200];
    orbit_save_path(prod, changed_id, "sav", src, sizeof src);
    snprintf(dir, sizeof dir, "%s/ProgramData/Orbit/%u",
             g_user_dir[0] ? g_user_dir : "/tmp/fc3-user", prod);
    orbit_mkdir_p(dir);
    snprintf(dst, sizeof dst, "%s/Save%03u.sav", dir, changed_id);

    if (remove_save) {
        unlink(dst);
    } else {
        FILE *in = fopen(src, "rb");
        if (in) {
            char tmp_save[1240];
            snprintf(tmp_save, sizeof tmp_save, "%s.tmp", dst);
            FILE *out = fopen(tmp_save, "wb");
            if (out) {
                char buf[16384];
                size_t nr;
                int ok = 1;
                while ((nr = fread(buf, 1, sizeof buf, in)) > 0) {
                    if (fwrite(buf, 1, nr, out) != nr) { ok = 0; break; }
                }
                if (ferror(in) || fflush(out) != 0 || fsync(fileno(out)) != 0) ok = 0;
                if (fclose(out) != 0) ok = 0;
                if (ok && rename(tmp_save, dst) != 0) ok = 0;
                if (!ok) {
                    TM_WARN("orbit: legacy save mirror failed id=%u path=%s errno=%d",
                            changed_id, dst, errno);
                    unlink(tmp_save);
                }
            } else {
                TM_WARN("orbit: legacy save mirror open failed path=%s errno=%d", tmp_save, errno);
            }
            fclose(in);
        } else {
            TM_WARN("orbit: legacy save source missing id=%u path=%s errno=%d",
                    changed_id, src, errno);
        }
    }

    snprintf(index_path, sizeof index_path, "%s/saves.ini", dir);
    snprintf(tmp_path, sizeof tmp_path, "%s/saves.ini.tmp", dir);
    FILE *idx = fopen(tmp_path, "wb");
    if (!idx) {
        TM_WARN("orbit: legacy saves index open failed path=%s errno=%d", tmp_path, errno);
        return;
    }
    fprintf(idx, "[Saves]\n");
    DIR *d = opendir(dir);
    if (d) {
        struct dirent *de;
        while ((de = readdir(d)) != NULL) {
            unsigned id = 0;
            char extra = 0;
            if (sscanf(de->d_name, "Save%3u.sav%c", &id, &extra) != 1) continue;
            char p[1200];
            snprintf(p, sizeof p, "%s/%s", dir, de->d_name);
            struct stat st;
            if (stat(p, &st) != 0 || !S_ISREG(st.st_mode)) continue;
            uint64_t filetime = ((uint64_t)st.st_mtime + 11644473600ULL) * 10000000ULL;
#if defined(__ANDROID__) || defined(__linux__)
            filetime += (uint64_t)st.st_mtim.tv_nsec / 100ULL;
#endif
            fprintf(idx, "Save%03u=%llu\n", id, (unsigned long long)filetime);
        }
        closedir(d);
    }
    int ok = fflush(idx) == 0 && fsync(fileno(idx)) == 0;
    if (fclose(idx) != 0) ok = 0;
    if (ok && rename(tmp_path, index_path) != 0) ok = 0;
    if (!ok) {
        TM_WARN("orbit: legacy saves index update failed path=%s errno=%d", index_path, errno);
        unlink(tmp_path);
    } else {
        TM_INFO("orbit: legacy saves index synchronized prod=%u changed=%u remove=%d path=%s",
                prod, changed_id, remove_save, dir);
    }
}

typedef struct {
    int used;
    uint32_t prod, id, guest_obj;
    uint8_t *data;
    size_t size;
} fc3_orbit_reader;

typedef struct {
    int used;
    uint32_t prod, id, guest_obj;
    uint8_t *data;
    size_t size, cap;
    uint16_t name_w[128];
} fc3_orbit_writer;

typedef struct {
    int used;
    uint32_t prod, id, size, name_guest;
} fc3_orbit_info;

static fc3_orbit_reader g_orbit_readers[ORBIT_MAX_RW];
static fc3_orbit_writer g_orbit_writers[ORBIT_MAX_RW];
static fc3_orbit_info   g_orbit_infos[ORBIT_MAX_INFO];
static uint32_t         g_orbit_list_arr;

static fc3_orbit_reader *orbit_reader_of(uint32_t self) {
    if (!self) return NULL;
    uint32_t h = (self >= ORBIT_H_READER && self < ORBIT_H_READER + ORBIT_MAX_RW) ? self : rd32(self);
    uint32_t idx = h - ORBIT_H_READER;
    return (idx < ORBIT_MAX_RW && g_orbit_readers[idx].used) ? &g_orbit_readers[idx] : NULL;
}
static fc3_orbit_writer *orbit_writer_of(uint32_t self) {
    if (!self) return NULL;
    uint32_t h = (self >= ORBIT_H_WRITER && self < ORBIT_H_WRITER + ORBIT_MAX_RW) ? self : rd32(self);
    uint32_t idx = h - ORBIT_H_WRITER;
    return (idx < ORBIT_MAX_RW && g_orbit_writers[idx].used) ? &g_orbit_writers[idx] : NULL;
}
static fc3_orbit_info *orbit_info_of(uint32_t self) {
    if (!self) return NULL;
    uint32_t h = (self >= ORBIT_H_INFO && self < ORBIT_H_INFO + ORBIT_MAX_INFO) ? self : rd32(self);
    uint32_t idx = h - ORBIT_H_INFO;
    return (idx < ORBIT_MAX_INFO && g_orbit_infos[idx].used) ? &g_orbit_infos[idx] : NULL;
}

static void shim_OrbitClient_ctor(void) {
    if (!g_orbit_impl) { g_orbit_impl = tm_galloc(64); memset(G2H(g_orbit_impl), 0, 64); }
    if (g_ecx) wr32(g_ecx, g_orbit_impl);
    TM_INFO("orbit: OrbitClient::OrbitClient(this=%08X)", g_ecx);
    RET(g_ecx, 0);
}
static void shim_OrbitClient_dtor(void) { TM_INFO("orbit: OrbitClient::~OrbitClient(this=%08X)", g_ecx); RET(0, 0); }
static void shim_OrbitClient_GetInstallationErrorNum(void) { RET(0, 0); }
static void shim_OrbitClient_GetInstallationErrorString(void) {
    static uint32_t empty_w;
    if (!empty_w) { empty_w = tm_galloc(4); wr16(empty_w, 0); }
    RET(empty_w, 1);
}
static void shim_OrbitClient_Update(void) {
    fc3_orbit_cb snap[ORBIT_MAX_CBS];
    int n = 0;
    pthread_mutex_lock(&g_orbit_mu);
    for (int i = 0; i < ORBIT_MAX_CBS; i++) {
        if (g_orbit_cbs[i].used) { snap[n++] = g_orbit_cbs[i]; g_orbit_cbs[i].used = 0; }
    }
    pthread_mutex_unlock(&g_orbit_mu);
    if (n > 0) TM_INFO("orbit: Update dispatch batch count=%d", n);
    for (int i = 0; i < n; i++) {
        TM_INFO("orbit: Update dispatch[%d] listener=%08X nargs=%d args=%08X,%08X,%08X,%08X,%08X",
                i, snap[i].listener, snap[i].nargs,
                snap[i].args[0], snap[i].args[1], snap[i].args[2],
                snap[i].args[3], snap[i].args[4]);
        orbit_invoke_listener(snap[i].listener, snap[i].nargs, snap[i].args);
    }
    RET(0, 0);
}
static void shim_OrbitClient_StartProcess(void) { RET(0, 3); }
static void shim_OrbitClient_StartLauncher(void) { TM_INFO("orbit: StartLauncher(prod=%u) -> 0", ARG(0)); RET(0, 4); }
static void shim_OrbitClient_GetRequestUniqueId(void) {
    uint32_t id = g_orbit_next_req_id++;
    TM_INFO("orbit: GetRequestUniqueId -> %u", id);
    RET(id, 0);
}
static void shim_OrbitClient_GetLoginDetails(void) {
    uint32_t req = ARG(0), lst = ARG(1);
    static uint32_t s_acc, s_usr_w, s_pwd;
    if (!s_acc) { s_acc = tm_gstrdup("offline_player"); s_usr_w = tm_gwstrdup_utf8("Player"); s_pwd = tm_gstrdup("offline"); }
    TM_INFO("orbit: GetLoginDetails req=%u listener=%08X", req, lst);
    orbit_queue_cb(lst, 4, req, s_acc, s_usr_w, s_pwd, 0);
    RET(0, 2);
}
static void shim_OrbitClient_GetSavegameList(void) {
    uint32_t req = ARG(0), lst = ARG(1), prod = ARG(2);
    char dir[1060];
    orbit_saves_dir(prod, dir, sizeof dir);
    TM_INFO("orbit: GetSavegameList ENTER caller=%08X this=%08X req=%u listener=%08X prod=%u dir=%s",
            g_cur_func, g_ecx, req, lst, prod, dir);
    for (int i = 0; i < ORBIT_MAX_INFO; i++) {
        if (g_orbit_infos[i].used && g_orbit_infos[i].name_guest) tm_gfree(g_orbit_infos[i].name_guest);
        g_orbit_infos[i].used = 0; g_orbit_infos[i].name_guest = 0;
    }
    uint32_t count = 0;
    if (!g_orbit_list_arr) g_orbit_list_arr = tm_galloc(ORBIT_MAX_INFO * 4);
    DIR *d = opendir(dir);
    if (!d) {
        TM_WARN("orbit: GetSavegameList opendir failed dir=%s errno=%d (%s)",
                dir, errno, strerror(errno));
    } else {
        struct dirent *de;
        while ((de = readdir(d)) != NULL && count < ORBIT_MAX_INFO) {
            TM_TRACE("orbit: GetSavegameList entry='%s'", de->d_name);
            unsigned id = 0; char tail[8] = {0};
            if (sscanf(de->d_name, "%u.%7s", &id, tail) == 2 && !strcmp(tail, "sav")) {
                char p[1200]; snprintf(p, sizeof p, "%s/%s", dir, de->d_name);
                struct stat st;
                if (stat(p, &st) == 0 && st.st_size > 0) {
                    fc3_orbit_info *inf = &g_orbit_infos[count];
                    inf->used = 1; inf->prod = prod; inf->id = id; inf->size = (uint32_t)st.st_size;
                    inf->name_guest = tm_galloc(256); memset(G2H(inf->name_guest), 0, 256);
                    char np[1200]; orbit_save_path(prod, id, "name", np, sizeof np);
                    FILE *nf = fopen(np, "rb");
                    size_t name_bytes = 0;
                    if (nf) {
                        name_bytes = fread(G2H(inf->name_guest), 1, 254, nf);
                        fclose(nf);
                    }
                    /*
                     * Orbit save names are optional. A stale/empty .name file
                     * must not turn a valid save into an invisible menu row:
                     * synthesize a stable label and always terminate UTF-16.
                     */
                    if (name_bytes < 2 || rd16(inf->name_guest) == 0) {
                        memset(G2H(inf->name_guest), 0, 256);
                        char defn[32];
                        snprintf(defn, sizeof defn, "Save %u", id);
                        tm_u2w(defn, inf->name_guest, 127);
                        TM_WARN("orbit: save id=%u has empty name (%zu bytes); using fallback label",
                                id, name_bytes);
                    } else {
                        wr16(inf->name_guest + 254, 0);
                    }
                    TM_INFO("orbit: save name id=%u bytes=%zu utf16=%04X %04X %04X %04X",
                            id, name_bytes, rd16(inf->name_guest), rd16(inf->name_guest + 2),
                            rd16(inf->name_guest + 4), rd16(inf->name_guest + 6));
                    wr32(g_orbit_list_arr + 4 * count, ORBIT_H_INFO + count);
                    count++;
                }
            }
        }
        closedir(d);
    }
    /*
     * The front-end load-game menu also scans the classic Orbit R1 layout
     * (SaveNNN.sav + saves.ini), while the R2 API above enumerates numeric
     * <id>.sav files. Mirror every discovered R2 save before reporting the
     * list so pre-existing saves are visible to both code paths on first boot.
     * This is idempotent and never overwrites the authoritative numeric save.
     */
    for (uint32_t i = 0; i < count; i++)
        orbit_sync_legacy_layout(prod, g_orbit_infos[i].id, 0);
    TM_INFO("orbit: GetSavegameList(req=%u, prod=%u) -> %u saves (dir=%s list=%08X listener=%08X)",
            req, prod, count, dir, g_orbit_list_arr, lst);
    for (uint32_t i = 0; i < count; i++) {
        fc3_orbit_info *inf = &g_orbit_infos[i];
        TM_INFO("orbit: save[%u] id=%u bytes=%u info=%08X name=%08X",
                i, inf->id, inf->size, ORBIT_H_INFO + i, inf->name_guest);
    }
    /*
     * FC3 requests its initial save list before the in-game Orbit update loop
     * is running. Deferring this callback to OrbitClient::Update leaves the
     * save-list listener pending until the first gameplay save/checkpoint,
     * so the load-game UI has no entries when it is opened from the menu.
     * Deliver this one startup callback synchronously; the listener and its
     * save-info handles are fully initialized above. Other Orbit operations
     * retain their normal queued/asynchronous delivery.
     */
    TM_INFO("orbit: GetSavegameList dispatch callback immediately listener=%08X args={req=%u,list=%08X,count=%u}",
            lst, req, g_orbit_list_arr, count);
    uint32_t cb_args[3] = { req, g_orbit_list_arr, count };
    orbit_invoke_listener(lst, 3, cb_args);
    TM_INFO("orbit: GetSavegameList callback returned listener=%08X req=%u count=%u",
            lst, req, count);
    RET(0, 3);
}
static void shim_OrbitClient_GetSavegameReader(void) {
    uint32_t req = ARG(0), lst = ARG(1), prod = ARG(2), id = ARG(3);
    char p[1200]; orbit_save_path(prod, id, "sav", p, sizeof p);
    FILE *f = fopen(p, "rb");
    if (!f) {
        TM_WARN("orbit: GetSavegameReader missing prod=%u id=%u path=%s errno=%d", prod, id, p, errno);
        orbit_queue_cb(lst, 3, req, 1, 0, 0, 0); RET(0, 4);
    }
    if (fseek(f, 0, SEEK_END) != 0) {
        TM_WARN("orbit: GetSavegameReader seek-end failed path=%s errno=%d", p, errno);
        fclose(f); orbit_queue_cb(lst, 3, req, 1, 0, 0, 0); RET(0, 4);
    }
    long sz = ftell(f);
    if (sz < 0 || fseek(f, 0, SEEK_SET) != 0) {
        TM_WARN("orbit: GetSavegameReader invalid size/seek path=%s size=%ld errno=%d", p, sz, errno);
        fclose(f); orbit_queue_cb(lst, 3, req, 1, 0, 0, 0); RET(0, 4);
    }
    int slot = -1;
    for (int i = 0; i < ORBIT_MAX_RW; i++) if (!g_orbit_readers[i].used) { slot = i; break; }
    if (slot < 0 || sz < 0) { fclose(f); orbit_queue_cb(lst, 3, req, 1, 0, 0, 0); RET(0, 4); }
    g_orbit_readers[slot].used = 1; g_orbit_readers[slot].prod = prod; g_orbit_readers[slot].id = id;
    g_orbit_readers[slot].size = (size_t)sz;
    g_orbit_readers[slot].data = malloc((size_t)sz + 1);
    if (!g_orbit_readers[slot].data) {
        g_orbit_readers[slot].used = 0;
        fclose(f); orbit_queue_cb(lst, 3, req, 1, 0, 0, 0); RET(0, 4);
    }
    size_t read_bytes = sz > 0 ? fread(g_orbit_readers[slot].data, 1, (size_t)sz, f) : 0;
    int read_error = ferror(f);
    fclose(f);
    if (read_error || read_bytes != (size_t)sz) {
        TM_WARN("orbit: GetSavegameReader short read path=%s read=%zu expected=%ld", p, read_bytes, sz);
        free(g_orbit_readers[slot].data);
        g_orbit_readers[slot].data = NULL;
        g_orbit_readers[slot].used = 0;
        orbit_queue_cb(lst, 3, req, 1, 0, 0, 0); RET(0, 4);
    }
    /*
     * FC3's campaign-preview worker can request a save reader directly
     * without ever calling GetSavegameList. Mirror the save at this point
     * too, so the classic front-end scanner sees SaveNNN.sav + saves.ini
     * even on the direct-reader path.
     */
    orbit_sync_legacy_layout(prod, id, 0);
    if (!g_orbit_readers[slot].guest_obj) g_orbit_readers[slot].guest_obj = tm_galloc(8);
    wr32(g_orbit_readers[slot].guest_obj, ORBIT_H_READER + (uint32_t)slot);
    TM_INFO("orbit: GetSavegameReader(req=%u, prod=%u, id=%u) -> %ld bytes reader=%08X", req, prod, id, sz, g_orbit_readers[slot].guest_obj);
    /*
     * FC3's campaign-preview worker waits for this listener before it can
     * mark a campaign slot as having valid preview data. The device log has
     * no OrbitClient::Update dispatch after this request, so queuing the
     * callback leaves the preview worker waiting and Continue/Load disabled.
     * Complete the request on the guest thread that issued the read.
     */
    uint32_t cb_args[3] = { req, 0, g_orbit_readers[slot].guest_obj };
    TM_INFO("orbit: GetSavegameReader dispatch callback immediately listener=%08X req=%u reader=%08X",
            lst, req, g_orbit_readers[slot].guest_obj);
    orbit_invoke_listener(lst, 3, cb_args);
    TM_INFO("orbit: GetSavegameReader callback returned listener=%08X req=%u reader=%08X",
            lst, req, g_orbit_readers[slot].guest_obj);
    RET(0, 4);
}
static void shim_OrbitClient_GetSavegameWriter(void) {
    uint32_t req = ARG(0), lst = ARG(1), prod = ARG(2), id = ARG(3);
    int slot = -1;
    for (int i = 0; i < ORBIT_MAX_RW; i++) if (!g_orbit_writers[i].used) { slot = i; break; }
    if (slot < 0) { orbit_queue_cb(lst, 3, req, 1, 0, 0, 0); RET(0, 5); }
    uint32_t obj = g_orbit_writers[slot].guest_obj;
    memset(&g_orbit_writers[slot], 0, sizeof g_orbit_writers[slot]);
    g_orbit_writers[slot].used = 1; g_orbit_writers[slot].prod = prod; g_orbit_writers[slot].id = id;
    if (!obj) obj = tm_galloc(8);
    g_orbit_writers[slot].guest_obj = obj;
    wr32(obj, ORBIT_H_WRITER + (uint32_t)slot);
    TM_INFO("orbit: GetSavegameWriter(req=%u, prod=%u, id=%u) -> slot=%d", req, prod, id, slot);
    orbit_queue_cb(lst, 3, req, 0, obj, 0, 0);
    RET(0, 5);
}
static void shim_OrbitClient_RemoveSavegame(void) {
    uint32_t req = ARG(0), lst = ARG(1), prod = ARG(2), id = ARG(3);
    char p[1200];
    orbit_save_path(prod, id, "sav", p, sizeof p); unlink(p);
    orbit_save_path(prod, id, "name", p, sizeof p); unlink(p);
    orbit_sync_legacy_layout(prod, id, 1);
    orbit_queue_cb(lst, 2, req, 1, 0, 0, 0);
    RET(0, 4);
}
static void shim_OrbitClient_GetLocText(void) {
    uint32_t key = ARG(0);
    static uint32_t empty_w;
    if (!empty_w) { empty_w = tm_galloc(4); wr16(empty_w, 0); }
    RET(key ? key : empty_w, 2);
}
static void shim_SavegameInfo_GetSavegameId(void) { fc3_orbit_info *inf = orbit_info_of(g_ecx); uint32_t v = inf ? inf->id : 0xFFFFFFFFu; TM_INFO("orbit: SavegameInfo::GetSavegameId this=%08X -> %u valid=%d", g_ecx, v, inf != NULL); RET(v, 0); }
/* Orbit's SavegameInfo exposes ProductId as well as SavegameId. The game uses
 * this when filtering the returned list for the active product (46). */
static void shim_SavegameInfo_GetProductId(void) { fc3_orbit_info *inf = orbit_info_of(g_ecx); uint32_t v = inf ? inf->prod : 0; TM_INFO("orbit: SavegameInfo::GetProductId this=%08X -> %u valid=%d", g_ecx, v, inf != NULL); RET(v, 0); }
static void shim_SavegameInfo_GetSize(void) { fc3_orbit_info *inf = orbit_info_of(g_ecx); uint32_t v = inf ? inf->size : 0; TM_INFO("orbit: SavegameInfo::GetSize this=%08X -> %u valid=%d", g_ecx, v, inf != NULL); RET(v, 0); }
static void shim_SavegameInfo_GetName(void) {
    fc3_orbit_info *inf = orbit_info_of(g_ecx);
    static uint32_t empty_w;
    if (!empty_w) { empty_w = tm_galloc(4); wr16(empty_w, 0); }
    uint32_t name = inf && inf->name_guest ? inf->name_guest : empty_w;
    TM_INFO("orbit: SavegameInfo::GetName this=%08X -> %08X valid=%d id=%u", g_ecx, name, inf != NULL, inf ? inf->id : 0xFFFFFFFFu);
    if (inf && inf->name_guest) TM_TRACE("orbit: SavegameInfo name UTF16=%04X %04X %04X %04X", rd16(name), rd16(name + 2), rd16(name + 4), rd16(name + 6));
    RET(name, 0);
}
static void shim_SavegameReader_Read(void) {
    uint32_t req = ARG(0), lst = ARG(1), off = ARG(2), buf = ARG(3), len = ARG(4);
    fc3_orbit_reader *r = orbit_reader_of(g_ecx);
    uint32_t n = 0;
    if (r && off < r->size) {
        size_t avail = r->size - off;
        n = (uint32_t)(len < avail ? len : avail);
        if (buf && n) memcpy(G2H(buf), r->data + off, n);
    }
    TM_INFO("orbit: SavegameReader::Read this=%08X valid=%d req=%u prod=%u id=%u offset=%u requested=%u copied=%u total=%zu buffer=%08X listener=%08X",
            g_ecx, r != NULL, req, r ? r->prod : 0, r ? r->id : 0, off, len, n,
            r ? r->size : 0, buf, lst);
    /*
     * FC3's save deserializer waits on this per-chunk read listener. The
     * campaign preview path already demonstrated that callbacks left in the
     * Orbit queue can remain pending when no OrbitClient::Update is pumped
     * by the worker doing the load. Complete each read on the issuing guest
     * thread, matching GetSavegameReader's completion semantics.
     */
    uint32_t cb_args[2] = { req, n };
    TM_INFO("orbit: SavegameReader::Read dispatch callback immediately listener=%08X req=%u copied=%u",
            lst, req, n);
    orbit_invoke_listener(lst, 2, cb_args);
    TM_INFO("orbit: SavegameReader::Read callback returned listener=%08X req=%u copied=%u",
            lst, req, n);
    RET(0, 5);
}
static void shim_SavegameReader_Close(void) {
    fc3_orbit_reader *r = orbit_reader_of(g_ecx);
    TM_INFO("orbit: SavegameReader::Close this=%08X valid=%d prod=%u id=%u total=%zu", g_ecx, r != NULL, r ? r->prod : 0, r ? r->id : 0, r ? r->size : 0);
    if (r) { free(r->data); r->data = NULL; r->used = 0; }
    RET(0, 0);
}
static void shim_SavegameWriter_SetName(void) {
    fc3_orbit_writer *w = orbit_writer_of(g_ecx);
    uint32_t wname = ARG(0);
    if (w && wname) {
        for (int i = 0; i < 127; i++) {
            uint16_t c = rd16(wname + 2u * (uint32_t)i);
            w->name_w[i] = c;
            if (!c) break;
        }
    }
    RET(1, 1);
}
static void shim_SavegameWriter_Write(void) {
    uint32_t req = ARG(0), lst = ARG(1), buf = ARG(2), len = ARG(3);
    fc3_orbit_writer *w = orbit_writer_of(g_ecx);
    uint32_t wrote = 0;
    if (w && buf && len) {
        if (w->size + len > w->cap) {
            size_t ncap = (w->size + len) * 2;
            if (ncap < 4096) ncap = 4096;
            w->data = realloc(w->data, ncap);
            w->cap = ncap;
        }
        memcpy(w->data + w->size, G2H(buf), len);
        w->size += len;
        wrote = len;
    }
    orbit_queue_cb(lst, 2, req, wrote, 0, 0, 0);
    RET(0, 4);
}
static void shim_SavegameWriter_Close(void) {
    uint32_t commit = ARG(0);
    fc3_orbit_writer *w = orbit_writer_of(g_ecx);
    if (w) {
        if (commit) {
            char p[1200];
            orbit_save_path(w->prod, w->id, "sav", p, sizeof p);
            FILE *f = fopen(p, "wb");
            size_t nw = 0;
            int ok = 0;
            if (f) {
                if (w->size == 0) ok = 1;
                else if (w->data) nw = fwrite(w->data, 1, w->size, f);
                if (fflush(f) == 0 && nw == w->size && fsync(fileno(f)) == 0) ok = 1;
                if (fclose(f) != 0) ok = 0;
            }
            if (!ok) {
                TM_WARN("orbit: SavegameWriter::Close FAILED prod=%u id=%u path=%s wrote=%zu expected=%zu errno=%d",
                        w->prod, w->id, p, nw, w->size, errno);
                unlink(p);
            } else {
                TM_INFO("orbit: SavegameWriter::Close OK prod=%u id=%u path=%s bytes=%zu",
                        w->prod, w->id, p, nw);
                orbit_sync_legacy_layout(w->prod, w->id, 0);
            }
            if (ok && w->name_w[0]) {
                orbit_save_path(w->prod, w->id, "name", p, sizeof p);
                FILE *nf = fopen(p, "wb");
                if (nf) {
                    size_t nn = fwrite(w->name_w, 2, 127, nf);
                    int name_ok = nn == 127 && fflush(nf) == 0;
                    if (fclose(nf) != 0) name_ok = 0;
                    if (!name_ok) TM_WARN("orbit: save name write failed path=%s", p);
                } else {
                    TM_WARN("orbit: save name open failed path=%s errno=%d", p, errno);
                }
            }
        }
        free(w->data); w->data = NULL; w->size = w->cap = 0; w->used = 0;
    }
    RET(0, 1);
}

static const tm_shim_def fc3_orbit_shims[] = {
#define L(name, fn) { "ubiorbitapi_r2_loader.dll", name, fn }
    L("??0OrbitClient@orbitclient@mg@@QAE@XZ", shim_OrbitClient_ctor),
    L("??1OrbitClient@orbitclient@mg@@QAE@XZ", shim_OrbitClient_dtor),
    L("?GetInstallationErrorNum@OrbitClient@orbitclient@mg@@QAEIXZ", shim_OrbitClient_GetInstallationErrorNum),
    L("?GetInstallationErrorString@OrbitClient@orbitclient@mg@@QAEPAGPBD@Z", shim_OrbitClient_GetInstallationErrorString),
    L("?Update@OrbitClient@orbitclient@mg@@QAEXXZ", shim_OrbitClient_Update),
    L("?StartProcess@OrbitClient@orbitclient@mg@@QAEXPAG00@Z", shim_OrbitClient_StartProcess),
    L("?StartLauncher@OrbitClient@orbitclient@mg@@QAE_NIIPBD0@Z", shim_OrbitClient_StartLauncher),
    L("?GetRequestUniqueId@OrbitClient@orbitclient@mg@@QAEIXZ", shim_OrbitClient_GetRequestUniqueId),
    L("?GetLoginDetails@OrbitClient@orbitclient@mg@@QAEXIPAVIGetLoginDetailsListener@23@@Z", shim_OrbitClient_GetLoginDetails),
    L("?GetSavegameList@OrbitClient@orbitclient@mg@@QAEXIPAVIGetSavegameListListener@23@I@Z", shim_OrbitClient_GetSavegameList),
    L("?GetSavegameReader@OrbitClient@orbitclient@mg@@QAEXIPAVIGetSavegameReaderListener@23@II@Z", shim_OrbitClient_GetSavegameReader),
    L("?GetSavegameWriter@OrbitClient@orbitclient@mg@@QAEXIPAVIGetSavegameWriterListener@23@II_N@Z", shim_OrbitClient_GetSavegameWriter),
    L("?RemoveSavegame@OrbitClient@orbitclient@mg@@QAEXIPAVIRemoveSavegameListener@23@II@Z", shim_OrbitClient_RemoveSavegame),
    L("?GetLocText@OrbitClient@orbitclient@mg@@QAEPBGPBGPBD@Z", shim_OrbitClient_GetLocText),
    L("?GetSavegameId@SavegameInfo@orbitclient@mg@@QAEIXZ", shim_SavegameInfo_GetSavegameId),
    L("?GetProductId@SavegameInfo@orbitclient@mg@@QAEIXZ", shim_SavegameInfo_GetProductId),
    L("?GetSize@SavegameInfo@orbitclient@mg@@QAEIXZ", shim_SavegameInfo_GetSize),
    L("?GetName@SavegameInfo@orbitclient@mg@@QAEPBGXZ", shim_SavegameInfo_GetName),
    L("?Read@SavegameReader@orbitclient@mg@@QAEXIPAVISavegameReadListener@23@IPAXI@Z", shim_SavegameReader_Read),
    L("?Close@SavegameReader@orbitclient@mg@@QAEXXZ", shim_SavegameReader_Close),
    L("?SetName@SavegameWriter@orbitclient@mg@@QAE_NPAG@Z", shim_SavegameWriter_SetName),
    L("?Write@SavegameWriter@orbitclient@mg@@QAEXIPAVISavegameWriteListener@23@PAXI@Z", shim_SavegameWriter_Write),
    L("?Close@SavegameWriter@orbitclient@mg@@QAEX_N@Z", shim_SavegameWriter_Close),
#undef L
};

void fc3_uplay_register(void) {
    tm_register_shims(fc3_uplay_shims, sizeof fc3_uplay_shims / sizeof fc3_uplay_shims[0]);
    tm_register_shims(fc3_orbit_shims, sizeof fc3_orbit_shims / sizeof fc3_orbit_shims[0]);
}
