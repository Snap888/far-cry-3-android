/*
 * fc3_orbit_r2.c - offline compatibility implementation for Ubisoft Orbit R2.
 *
 * FC3.dll's listener ABI was recovered from the original PE32 FC3.dll:
 *   GetSavegameList      -> listener vtable[0], (requestId, info**, count)
 *   GetSavegameWriter    -> listener vtable[0], (requestId, status, writer*)
 *   GetSavegameReader    -> listener vtable[0], (requestId, status, reader*)
 *   SavegameWriter::Write -> listener vtable[0], (requestId, bytesWritten)
 *   SavegameReader::Read  -> listener vtable[0], (requestId, bytesRead)
 *
 * Files are stored below FC3_SAVES_DIR. All callbacks are completed
 * synchronously after the corresponding host file operation has finished.
 */
#include "tmrt.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <ctype.h>
#include <errno.h>
#include <dirent.h>
#include <sys/stat.h>
#include <unistd.h>
#include <limits.h>
#include <pthread.h>

#ifndef PATH_MAX
#define PATH_MAX 4096
#endif

#define SAVE_MAX_FILES 128
#define SAVE_NAME_CAP 256
#define SAVE_PATH_CAP 1024
#define SAVE_HANDLE_COUNT 8

typedef struct {
    uint32_t guest;
    FILE *fp;
    char temp_path[SAVE_PATH_CAP];
    char final_name[SAVE_NAME_CAP];
    int failed;
} save_writer;

typedef struct {
    uint32_t guest;
    FILE *fp;
    uint32_t size;
    char path[SAVE_PATH_CAP];
} save_reader;

typedef struct {
    char name[SAVE_NAME_CAP];
    uint32_t size;
    uint32_t id;
} save_entry;

static uint32_t g_empty_wide;
static pthread_mutex_t g_save_mu = PTHREAD_MUTEX_INITIALIZER;
static save_writer g_writers[SAVE_HANDLE_COUNT];
static save_reader g_readers[SAVE_HANDLE_COUNT];

static uint32_t empty_wide(void) {
    pthread_mutex_lock(&g_save_mu);
    if (!g_empty_wide) {
        g_empty_wide = tm_galloc(2);
        if (g_empty_wide) wr16(g_empty_wide, 0);
    }
    uint32_t result = g_empty_wide;
    pthread_mutex_unlock(&g_save_mu);
    return result;
}

static void get_save_dir(char *out, size_t cap) {
    const char *configured = getenv("FC3_SAVES_DIR");
    if (!configured || !*configured)
        configured = "/data/data/ch.plum.fc3recomp/files/saves";
    snprintf(out, cap, "%s", configured);
}

static int ensure_save_dir(const char *path) {
    char tmp[SAVE_PATH_CAP];
    size_t n = strlen(path);
    if (!n || n >= sizeof tmp) return 0;
    memcpy(tmp, path, n + 1);
    for (char *p = tmp + 1; *p; ++p) {
        if (*p == '/') {
            *p = 0;
            if (mkdir(tmp, 0775) != 0 && errno != EEXIST) return 0;
            *p = '/';
        }
    }
    return mkdir(tmp, 0775) == 0 || errno == EEXIST;
}

static uint32_t save_name_id(const char *name) {
    uint32_t h = 2166136261u;
    for (const unsigned char *p = (const unsigned char *)name; *p; ++p) {
        unsigned char c = (unsigned char)tolower(*p);
        h = (h ^ c) * 16777619u;
    }
    return h ? h : 1u;
}

static int has_sav_extension(const char *name) {
    size_t n = name ? strlen(name) : 0;
    return n >= 4 && !strcasecmp(name + n - 4, ".sav");
}

static void safe_save_name(const char *input, char *out, size_t cap) {
    const char *base = input ? input : "";
    const char *slash = strrchr(base, '/');
    const char *backslash = strrchr(base, '\\');
    if (slash && slash + 1 > base) base = slash + 1;
    if (backslash && backslash + 1 > base) base = backslash + 1;
    size_t n = 0;
    while (*base && n + 1 < cap) {
        unsigned char c = (unsigned char)*base++;
        if (c < 0x20 || c == ':' || c == '*' || c == '?' || c == '"' ||
            c == '<' || c == '>' || c == '|') c = '_';
        out[n++] = (char)c;
    }
    out[n] = 0;
    if (!n || !strcmp(out, ".") || !strcmp(out, "..")) {
        snprintf(out, cap, "savegame.sav");
        return;
    }
    if (!has_sav_extension(out)) {
        if (n + 4 < cap) memcpy(out + n, ".sav", 5);
    }
}

static int enumerate_saves(save_entry *entries, int capacity) {
    char dir[SAVE_PATH_CAP];
    get_save_dir(dir, sizeof dir);
    if (!ensure_save_dir(dir)) {
        TM_WARN("Orbit R2: cannot create save directory %s: %s", dir, strerror(errno));
        return 0;
    }
    DIR *d = opendir(dir);
    if (!d) {
        TM_WARN("Orbit R2: cannot enumerate %s: %s", dir, strerror(errno));
        return 0;
    }
    int count = 0;
    struct dirent *de;
    while ((de = readdir(d)) != NULL && count < capacity) {
        if (de->d_name[0] == '.' || !has_sav_extension(de->d_name)) continue;
        char full[SAVE_PATH_CAP];
        snprintf(full, sizeof full, "%s/%s", dir, de->d_name);
        struct stat st;
        if (stat(full, &st) != 0 || !S_ISREG(st.st_mode)) continue;
        snprintf(entries[count].name, sizeof entries[count].name, "%s", de->d_name);
        entries[count].size = st.st_size > 0xFFFFFFFFu ? 0xFFFFFFFFu : (uint32_t)st.st_size;
        entries[count].id = save_name_id(entries[count].name);
        count++;
    }
    closedir(d);
    for (int i = 0; i < count; ++i) {
        for (int j = i + 1; j < count; ++j) {
            if (strcasecmp(entries[i].name, entries[j].name) > 0) {
                save_entry t = entries[i]; entries[i] = entries[j]; entries[j] = t;
            }
        }
    }
    return count;
}

static int find_save_path(uint32_t id, char *out, size_t cap) {
    save_entry entries[SAVE_MAX_FILES];
    int count = enumerate_saves(entries, SAVE_MAX_FILES);
    char dir[SAVE_PATH_CAP];
    get_save_dir(dir, sizeof dir);
    for (int i = 0; i < count; ++i) {
        if (entries[i].id == id) {
            snprintf(out, cap, "%s/%s", dir, entries[i].name);
            return 1;
        }
    }
    return 0;
}

static save_writer *find_writer(uint32_t guest) {
    for (int i = 0; i < SAVE_HANDLE_COUNT; ++i)
        if (g_writers[i].guest == guest && guest) return &g_writers[i];
    return NULL;
}

static save_reader *find_reader(uint32_t guest) {
    for (int i = 0; i < SAVE_HANDLE_COUNT; ++i)
        if (g_readers[i].guest == guest && guest) return &g_readers[i];
    return NULL;
}

static save_writer *new_writer(uint32_t *guest_out) {
    char dir[SAVE_PATH_CAP];
    get_save_dir(dir, sizeof dir);
    if (!ensure_save_dir(dir)) return NULL;
    for (int i = 0; i < SAVE_HANDLE_COUNT; ++i) {
        if (g_writers[i].guest) continue;
        uint32_t guest = tm_galloc(4);
        if (!guest) return NULL;
        save_writer *w = &g_writers[i];
        memset(w, 0, sizeof *w);
        w->guest = guest;
        snprintf(w->temp_path, sizeof w->temp_path, "%s/.fc3-orbit-%08x.tmp", dir, guest);
        w->fp = fopen(w->temp_path, "wb");
        if (!w->fp) {
            TM_WARN("Orbit R2: cannot create temporary save %s: %s", w->temp_path, strerror(errno));
            tm_gfree(guest);
            memset(w, 0, sizeof *w);
            return NULL;
        }
        *guest_out = guest;
        return w;
    }
    return NULL;
}

static save_reader *new_reader(const char *path, uint32_t *guest_out) {
    for (int i = 0; i < SAVE_HANDLE_COUNT; ++i) {
        if (g_readers[i].guest) continue;
        uint32_t guest = tm_galloc(4);
        if (!guest) return NULL;
        save_reader *r = &g_readers[i];
        memset(r, 0, sizeof *r);
        r->guest = guest;
        snprintf(r->path, sizeof r->path, "%s", path);
        r->fp = fopen(path, "rb");
        if (!r->fp) {
            tm_gfree(guest);
            memset(r, 0, sizeof *r);
            return NULL;
        }
        if (fseek(r->fp, 0, SEEK_END) == 0) {
            long end = ftell(r->fp);
            if (end > 0) r->size = end > 0xFFFFFFFFL ? 0xFFFFFFFFu : (uint32_t)end;
            fseek(r->fp, 0, SEEK_SET);
        }
        *guest_out = guest;
        return r;
    }
    return NULL;
}

static void call_listener3(uint32_t listener, uint32_t a0, uint32_t a1, uint32_t a2) {
    if (!listener) {
        TM_WARN("Orbit R2: callback listener is NULL");
        return;
    }
    uint32_t vt = rd32(listener);
    /* MSVC C++ polymorphic listener layout: vtable[0] is the virtual
     * destructor; the first interface callback is vtable[1]. Calling slot
     * zero destroys/invalidates the listener instead of completing the
     * pending Orbit request, leaving the game stuck in "Saving...". */
    uint32_t dtor = vt ? rd32(vt) : 0;
    uint32_t fn = vt ? rd32(vt + 4) : 0;
    if (!fn) {
        TM_WARN("Orbit R2: callback listener=%08X has no vtable[1] (vtable=%08X dtor=%08X)",
                listener, vt, dtor);
        return;
    }
    TM_INFO("Orbit R2: callback listener=%08X vtable=%08X dtor=%08X callback[1]=%08X args=%08X,%08X,%08X",
            listener, vt, dtor, fn, a0, a1, a2);
    tm_call_guest_this(fn, listener, 3, a0, a1, a2);
}

static void call_listener2(uint32_t listener, uint32_t a0, uint32_t a1) {
    if (!listener) {
        TM_WARN("Orbit R2: transfer callback listener is NULL");
        return;
    }
    uint32_t vt = rd32(listener);
    uint32_t dtor = vt ? rd32(vt) : 0;
    uint32_t fn = vt ? rd32(vt + 4) : 0;
    if (!fn) {
        TM_WARN("Orbit R2: transfer callback listener=%08X has no vtable[1] (vtable=%08X dtor=%08X)",
                listener, vt, dtor);
        return;
    }
    TM_INFO("Orbit R2: transfer callback listener=%08X vtable=%08X dtor=%08X callback[1]=%08X id=%08X bytes=%u",
            listener, vt, dtor, fn, a0, a1);
    tm_call_guest_this(fn, listener, 2, a0, a1);
}

/* OrbitClient is allocated by the game. Keep construction bounded to it. */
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
    TM_INFO("Orbit R2: StartLauncher unavailable; continuing game startup");
    RET(0, 4);
}
static void shim_OrbitClient_Update(void) { RET(0, 0); }
static void shim_OrbitClient_GetInstallationErrorNum(void) { RET(0, 0); }
static void shim_OrbitClient_GetInstallationErrorString(void) {
    RET(empty_wide(), 1);
}

static void shim_OrbitClient_GetSavegameList(void) {
    uint32_t listener = ARG(1);
    save_entry entries[SAVE_MAX_FILES];
    int count = enumerate_saves(entries, SAVE_MAX_FILES);
    uint32_t list_va = count ? tm_galloc((uint32_t)count * 4u) : 0;
    uint32_t info_va[SAVE_MAX_FILES];
    uint32_t name_va[SAVE_MAX_FILES];
    int made = 0;
    for (int i = 0; i < count; ++i) {
        uint32_t info = tm_galloc(12);
        uint32_t name = tm_gwstrdup_utf8(entries[i].name);
        if (!info || !name || !list_va) {
            if (info) tm_gfree(info);
            if (name) tm_gfree(name);
            continue;
        }
        wr32(info, entries[i].id);
        wr32(info + 4, entries[i].size);
        wr32(info + 8, name);
        wr32(list_va + (uint32_t)made * 4u, info);
        info_va[made] = info;
        name_va[made] = name;
        made++;
    }
    TM_INFO("Orbit R2: GetSavegameList request=%u listener=%08X saves=%d dir=%s",
            ARG(0), listener, made, getenv("FC3_SAVES_DIR") ? getenv("FC3_SAVES_DIR") : "(default)");
    call_listener3(listener, ARG(0), list_va, (uint32_t)made);
    for (int i = 0; i < made; ++i) {
        tm_gfree(info_va[i]);
        tm_gfree(name_va[i]);
    }
    if (list_va) tm_gfree(list_va);
    RET(0, 3);
}

static void shim_OrbitClient_GetSavegameWriter(void) {
    uint32_t request = ARG(0), listener = ARG(1), writer_va = 0;
    pthread_mutex_lock(&g_save_mu);
    save_writer *w = new_writer(&writer_va);
    uint32_t status = w ? 0u : 1u;
    pthread_mutex_unlock(&g_save_mu);
    TM_INFO("Orbit R2: GetSavegameWriter request=%u listener=%08X extra=%u/%u overwrite=%u writer=%08X status=%u",
            request, listener, ARG(2), ARG(3), ARG(4), writer_va, status);
    call_listener3(listener, request, status, writer_va);
    RET(0, 5);
}

static void shim_OrbitClient_GetSavegameReader(void) {
    uint32_t request = ARG(0), listener = ARG(1), save_id = ARG(3), reader_va = 0;
    char path[SAVE_PATH_CAP];
    pthread_mutex_lock(&g_save_mu);
    int found = find_save_path(save_id, path, sizeof path);
    save_reader *r = found ? new_reader(path, &reader_va) : NULL;
    uint32_t status = r ? 0u : 1u;
    pthread_mutex_unlock(&g_save_mu);
    TM_INFO("Orbit R2: GetSavegameReader request=%u listener=%08X extra=%u saveId=%08X found=%d reader=%08X status=%u",
            request, listener, ARG(2), save_id, found, reader_va, status);
    call_listener3(listener, request, status, reader_va);
    RET(0, 4);
}

static void shim_SavegameInfo_GetSize(void) {
    RET(g_ecx ? rd32(g_ecx + 4) : 0, 0);
}
static void shim_SavegameInfo_GetSavegameId(void) {
    RET(g_ecx ? rd32(g_ecx) : 0, 0);
}
static void shim_SavegameInfo_GetName(void) {
    RET(g_ecx ? rd32(g_ecx + 8) : empty_wide(), 0);
}

static void shim_SavegameWriter_SetName(void) {
    pthread_mutex_lock(&g_save_mu);
    save_writer *w = find_writer(g_ecx);
    char wide_name[SAVE_NAME_CAP * 2];
    char name[SAVE_NAME_CAP];
    tm_w2u(ARG(0), wide_name, sizeof wide_name);
    safe_save_name(wide_name, name, sizeof name);
    if (w) {
        snprintf(w->final_name, sizeof w->final_name, "%s", name);
        TM_INFO("Orbit R2: SavegameWriter::SetName writer=%08X name=%s", g_ecx, w->final_name);
        pthread_mutex_unlock(&g_save_mu);
        RET(1, 1);
    }
    TM_WARN("Orbit R2: SavegameWriter::SetName for unknown writer=%08X name=%s", g_ecx, name);
    pthread_mutex_unlock(&g_save_mu);
    RET(0, 1);
}

static void shim_SavegameWriter_Write(void) {
    uint32_t request = ARG(0), listener = ARG(1), data = ARG(2), size = ARG(3);
    pthread_mutex_lock(&g_save_mu);
    save_writer *w = find_writer(g_ecx);
    uint32_t written = 0;
    if (w && w->fp && !w->failed && (data || size == 0)) {
        size_t n = size ? fwrite(G2H(data), 1, size, w->fp) : 0;
        if (n == size && fflush(w->fp) == 0) written = (uint32_t)n;
        else w->failed = 1;
    } else if (w) {
        w->failed = 1;
    }
    TM_INFO("Orbit R2: SavegameWriter::Write writer=%08X request=%u listener=%08X data=%08X size=%u written=%u",
            g_ecx, request, listener, data, size, written);
    pthread_mutex_unlock(&g_save_mu);
    call_listener2(listener, request, written);
    RET(0, 4);
}

static void shim_SavegameWriter_Close(void) {
    uint32_t guest = g_ecx;
    pthread_mutex_lock(&g_save_mu);
    save_writer *w = find_writer(guest);
    int success = ARG(0) != 0;
    if (w) {
        if (w->fp) {
            fflush(w->fp);
            fsync(fileno(w->fp));
            fclose(w->fp);
            w->fp = NULL;
        }
        char dir[SAVE_PATH_CAP], final_path[SAVE_PATH_CAP];
        get_save_dir(dir, sizeof dir);
        if (!w->final_name[0]) snprintf(w->final_name, sizeof w->final_name, "save_%08x.sav", guest);
        snprintf(final_path, sizeof final_path, "%s/%s", dir, w->final_name);
        if (success && !w->failed && rename(w->temp_path, final_path) == 0) {
            TM_INFO("Orbit R2: SavegameWriter::Close committed %s", final_path);
        } else {
            unlink(w->temp_path);
            TM_WARN("Orbit R2: SavegameWriter::Close discarded writer=%08X success=%d failed=%d name=%s",
                    guest, success, w->failed, w->final_name);
        }
        tm_gfree(w->guest);
        memset(w, 0, sizeof *w);
    } else {
        TM_WARN("Orbit R2: SavegameWriter::Close unknown writer=%08X", guest);
    }
    pthread_mutex_unlock(&g_save_mu);
    RET(0, 1);
}

static void shim_SavegameReader_Read(void) {
    uint32_t request = ARG(0), listener = ARG(1), offset = ARG(2), data = ARG(3), size = ARG(4);
    pthread_mutex_lock(&g_save_mu);
    save_reader *r = find_reader(g_ecx);
    uint32_t bytes_read = 0;
    if (r && r->fp && data && size && offset <= r->size) {
        if (fseek(r->fp, (long)offset, SEEK_SET) == 0) {
            uint32_t remaining = r->size - offset;
            uint32_t want = size < remaining ? size : remaining;
            if (want) bytes_read = (uint32_t)fread(G2H(data), 1, want, r->fp);
        }
    }
    TM_INFO("Orbit R2: SavegameReader::Read reader=%08X request=%u listener=%08X offset=%u data=%08X size=%u read=%u",
            g_ecx, request, listener, offset, data, size, bytes_read);
    pthread_mutex_unlock(&g_save_mu);
    call_listener2(listener, request, bytes_read);
    RET(0, 5);
}

static void shim_SavegameReader_Close(void) {
    uint32_t guest = g_ecx;
    pthread_mutex_lock(&g_save_mu);
    save_reader *r = find_reader(guest);
    if (r) {
        if (r->fp) fclose(r->fp);
        TM_INFO("Orbit R2: SavegameReader::Close reader=%08X", guest);
        tm_gfree(r->guest);
        memset(r, 0, sizeof *r);
    } else {
        TM_WARN("Orbit R2: SavegameReader::Close unknown reader=%08X", guest);
    }
    pthread_mutex_unlock(&g_save_mu);
    RET(0, 0);
}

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
