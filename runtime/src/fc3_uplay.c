/*
 * fc3_uplay.c - Clean-room Uplay R1 (upc_r1_loader.dll / uplay_r1.dll) shim for Far Cry 3.
 * All UPLAY_* exports are __cdecl on Win32 x86.
 * Local save files are persisted in $FC3_SAVES_DIR (or <user_dir>/saves) as slot_<id>.sav + .name.
 */
#define _GNU_SOURCE
#include "tmrt.h"
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <strings.h>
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
    if (!ov) RETC(1);
    RETC(rd32(ov + 4) ? 1u : 1u);
}

static void shim_UPLAY_GetOverlappedOperationResult(void) {
    uint32_t ov = ARG(0), out_res = ARG(1);
    uint32_t res = ov ? rd32(ov + 8) : 0u;
    if (out_res) wr32(out_res, res);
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

/* FC3 calls UPLAY_ACH_GetAchievements with scalar flags in ARG(0)/ARG(1)
 * and output/context pointers in later arguments. The generic async-list
 * shim treated ARG(0) as UPLAY_Overlapped*, which is actually 1 here and
 * caused a write to guest address 0x1. Offline mode has no achievement
 * catalogue; return failure so FC3 takes its existing empty/failure path.
 * Do not touch any caller-owned pointers until the exact SDK ABI is needed. */
static void shim_UPLAY_ACH_GetAchievements(void) {
    TM_INFO("UPLAY_ACH_GetAchievements -> 0 (offline; no achievement list)");
    RETC(0);
}

static void shim_UPLAY_PRODUCT_GetProductList(void) {
    /* UPLAY_PRODUCT_GetProductList(overlapped, outList, flags) -> empty list */
    uint32_t ov = ARG(0), out_list = ARG(1);
    if (out_list) {
        uint32_t list_va = tm_galloc(8);
        wr32(list_va + 0, 0); /* count = 0 */
        wr32(list_va + 4, 0); /* items = NULL */
        wr32(out_list, list_va);
    }
    mark_overlapped(ov, 0);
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

    uint32_t ids[64];
    uint32_t sizes[64];
    char names[64][128];
    uint32_t count = 0;

    DIR *d = opendir(root);
    if (d) {
        struct dirent *de;
        while ((de = readdir(d)) && count < 64) {
            unsigned sid = 0;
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
    TM_INFO("UPLAY_SAVE_GetSavegames() -> %u save(s)", count);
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
static void shim_UPLAY_Init(void) { RETC(0); }
static void shim_UPLAY_EmptyAsync(void) {
    mark_overlapped(ARG(0), 0);
    RETC(1);
}
static void shim_UPLAY_EmptyListAsync(void) {
    uint32_t ov = ARG(0), out = ARG(1);
    if (out) {
        uint32_t list = tm_galloc(8);
        wr32(list, 0);
        wr32(list + 4, 0);
        wr32(out, list);
    }
    mark_overlapped(ov, 0);
    RETC(1);
}
static void shim_UPLAY_Release(void) { RETC(0); }
static void shim_UPLAY_AVATAR_GetAvatarIdForCurrentUser(void) { RETC(0); }
static void shim_UPLAY_PARTY_IsPartyLeader(void) { RETC(0); }
static void shim_UPLAY_PARTY_SetUserData(void) { RETC(0); }
static void shim_UPLAY_PARTY_GetFullMemberList(void) { mark_overlapped(ARG(0), 0); RETC(1); }
static void shim_UPLAY_FRIENDS_GetFriendList(void) { mark_overlapped(ARG(0), 0); RETC(1); }
static void shim_UPLAY_FRIENDS_Init(void) { RETC(1); }
static void shim_UPLAY_PARTY_Init(void) { RETC(1); }
static void shim_UPLAY_SetGameSession(void) { RETC(1); }
static void shim_UPLAY_ClearGameSession(void) { RETC(1); }
static void shim_UPLAY_USER_IsConnected(void) { RETC(0); }

#define U(n) { "upc_r1_loader.dll", #n, shim_##n }, { "uplay_r1.dll", #n, shim_##n }, { "uplay_r1_loader.dll", #n, shim_##n }
static const tm_shim_def fc3_uplay_shims[] = {
    U(UPLAY_Start),
    U(UPLAY_Startup),
    U(UPLAY_Quit),
    U(UPLAY_Update),
    U(UPLAY_GetNextEvent),
    U(UPLAY_GetLastError),
    U(UPLAY_HasOverlappedOperationCompleted),
    U(UPLAY_GetOverlappedOperationResult),
    U(UPLAY_USER_GetNameUtf8),
    { "upc_r1_loader.dll", "UPLAY_USER_GetUsernameUtf8", shim_UPLAY_USER_GetNameUtf8 },
    { "uplay_r1.dll",      "UPLAY_USER_GetUsernameUtf8", shim_UPLAY_USER_GetNameUtf8 },
    U(UPLAY_USER_GetAccountIdUtf8),
    U(UPLAY_ACH_EarnAchievement),
    { "uplay_r1_loader.dll", "UPLAY_Init", shim_UPLAY_Init },
    { "uplay_r1_loader.dll", "UPLAY_ACH_GetAchievements", shim_UPLAY_ACH_GetAchievements },
    { "uplay_r1_loader.dll", "UPLAY_USER_GetCredentials", shim_UPLAY_EmptyAsync },
    { "uplay_r1_loader.dll", "UPLAY_USER_GetCdKeys", shim_UPLAY_EmptyAsync },
    { "uplay_r1_loader.dll", "UPLAY_AVATAR_GetBitmap", shim_UPLAY_EmptyAsync },
    { "uplay_r1_loader.dll", "UPLAY_Release", shim_UPLAY_Release },
    { "uplay_r1_loader.dll", "UPLAY_AVATAR_GetAvatarIdForCurrentUser", shim_UPLAY_AVATAR_GetAvatarIdForCurrentUser },
    { "uplay_r1_loader.dll", "UPLAY_PARTY_IsPartyLeader", shim_UPLAY_PARTY_IsPartyLeader },
    { "uplay_r1_loader.dll", "UPLAY_PARTY_SetUserData", shim_UPLAY_PARTY_SetUserData },
    { "uplay_r1_loader.dll", "UPLAY_PARTY_GetFullMemberList", shim_UPLAY_PARTY_GetFullMemberList },
    { "uplay_r1_loader.dll", "UPLAY_PARTY_Init", shim_UPLAY_PARTY_Init },
    { "uplay_r1_loader.dll", "UPLAY_FRIENDS_GetFriendList", shim_UPLAY_FRIENDS_GetFriendList },
    { "uplay_r1_loader.dll", "UPLAY_FRIENDS_Init", shim_UPLAY_FRIENDS_Init },
    { "uplay_r1_loader.dll", "UPLAY_SetGameSession", shim_UPLAY_SetGameSession },
    { "uplay_r1_loader.dll", "UPLAY_ClearGameSession", shim_UPLAY_ClearGameSession },
    { "uplay_r1_loader.dll", "UPLAY_USER_IsConnected", shim_UPLAY_USER_IsConnected },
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
    { "upc_r1_loader.dll", "UPLAY_PARTY_InvitePartyToGame", shim_UPLAY_PARTY_Noop },
    { "uplay_r1.dll",      "UPLAY_PARTY_InvitePartyToGame", shim_UPLAY_PARTY_Noop },
    { "uplay_r1_loader.dll", "UPLAY_PARTY_InvitePartyToGame", shim_UPLAY_PARTY_Noop },
    { "upc_r1_loader.dll", "UPLAY_PARTY_SetGuest",          shim_UPLAY_PARTY_Noop },
    { "uplay_r1.dll",      "UPLAY_PARTY_SetGuest",          shim_UPLAY_PARTY_Noop },
    { "uplay_r1_loader.dll", "UPLAY_PARTY_SetGuest",          shim_UPLAY_PARTY_Noop },
};
#undef U

void fc3_uplay_register(void) {
    tm_register_shims(fc3_uplay_shims, sizeof fc3_uplay_shims / sizeof fc3_uplay_shims[0]);
}
