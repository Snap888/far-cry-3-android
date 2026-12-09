/* shims_all.c - register every shim module for Far Cry 2. */
#include "tmrt.h"
void tm_k32_core_register(void);
void tm_k32_str_register(void);
void tm_k32_file_register(void);
void tm_misc_register(void);
void tm_dinput8_register(void);
void tm_net_register(void);
void ac_win32_register(void);
void ac2_win32_register(void);
void ac_d3d9_register(void);
void ac_d3dx9_register(void);
void ac_dsound_register(void);
void ac_bink_register(void);
void fc2_msvcrt_register(void);
void fc2_msvcp80_register(void);
void fc2_d3dx9_register(void);
void fc2_win32_register(void);
void fc3_uplay_register(void);
void fc3_orbit_r2_register(void);
void fc3_win32_extra_register(void);

void tm_shims_register_all(void) {
    tm_k32_core_register();
    tm_k32_str_register();
    tm_k32_file_register();
    tm_misc_register();
    tm_dinput8_register();
    tm_net_register();
    ac_win32_register();
    ac2_win32_register();
    ac_d3d9_register();
    ac_d3dx9_register();
    ac_dsound_register();
    ac_bink_register();
    fc2_msvcrt_register();
    fc2_msvcp80_register();
    fc2_d3dx9_register();
    fc2_win32_register();
    fc3_uplay_register();
    fc3_orbit_r2_register();
    fc3_win32_extra_register();
}
