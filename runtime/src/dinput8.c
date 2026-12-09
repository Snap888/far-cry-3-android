/*
 * dinput8.c - DirectInput8 over the guest COM bridge.
 *
 * Enough of IDirectInput8 / IDirectInputDevice8 for the engine's input system.
 * The keyboard reports the platform key state (input.c), immediate and
 * buffered; the mouse reports the touch screen / mouse (input.c). Controller 0 (input.c, XInput
 * layout) is also enumerated as a DirectInput game controller the way Windows presents an
 * Xbox 360 pad ("Controller (XBOX 360 For Windows)", VID 045E PID 028E): X/Y left stick,
 * Rx/Ry right stick, Z both triggers, 10 buttons, the D-pad as POV 0. Assassin's Creed finds
 * its gamepad this way and never polls XInput on its own.
 */
#define _GNU_SOURCE
#include "tmrt.h"
#include "tmcom.h"
#include <stdlib.h>
#include <string.h>

#define S_OK 0u
#define DI_OK 0u
#define E_NOTIMPL 0x80004001u
#define DIERR_INPUTLOST 0x8007001Eu
#define DIERR_NOTACQUIRED 0x8007001Cu

enum { DEV_KEYBOARD = 1, DEV_MOUSE = 2, DEV_JOYSTICK = 3 };

static tm_com_class c_di, c_dev;
/* joystick data format: one entry per DIOBJECTDATAFORMAT the game asked for */
enum { J_X, J_Y, J_Z, J_RX, J_RY, J_RZ, J_SL0, J_SL1, J_BTN = 16, J_POV = 64 };
typedef struct { uint32_t ofs; int what; } JoyObj;
typedef struct { int kind; int acquired; uint32_t fmt_size; uint32_t data_size; int nobj; JoyObj obj[160]; int32_t lo[8], hi[8]; int wide; } DevState;
static const uint8_t JOY_GUID_INSTANCE[16] = { 0x01, 0x00, 0xC0, 0xAC, 0x5E, 0x04, 0x8E, 0x02, 0x41, 0x43, 0x52, 0x45, 0x43, 0x4F, 0x4D, 0x50 };
static const uint8_t JOY_GUID_PRODUCT[16]  = { 0x5E, 0x04, 0x8E, 0x02, 0, 0, 0, 0, 0, 0, 0x50, 0x49, 0x44, 0x56, 0x49, 0x44 };   /* PIDVID */
#define JOY_NAME "Controller (XBOX 360 For Windows)"
int tm_input_pad_get_slot(int i, uint8_t *p);

/* DIDEVICEINSTANCE{A,W}: dwSize, guidInstance, guidProduct, dwDevType, tszInstanceName[260],
 * tszProductName[260], guidFFDriver, wUsagePage, wUsage (580 bytes ANSI, 1100 wide) */
static void fill_instance(uint32_t p, int wide) {
    uint32_t size = wide ? 1100 : 580;
    memset(G2H(p + 4), 0, size - 4);
    memcpy(G2H(p + 4), JOY_GUID_INSTANCE, 16); memcpy(G2H(p + 20), JOY_GUID_PRODUCT, 16);
    wr32(p + 36, 0x00010215u);            /* DI8DEVTYPE_GAMEPAD | STANDARD subtype | DIDEVTYPE_HID */
    if (wide) { tm_u2w(JOY_NAME, p + 40, 260); tm_u2w(JOY_NAME, p + 560, 260); wr16(p + 1096, 1); wr16(p + 1098, 5); }
    else { snprintf((char *)G2H(p + 40), 260, "%s", JOY_NAME); snprintf((char *)G2H(p + 300), 260, "%s", JOY_NAME); wr16(p + 576, 1); wr16(p + 578, 5); }
}
static int axis_of_guid(uint32_t g) {
    if (!g) return -1;
    switch (rd32(g)) {
    case 0xA36D02E0u: return J_X; case 0xA36D02E1u: return J_Y; case 0xA36D02E2u: return J_Z;
    case 0xA36D02F4u: return J_RX; case 0xA36D02F5u: return J_RY; case 0xA36D02E3u: return J_RZ;
    case 0xA36D02E4u: return J_SL0; default: return -2;
    }
}
static void joy_format(DevState *d, uint32_t f) {
    uint32_t osz = rd32(f + 4), n = rd32(f + 16), objs = rd32(f + 20);
    int next_axis = 0, next_btn = 0, next_pov = 0, axes_used = 0;
    d->nobj = 0; d->data_size = rd32(f + 12);
    for (int i = 0; i < 8; i++) { d->lo[i] = 0; d->hi[i] = 65535; }
    for (uint32_t i = 0; i < n && d->nobj < 160; i++) {
        uint32_t o = objs + i * (osz ? osz : 16), g = rd32(o), ofs = rd32(o + 4), type = rd32(o + 8);
        uint32_t inst = (type >> 8) & 0xFFFF; int any = inst == 0xFFFF;
        int what = -1;
        if (type & 0x3) {                                 /* DIDFT_AXIS (ABSAXIS|RELAXIS) */
            int a = axis_of_guid(g);
            if (a == -1) { if (any) { while (next_axis < 8 && (axes_used & (1 << next_axis))) next_axis++; a = next_axis < 8 ? next_axis : -2; } else a = inst < 8 ? (int)inst : -2; }
            if (a >= 0 && !(axes_used & (1 << a))) { axes_used |= 1 << a; what = a; }
        } else if (type & 0xC) {                          /* DIDFT_BUTTON (PSH|TGL) */
            int b = any ? next_btn++ : (int)inst;
            if (b < 10) what = J_BTN + b;
        } else if (type & 0x10) {                         /* DIDFT_POV */
            int pv = any ? next_pov++ : (int)inst;
            if (pv == 0) what = J_POV;
        }
        if (what >= 0) { d->obj[d->nobj].ofs = ofs; d->obj[d->nobj].what = what; d->nobj++; }
    }
    TM_INFO("DirectInput8 gamepad data format: %u bytes, %u objects, %d mapped", d->data_size, n, d->nobj);
}
static int32_t scale_axis(DevState *d, int a, int v /* -32768..32767 */) {
    int64_t lo = d->lo[a], hi = d->hi[a];
    return (int32_t)(lo + ((int64_t)v + 32768) * (hi - lo) / 65535);
}
static void joy_state(DevState *d, uint8_t *out, uint32_t cb) {
    uint8_t x[16]; memset(x, 0, sizeof x);
    tm_input_pad_get_slot(0, x);
    uint16_t buttons; int16_t lx, ly, rx, ry; memcpy(&buttons, x + 4, 2); memcpy(&lx, x + 8, 2); memcpy(&ly, x + 10, 2); memcpy(&rx, x + 12, 2); memcpy(&ry, x + 14, 2);
    uint8_t lt = x[6], rt = x[7];
    static const uint16_t btn_bits[10] = { 0x1000, 0x2000, 0x4000, 0x8000, 0x0100, 0x0200, 0x0020, 0x0010, 0x0040, 0x0080 };
    for (int i = 0; i < d->nobj; i++) {
        uint32_t ofs = d->obj[i].ofs; int w = d->obj[i].what;
        if (w >= J_BTN && w < J_POV) { if (ofs < cb) out[ofs] = (buttons & btn_bits[w - J_BTN]) ? 0x80 : 0; continue; }
        if (ofs + 4 > cb) continue;
        int32_t v;
        if (w == J_POV) {
            int up = buttons & 1, dn = buttons & 2, lf = buttons & 4, rg = buttons & 8;
            v = up && rg ? 4500 : rg && dn ? 13500 : dn && lf ? 22500 : lf && up ? 31500 : up ? 0 : rg ? 9000 : dn ? 18000 : lf ? 27000 : -1;
        } else {
            int s = 0;
            switch (w) {
            case J_X: s = lx; break; case J_Y: s = -1 - ly; break;               /* DirectInput Y grows downwards */
            case J_RX: s = rx; break; case J_RY: s = -1 - ry; break;
            case J_Z: s = ((int)lt - (int)rt) * 128; if (s > 32767) s = 32767; break;   /* LT -> max, RT -> min */
            default: s = 0;
            }
            v = scale_axis(d, w, s);
        }
        memcpy(out + ofs, &v, 4);
    }
}

/* ---- IDirectInputDevice8 ---- */
static void dev_qi(void) { if (ARG(2)) wr32(ARG(2), ARG(0)); RET(S_OK, 3); }
static void dev_addref(void) { RET(tm_com_addref(ARG(0)), 1); }
static void dev_release(void) {
    RET(tm_com_release(ARG(0), free), 1);
}
static void dev_GetCapabilities(void) {
    uint32_t p = ARG(1); DevState *d = tm_com_host(ARG(0));
    if (p && d) {
        /* DIDEVCAPS: dwSize, dwFlags, dwDevType, dwAxes, dwButtons, dwPOVs, ... */
        wr32(p + 4, 0x00000001);                      /* DIDC_ATTACHED */
        wr32(p + 8, d->kind);
        wr32(p + 8, d->kind == DEV_JOYSTICK ? 0x00010215u : (uint32_t)d->kind);
        wr32(p + 12, d->kind == DEV_MOUSE ? 3 : d->kind == DEV_JOYSTICK ? 5 : 0);   /* axes */
        wr32(p + 16, d->kind == DEV_KEYBOARD ? 256 : d->kind == DEV_MOUSE ? 8 : d->kind == DEV_JOYSTICK ? 10 : 0);
        wr32(p + 20, d->kind == DEV_JOYSTICK ? 1 : 0);
    }
    RET(DI_OK, 2);
}
static void dev_EnumObjects(void) { RET(DI_OK, 4); }
/* properties: rguidProp is a small integer (MAKEDIPROP); DIPROPHEADER { dwSize, dwHeaderSize, dwObj, dwHow } */
static int prop_axis(DevState *d, uint32_t ph) {
    uint32_t how = rd32(ph + 12), obj = rd32(ph + 8);
    if (how == 1) { for (int i = 0; i < d->nobj; i++) if (d->obj[i].ofs == obj && d->obj[i].what < 8) return d->obj[i].what; return -1; }  /* DIPH_BYOFFSET */
    return -2;                                                                                                               /* device / by id: all axes */
}
static void dev_GetProperty(void) {
    DevState *d = tm_com_host(ARG(0)); uint32_t id = ARG(1), ph = ARG(2);
    if (!d || d->kind != DEV_JOYSTICK || !ph) RET(S_OK, 3);
    switch (id) {
    case 4: { int a = prop_axis(d, ph); int i = a >= 0 ? a : 0; wr32(ph + 16, (uint32_t)d->lo[i]); wr32(ph + 20, (uint32_t)d->hi[i]); RET(DI_OK, 3); }   /* DIPROP_RANGE */
    case 24: wr32(ph + 16, 0x028E045Eu); RET(DI_OK, 3);                                                  /* DIPROP_VIDPID */
    case 12: memset(G2H(ph + 16), 0, 16); tm_u2w("\\?\HID#VID_045E&PID_028E&IG_00#1&2d595ca7&0&0000#{4d1e55b2-f16f-11cf-88cb-001111000030}", ph + 32, 260); RET(DI_OK, 3);   /* DIPROP_GUIDANDPATH */
    case 19: case 20: tm_u2w(JOY_NAME, ph + 16, 260); RET(DI_OK, 3);                                     /* PRODUCTNAME / INSTANCENAME */
    case 16: wr32(ph + 16, 0); RET(DI_OK, 3);                                                             /* DIPROP_JOYSTICKID */
    default: RET(0x80070002u, 3);                                                                         /* DIERR_UNSUPPORTED-ish */
    }
}
static void dev_SetProperty(void) {
    DevState *d = tm_com_host(ARG(0)); uint32_t id = ARG(1), ph = ARG(2);
    if (d && d->kind == DEV_JOYSTICK && ph && id == 4) {                                                  /* DIPROP_RANGE */
        int a = prop_axis(d, ph); int32_t lo = (int32_t)rd32(ph + 16), hi = (int32_t)rd32(ph + 20);
        for (int i = 0; i < 8; i++) if (a == -2 || a == i) { d->lo[i] = lo; d->hi[i] = hi; }
        TM_INFO("DirectInput8 gamepad axis range %d..%d (axis %d)", lo, hi, a);
    }
    RET(DI_OK, 3);
}
static void dev_Acquire(void) { DevState *d = tm_com_host(ARG(0)); if (d) d->acquired = 1; RET(DI_OK, 1); }
static void dev_Unacquire(void) { DevState *d = tm_com_host(ARG(0)); if (d) d->acquired = 0; RET(DI_OK, 1); }
static uint32_t g_reads[4][2];      /* per device kind: GetDeviceState, GetDeviceData (TM_MOUSE_LOG) */
static void read_note(int kind, int which) {
    static int on = -1; static uint64_t t0;
    if (on < 0) { const char *e = getenv("TM_MOUSE_LOG"); on = e && *e && *e != '0'; }
    if (!on || kind < 0 || kind > 3) return;
    g_reads[kind][which]++;
    uint64_t now = tm_now_ns();
    if (!t0) t0 = now;
    if (now - t0 > 5000000000ull) {
        TM_INFO("DirectInput8 reads in 5 s: keyboard state %u data %u, mouse state %u data %u", g_reads[1][0], g_reads[1][1], g_reads[2][0], g_reads[2][1]);
        memset(g_reads, 0, sizeof g_reads); t0 = now;
    }
}
static void dev_GetDeviceState(void) {
    uint32_t cb = ARG(1), buf = ARG(2);
    DevState *d = tm_com_host(ARG(0));
    if (d) read_note(d->kind, 0);
    if (!d || !d->acquired) RET(DIERR_NOTACQUIRED, 3);
    if (buf && cb) {
        memset(G2H(buf), 0, cb);
        if (d->kind == DEV_KEYBOARD) tm_input_kbd_state(G2H(buf), cb);
        else if (d->kind == DEV_MOUSE) tm_input_mouse_state(G2H(buf), cb);
        else if (d->kind == DEV_JOYSTICK) joy_state(d, G2H(buf), cb);
    }
    RET(DI_OK, 3);
}
static void dev_GetDeviceData(void) {
    /* (this, cbObjectData, rgdod, pdwInOut, dwFlags): 5 stack slots.
     * DIDEVICEOBJECTDATA = { dwOfs, dwData, dwTimeStamp, dwSequence[, uAppData] }.
     * rgdod == NULL only counts (and, without DIGDD_PEEK, flushes). */
    uint32_t cb = ARG(1), out = ARG(2), pcount = ARG(3), flags = ARG(4);
    DevState *d = tm_com_host(ARG(0));
    if (d) read_note(d->kind, 1);
    uint32_t want = pcount ? rd32(pcount) : 0, got = 0;
    if (d && d->kind == DEV_KEYBOARD && pcount) {
        enum { MAXEV = 64 };
        uint32_t dik[MAXEV], data[MAXEV], tim[MAXEV], seq[MAXEV];
        int max = want > MAXEV ? MAXEV : (int)want;
        if (!out) got = (uint32_t)tm_input_kbd_events(NULL, NULL, NULL, NULL, max, !(flags & 1));
        else {
            got = (uint32_t)tm_input_kbd_events(dik, data, tim, seq, max, !(flags & 1));
            for (uint32_t i = 0; i < got && cb >= 16; i++) {
                uint32_t e = out + i * cb;
                wr32(e, dik[i]); wr32(e + 4, data[i]); wr32(e + 8, tim[i]); wr32(e + 12, seq[i]);
                if (cb >= 20) wr32(e + 16, 0);
            }
        }
    }
    if (d && d->kind == DEV_MOUSE && pcount) {
        enum { MAXEV = 64 };
        uint32_t ofs[MAXEV], data[MAXEV], tim[MAXEV], seq[MAXEV];
        int max = want > MAXEV ? MAXEV : (int)want;
        if (!out) got = (uint32_t)tm_input_mouse_events(NULL, NULL, NULL, NULL, max, !(flags & 1));
        else {
            got = (uint32_t)tm_input_mouse_events(ofs, data, tim, seq, max, !(flags & 1));
            static int mlog = -1;
            if (mlog < 0) { const char *e = getenv("TM_MOUSE_LOG"); mlog = e && *e && *e != '0'; }
            for (uint32_t i = 0; mlog && i < got; i++)
                if (ofs[i] >= 12) TM_INFO("DirectInput8 mouse event to the game: ofs %u data %X time %u seq %u (cb %u, want %u, flags %X)", ofs[i], data[i], tim[i], seq[i], cb, want, flags);
            for (uint32_t i = 0; i < got && cb >= 16; i++) {
                uint32_t e = out + i * cb;
                wr32(e, ofs[i]); wr32(e + 4, data[i]); wr32(e + 8, tim[i]); wr32(e + 12, seq[i]);
                if (cb >= 20) wr32(e + 16, 0);
            }
        }
    }
    if (pcount) wr32(pcount, got);
    RET(DI_OK, 5);
}
static void dev_SetDataFormat(void) {
    DevState *d = tm_com_host(ARG(0));
    uint32_t f = ARG(1);
    if (d && f) {
        d->fmt_size = rd32(f + 4);
        /* DIDATAFORMAT { dwSize, dwObjSize, dwFlags, dwDataSize, dwNumObjs, rgodf }
         * DIOBJECTDATAFORMAT { pguid, dwOfs, dwType, dwFlags } */
        uint32_t datasize = rd32(f + 12), n = rd32(f + 16), objs = rd32(f + 20), osz = rd32(f + 4);
        TM_INFO("DirectInput8 SetDataFormat kind %d: flags %X, data %u bytes, %u objects", d->kind, rd32(f + 8), datasize, n);
        if (d->kind == DEV_JOYSTICK) joy_format(d, f);
        if (d->kind == DEV_MOUSE)
            for (uint32_t i = 0; i < n && i < 12 && objs; i++) {
                uint32_t o = objs + i * (osz ? osz : 16), g = rd32(o);
                TM_INFO("  object %u: guid %08X ofs %u type %08X flags %X", i, g ? rd32(g) : 0, rd32(o + 4), rd32(o + 8), rd32(o + 12));
            }
    }
    RET(DI_OK, 2);
}
static void dev_SetEventNotification(void) { RET(DI_OK, 2); }
static void dev_SetCooperativeLevel(void) { RET(DI_OK, 3); }
static void dev_GetObjectInfo(void) { RET(E_NOTIMPL, 4); }
static void dev_GetDeviceInfo(void) {
    DevState *d = tm_com_host(ARG(0)); uint32_t p = ARG(1);
    if (d && d->kind == DEV_JOYSTICK && p) fill_instance(p, rd32(p) == 1100);
    RET(DI_OK, 2);
}
static void dev_Poll(void) { DevState *d = tm_com_host(ARG(0)); RET(d && d->acquired ? DI_OK : DIERR_NOTACQUIRED, 1); }
/* Generic returns. The count is the method's stack slots INCLUDING this
 * (stdcall): a wrong count shifts the guest stack by 4 bytes per missing slot. */
static void dev_ret_ok2(void) { RET(DI_OK, 2); }
static void dev_ret_ok3(void) { RET(DI_OK, 3); }
static void dev_ret_ok4(void) { RET(DI_OK, 4); }
static void dev_ret_ok5(void) { RET(DI_OK, 5); }
static void dev_ret_ni3(void) { RET(E_NOTIMPL, 3); }
static void dev_ret_ni5(void) { RET(E_NOTIMPL, 5); }
static tm_shim_fn dev_methods[] = {
    dev_qi, dev_addref, dev_release,
    dev_GetCapabilities, dev_EnumObjects, dev_GetProperty, dev_SetProperty, dev_Acquire, dev_Unacquire,
    dev_GetDeviceState, dev_GetDeviceData, dev_SetDataFormat, dev_SetEventNotification, dev_SetCooperativeLevel,
    dev_GetObjectInfo, dev_GetDeviceInfo,
    dev_ret_ok3 /*RunControlPanel(this,hwnd,flags)*/,
    dev_ret_ok4 /*Initialize(this,hinst,version,rguid)*/,
    dev_ret_ni5 /*CreateEffect(this,rguid,lpeff,ppdeff,punkOuter)*/,
    dev_ret_ok4 /*EnumEffects(this,cb,ref,type)*/,
    dev_ret_ni3 /*GetEffectInfo(this,pdei,rguid)*/,
    dev_ret_ok2 /*GetForceFeedbackState(this,out)*/,
    dev_ret_ok2 /*SendForceFeedbackCommand(this,flags)*/,
    dev_ret_ok4 /*EnumCreatedEffectObjects(this,cb,ref,fl)*/,
    dev_ret_ok2 /*Escape(this,pesc)*/,
    dev_Poll,
    dev_ret_ok5 /*SendDeviceData(this,cb,rgdod,pdwInOut,fl)*/,
    dev_ret_ok5 /*EnumEffectsInFile(this,file,cb,ref,flags)*/,
    dev_ret_ok5 /*WriteEffectToFile(this,file,entries,rgeft,flags)*/,
    dev_ret_ok4 /*BuildActionMap(this,lpdiaf,user,flags)*/,
    dev_ret_ok4 /*SetActionMap(this,lpdiaf,user,flags)*/,
    dev_ret_ok2 /*GetImageInfo(this,hdr)*/ };

/* ---- IDirectInput8 ---- */
static void di_qi(void) { if (ARG(2)) wr32(ARG(2), ARG(0)); RET(S_OK, 3); }
static void di_addref(void) { RET(tm_com_addref(ARG(0)), 1); }
static void di_release(void) { RET(tm_com_release(ARG(0), free), 1); }
static void di_CreateDevice(void) {
    /* (this, REFGUID rguid, LPDIRECTINPUTDEVICE8* out, punkOuter). The GUID's
     * first dword distinguishes the system keyboard/mouse (GUID_SysKeyboard /
     * GUID_SysMouse); anything else is treated as a joystick. */
    uint32_t guid = ARG(1), out = ARG(2);
    int kind = DEV_JOYSTICK;
    if (guid) {
        uint32_t d1 = rd32(guid);
        if (d1 == 0x6F1D2B61u) kind = DEV_KEYBOARD;   /* GUID_SysKeyboard */
        else if (d1 == 0x6F1D2B60u) kind = DEV_MOUSE; /* GUID_SysMouse */
    }
    DevState *d = calloc(1, sizeof *d); d->kind = kind;
    for (int i = 0; i < 8; i++) { d->lo[i] = 0; d->hi[i] = 65535; }
    uint32_t obj = tm_com_new(&c_dev, d);
    if (out) wr32(out, obj);
    TM_INFO("DirectInput8 CreateDevice kind %d -> %08X", kind, obj);
    RET(DI_OK, 4);
}
/* EnumDevices(this, dwDevType, callback, pvRef, dwFlags): the controller of slot 0, when one is
 * connected, for "all devices" and the game-controller class/types. */
static int g_di_wide;
static void di_EnumDevices(void) {
    uint32_t type = ARG(1), cb = ARG(2), ref = ARG(3);
    uint8_t st[16];
    int want = type == 0 || type == 4 || (type & 0xFF) == 0x14 || (type & 0xFF) == 0x15;   /* ALL, GAMECTRL, JOYSTICK, GAMEPAD */
    int have = tm_input_pad_get_slot(0, st);
    TM_INFO("DirectInput8 EnumDevices(type %X, flags %X): gamepad %s", type, ARG(4), want && have ? "reported" : "not reported");
    if (want && have && cb) {
        uint32_t p = tm_galloc(1100);
        wr32(p, g_di_wide ? 1100 : 580);
        fill_instance(p, g_di_wide);
        tm_call_guest(cb, 2, p, ref);
        tm_gfree(p);
    }
    RET(DI_OK, 5);
}
static void di_GetDeviceStatus(void) { RET(S_OK, 2); }
static void di_RunControlPanel(void) { RET(DI_OK, 3); }
static void di_Initialize(void) { RET(DI_OK, 3); }
static void di_FindDevice(void) { RET(S_OK, 4); }
static void di_ret_ok5(void) { RET(DI_OK, 5); }
static void di_ret_ok6(void) { RET(DI_OK, 6); }
static tm_shim_fn di_methods[] = {
    di_qi, di_addref, di_release,
    di_CreateDevice, di_EnumDevices, di_GetDeviceStatus, di_RunControlPanel, di_Initialize, di_FindDevice,
    di_ret_ok6 /*EnumDevicesBySemantics*/, di_ret_ok5 /*ConfigureDevices(this,cb,params,flags,ref)*/ };

static void shim_DirectInput8Create(void) {
    /* (hinst, version, riid, ppvOut, punkOuter) */
    uint32_t out = ARG(3);
    g_di_wide = ARG(2) && rd32(ARG(2)) == 0xBF798031u;      /* IID_IDirectInput8W */
    uint32_t obj = tm_com_new(&c_di, NULL);
    if (out) wr32(out, obj);
    TM_INFO("DirectInput8Create -> %08X", obj);
    RET(S_OK, 5);
}

/* XInput: pads 0..3 come from the platform layer (input.c); a slot without a controller
 * answers ERROR_DEVICE_NOT_CONNECTED (1167). */
static void shim_XInputGetState(void) {
    /* (dwUserIndex, XINPUT_STATE*) */
    if (ARG(1)) memset(G2H(ARG(1)), 0, 16);
    if (ARG(0) < 4 && ARG(1) && tm_input_pad_get_slot((int)ARG(0), G2H(ARG(1)))) {
        RET(0, 2);
    }
    RET(1167, 2);
}
static void shim_XInputSetState(void) {
    /* (dwUserIndex, XINPUT_VIBRATION* {WORD wLeftMotorSpeed, wRightMotorSpeed}) */
    uint8_t st[16];
    if (ARG(0) >= 4 || !tm_input_pad_get_slot((int)ARG(0), st)) RET(1167, 2);
    if (ARG(1)) tm_input_rumble((int)ARG(0), rd16(ARG(1)), rd16(ARG(1) + 2));
    RET(0, 2);
}

/* XInputGetCapabilities(index, flags, XINPUT_CAPABILITIES*): a standard gamepad */
static void shim_XInputGetCapabilities(void) {
    { static uint32_t n; if (n++ < 4) TM_INFO("XInputGetCapabilities(%u, %X) from %08X", ARG(0), ARG(1), g_cur_func); }
    uint8_t st[16];
    if (ARG(0) >= 4 || !tm_input_pad_get_slot((int)ARG(0), st)) RET(1167, 3);
    uint32_t c = ARG(2);
    if (c) { memset(G2H(c), 0, 20); wr8(c, 1); wr8(c + 1, 1); wr16(c + 4, 0xF3FF); wr8(c + 6, 255); wr8(c + 7, 255);
             wr16(c + 8, 0x7FC0); wr16(c + 10, 0x7FC0); wr16(c + 12, 0x7FC0); wr16(c + 14, 0x7FC0); wr16(c + 16, 0xFFFF); wr16(c + 18, 0xFFFF); }
    RET(0, 3);
}
static const tm_shim_def di_shims[] = {
    TM_SHIM("dinput8.dll", DirectInput8Create),
    TM_SHIM("xinput9_1_0.dll", XInputGetState), TM_SHIM("xinput9_1_0.dll", XInputSetState),
    /* xinput1_3.dll is imported by ordinal: 2 XInputGetState, 3 XInputSetState, 4 XInputGetCapabilities */
    { "xinput1_3.dll", "#2", shim_XInputGetState }, { "xinput1_3.dll", "#3", shim_XInputSetState },
    { "xinput1_3.dll", "#4", shim_XInputGetCapabilities },
    { "xinput1_3.dll", "XInputGetState", shim_XInputGetState }, { "xinput1_3.dll", "XInputSetState", shim_XInputSetState },
    { "xinput1_3.dll", "XInputGetCapabilities", shim_XInputGetCapabilities },
};
void tm_dinput8_register(void) {
    c_di = (tm_com_class){ "IDirectInput8", (int)(sizeof di_methods / sizeof di_methods[0]), di_methods, NULL, 0x44493800, 0 };
    c_dev = (tm_com_class){ "IDirectInputDevice8", (int)(sizeof dev_methods / sizeof dev_methods[0]), dev_methods, NULL, 0x44494400, 0 };
    tm_register_shims(di_shims, sizeof di_shims / sizeof di_shims[0]);
    tm_input_init();
}
