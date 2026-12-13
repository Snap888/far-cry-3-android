/*
 * d3d9_glue.cpp - connects the D3D9 guest COM bridge (d3d9_bridge.cpp, DXVK native) to the
 * recompiled game: d3d9.dll!Direct3DCreate9 and one runtime shim per (interface, method)
 * that the guest vtables point at. A guest `call [vtbl+N]` lands in thunk<K,M>, which reads
 * the stdcall frame from the guest stack and pops it after the bridge returns.
 */
#include <cstdint>
#include <cstdio>
#include <cstdarg>
#include <cstring>
#include <cstdlib>
#include <exception>
#include <utility>
#include <string>
#include <array>
#include <map>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <thread>
#include <mutex>
#include <condition_variable>
#include <time.h>
#ifdef __ANDROID__
#include <dlfcn.h>
#include <unistd.h>
#include <sys/syscall.h>
#endif
#include "d3d9_bridge.h"
#ifdef AC_LAZY_JIT
#include "ac_jit.h"
#endif
extern "C" {
#include "tmrt.h"
int tm_machine_held(void);
int32_t tm_main_os_tid(void);
}
static std::mutex g_d3d_bridge_mu;

static constexpr uint32_t kMethodBase = 0x7e000000u;
static constexpr uint32_t kKinds = 16, kMaxMethods = 119;
static constexpr uint32_t kSizes[kKinds] = {0, 17, 119, 22, 22, 17, 14, 14, 5, 5, 5, 6, 8, 10, 22, 11};
static const char* const kKindNames[kKinds] = {"?", "IDirect3D9", "IDirect3DDevice9", "IDirect3DTexture9",
    "IDirect3DCubeTexture9", "IDirect3DSurface9", "IDirect3DVertexBuffer9", "IDirect3DIndexBuffer9",
    "IDirect3DVertexShader9", "IDirect3DPixelShader9", "IDirect3DVertexDeclaration9", "IDirect3DStateBlock9",
    "IDirect3DQuery9", "IDirect3DSwapChain9", "IDirect3DVolumeTexture9", "IDirect3DVolume9"};

extern "C" void acBridgeLockStats(uint64_t* ns, uint64_t* bytesIn, uint64_t* bytesOut, uint32_t* locks, uint32_t* shadowLocks);
extern "C" bool acD3D9CanSkipBridgeLock(uint32_t kind, uint32_t method, uint32_t object);
extern "C" size_t acBridgeD3DProfileTake(uint32_t* methods, uint32_t* samples, uint64_t* ns, size_t capacity);
extern "C" void acBridgeD3DStateCacheStats(uint64_t* render, uint64_t* sampler, uint64_t* vs, uint64_t* ps);
extern "C" void acBridgeD3DObjectStateCacheStats(uint64_t* texture, uint64_t* stream);
extern "C" int acBridgeLog(int priority, const char* tag, const char* format, ...) {
    char line[1024];
    va_list ap; va_start(ap, format); vsnprintf(line, sizeof line, format, ap); va_end(ap);
    tm_log(priority >= 6 ? TM_LOG_ERR : priority == 5 ? TM_LOG_WARN : TM_LOG_INFO, "[%s] %s", tag, line);
    return 0;
}

/* Frame pacing and pause around Present (device method 17, swap chain method 3). */
extern "C" void dxvkFrameGenGetStats(uint64_t*, uint64_t*, uint64_t*, uint64_t*, uint32_t*);
extern "C" void dxvkFrameGenGetTiming(uint64_t*, uint64_t*, uint64_t*, uint64_t*, uint64_t*);
extern "C" void dxvkFrameGenGetGpuTiming(uint64_t*, uint64_t*, uint64_t*, uint64_t*, uint64_t*);
static std::atomic<uint32_t> g_presents{0};
static std::atomic<int> g_max_fps{0};
static std::mutex g_pause_mu;
static std::condition_variable g_pause_cv;
static bool g_paused = false;
/* Frame timing (every 5 s, AC_FRAME_LOG=0 turns it off): frames, time from the end of one Present
 * to the start of the next (the game's CPU work + all other D3D calls) and time inside Present
 * (DXVK submission + waiting for a swap-chain image / vsync). */
static uint64_t ft_now() { return (uint64_t)std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count(); }
/* CLOCK_THREAD_CPUTIME_ID excludes time when the game thread is descheduled or asleep.
 * Comparing it with wall time exposes CPU saturation versus hidden waits. */
static uint64_t ft_thread_cpu_now() {
    timespec ts{};
    return clock_gettime(CLOCK_THREAD_CPUTIME_ID, &ts) == 0
        ? uint64_t(ts.tv_sec) * 1000000000ull + uint64_t(ts.tv_nsec) : 0;
}
static uint64_t ft_prev_end, ft_start, ft_cpu, ft_present, ft_win_start;
static uint64_t ft_prev_thread_cpu_end, ft_thread_cpu, ft_machine_wait, ft_file_read;
static uint64_t ft_thread_cpu_delta;
static uint32_t ft_frames;
#ifdef __ANDROID__
/* Android ADPF (APerformanceHintManager, API 31+, resolved via dlsym so API 29 stays supported):
 * tells the SoC PowerHAL our frame budget (16.67 ms at 60 fps) and actual CPU work time per frame
 * so the governor boosts the Prime cluster instead of sitting at a low power cap. */
static void adpf_report(uint64_t work_ns, int target_fps) {
    struct APerformanceHintManager;
    struct APerformanceHintSession;
    using get_mgr_fn = APerformanceHintManager* (*)();
    using create_fn  = APerformanceHintSession* (*)(APerformanceHintManager*, const int32_t*, size_t, int64_t);
    using target_fn  = int (*)(APerformanceHintSession*, int64_t);
    using report_fn  = int (*)(APerformanceHintSession*, int64_t);
    static std::once_flag init_once;
    static APerformanceHintSession* sess = nullptr;
    static target_fn fn_target = nullptr;
    static report_fn fn_report = nullptr;
    static int64_t cur_target = 0;
    int64_t want = (target_fps > 0 && target_fps < 60) ? (1000000000ll / target_fps) : 16666666ll;
    std::call_once(init_once, [&] {
        auto get_mgr = reinterpret_cast<get_mgr_fn>(dlsym(RTLD_DEFAULT, "APerformanceHint_getManager"));
        auto create  = reinterpret_cast<create_fn>(dlsym(RTLD_DEFAULT, "APerformanceHint_createSession"));
        fn_target    = reinterpret_cast<target_fn>(dlsym(RTLD_DEFAULT, "APerformanceHint_updateTargetWorkDuration"));
        fn_report    = reinterpret_cast<report_fn>(dlsym(RTLD_DEFAULT, "APerformanceHint_reportActualWorkDuration"));
        if (!get_mgr || !create || !fn_report) {
            TM_INFO("ADPF unavailable: manager/create/report symbols missing (mgr=%d create=%d report=%d)",
                    get_mgr != nullptr, create != nullptr, fn_report != nullptr);
            return;
        }
        auto* mgr = get_mgr();
        if (!mgr) { TM_INFO("ADPF unavailable: performance hint manager is null"); return; }

        const int32_t renderTid = static_cast<int32_t>(syscall(SYS_gettid));
        const int32_t mainTid = tm_main_os_tid();
        int32_t tids[2] = { renderTid, mainTid };
        if (mainTid > 0 && mainTid != renderTid) {
            sess = create(mgr, tids, 2, want);
            if (sess) TM_INFO("ADPF session active for render+main threads (%d/%d)", renderTid, mainTid);
            else TM_WARN("ADPF createSession failed for render+main threads; retrying render thread");
        }
        if (!sess) {
            sess = create(mgr, &renderTid, 1, want);
            if (sess) TM_INFO("ADPF session active for render thread %d", renderTid);
            else TM_WARN("ADPF createSession failed for render thread; retrying main thread");
        }
        if (!sess && mainTid > 0 && mainTid != renderTid) {
            sess = create(mgr, &mainTid, 1, want);
            if (sess) TM_INFO("ADPF session active for main thread %d", mainTid);
        }
        cur_target = want;
        if (!sess) TM_WARN("ADPF unavailable: session creation failed for all thread sets");
    });
    if (!sess) return;
    if (fn_target && want != cur_target) { fn_target(sess, want); cur_target = want; }
    if (work_ns > 0 && work_ns < 500000000ull) fn_report(sess, static_cast<int64_t>(work_ns));
}
#endif
static void before_present() {
    ft_start = ft_now();
    const uint64_t threadCpu = ft_thread_cpu_now();
    ft_thread_cpu_delta = (threadCpu && ft_prev_thread_cpu_end && threadCpu >= ft_prev_thread_cpu_end)
        ? threadCpu - ft_prev_thread_cpu_end : 0;
    std::unique_lock<std::mutex> lk(g_pause_mu);
    if (!g_paused) return;
    int held = tm_machine_held();
    if (held) tm_machine_unlock();
    g_pause_cv.wait(lk, [] { return !g_paused; });
    lk.unlock();
    if (held) tm_machine_lock();
}
static void after_present() {
    g_presents.fetch_add(1, std::memory_order_relaxed);
    uint64_t last_cpu_ns = 0;
    {
        static int on = -1; if (on < 0) { const char* e = getenv("AC_FRAME_LOG"); on = !(e && *e == '0'); }
        uint64_t end = ft_now();
        if (ft_prev_end) {
            last_cpu_ns = (ft_start > ft_prev_end) ? (ft_start - ft_prev_end) : 0;
            ft_cpu += last_cpu_ns; ft_present += end - ft_start;
            ft_thread_cpu += ft_thread_cpu_delta;
            ft_machine_wait += tm_diag_take(0);
            ft_file_read += tm_diag_take(1);
            ft_frames++;
        }
        if (!ft_win_start) ft_win_start = end;
        if (on && end - ft_win_start >= 5000000000ull && ft_frames) {
            static bool profileStateLogged = false;
            if (!profileStateLogged) {
                const char* jitProfile = getenv("FC3_JIT_PROFILE");
                const char* d3dProfile = getenv("AC_D3D_PROFILE");
                TM_INFO("CPU profiling state: JIT=%s D3D9=%s",
                    jitProfile && *jitProfile == '1' ? "on" : "off",
                    d3dProfile && *d3dProfile == '1' ? "on" : "off");
                profileStateLogged = true;
            }
            double s = (end - ft_win_start) / 1e9;
            const double sourceFps = ft_frames / s;
            TM_INFO("frames: %.1f fps, game+D3D %.1f ms, Present %.1f ms per frame", sourceFps, ft_cpu / 1e6 / ft_frames, ft_present / 1e6 / ft_frames);
            TM_INFO("game thread CPU %.2f ms/frame, machine-lock wait %.3f ms/frame, file reads %.3f ms/frame",
                double(ft_thread_cpu) / 1e6 / ft_frames,
                double(ft_machine_wait) / 1e6 / ft_frames,
                double(ft_file_read) / 1e6 / ft_frames);
#ifdef AC_LAZY_JIT
            if (const char* profile = getenv("FC3_JIT_PROFILE"); profile && *profile == '1') {
                ac_jit_profile_entry hot[8]{};
                const size_t count = ac_jit_profile_take(hot, 8);
                if (count == 0) {
                    TM_INFO("Lazy JIT profile: no samples across host threads");
                } else {
                    TM_INFO("Lazy JIT hot guest functions (1/256 dispatches, inclusive thread CPU time):");
                    for (size_t i = 0; i < count; ++i) {
                        const double sampledMs = double(hot[i].total_ns) / 1e6;
                        const double averageUs = hot[i].samples ? double(hot[i].total_ns) / 1000.0 / hot[i].samples : 0.0;
                        const uint32_t moduleBase = tm_loaded_module_for_addr(hot[i].guest_va);
                        const char* moduleName = moduleBase ? tm_loaded_module_name(moduleBase) : nullptr;
                        const uint8_t* guestCode = static_cast<const uint8_t*>(G2H(hot[i].guest_va));
                        char codeBytes[64] = {};
                        size_t codePos = 0;
                        for (size_t b = 0; b < 16; ++b) {
                            codePos += static_cast<size_t>(snprintf(codeBytes + codePos, sizeof(codeBytes) - codePos,
                                "%s%02X", b ? " " : "", guestCode[b]));
                        }
                        if (moduleName) {
                            TM_INFO("JIT hot #%zu guest=0x%08X module=%s+0x%08X samples=%u sampled=%.2f ms avg=%.2f us bytes=%s",
                                i + 1, hot[i].guest_va, moduleName, hot[i].guest_va - moduleBase,
                                hot[i].samples, sampledMs, averageUs, codeBytes);
                        } else {
                            TM_INFO("JIT hot #%zu guest=0x%08X module=main/unknown samples=%u sampled=%.2f ms avg=%.2f us bytes=%s",
                                i + 1, hot[i].guest_va, hot[i].samples, sampledMs, averageUs, codeBytes);
                        }
                    }
                }
            }
#endif
            if (const char* fg = getenv("FC3_FRAMEGEN"); fg && *fg == '1') {
                uint64_t attempts = 0, generated = 0, primed = 0, unsupported = 0;
                uint32_t state = 0;
                dxvkFrameGenGetStats(&attempts, &generated, &primed, &unsupported, &state);
                static uint64_t lastGenerated = 0;
                const uint64_t generatedDelta = generated - lastGenerated;
                const double generatedFps = generatedDelta / s;
                lastGenerated = generated;
                const char* stateName = state == 3 ? "UNSUPPORTED" : state == 2 ? "ACTIVE" : state == 1 ? "PRIMING" : "IDLE";
                TM_INFO("FrameGen: state=%s source=%.1f fps generated=%.1f fps estimated-output=%.1f fps totals generated=%llu attempts=%llu primed=%llu unsupported=%llu",
                    stateName, sourceFps, generatedFps, sourceFps + generatedFps,
                    (unsigned long long)generated, (unsigned long long)attempts,
                    (unsigned long long)primed, (unsigned long long)unsupported);
                uint64_t motionNs = 0, consistencyNs = 0, reconstructNs = 0, copyNs = 0, totalNs = 0;
                dxvkFrameGenGetTiming(&motionNs, &consistencyNs, &reconstructNs, &copyNs, &totalNs);
                static uint64_t lastMotionNs = 0, lastConsistencyNs = 0;
                static uint64_t lastReconstructNs = 0, lastCopyNs = 0, lastTotalNs = 0;
                // Timings measure CPU time spent recording DXVK commands, not GPU execution.
                if (generatedDelta > 0) {
                    TM_INFO("FrameGen CPU-submit us/frame: motion=%.1f consistency=%.1f reconstruct=%.1f history-copy=%.1f total=%.1f",
                        double(motionNs - lastMotionNs) / 1000.0 / generatedDelta,
                        double(consistencyNs - lastConsistencyNs) / 1000.0 / generatedDelta,
                        double(reconstructNs - lastReconstructNs) / 1000.0 / generatedDelta,
                        double(copyNs - lastCopyNs) / 1000.0 / generatedDelta,
                        double(totalNs - lastTotalNs) / 1000.0 / generatedDelta);
                }
                lastMotionNs = motionNs; lastConsistencyNs = consistencyNs;
                lastReconstructNs = reconstructNs; lastCopyNs = copyNs; lastTotalNs = totalNs;
                uint64_t gpuMotionNs = 0, gpuConsistencyNs = 0, gpuReconstructNs = 0;
                uint64_t gpuCopyNs = 0, gpuSamples = 0;
                dxvkFrameGenGetGpuTiming(&gpuMotionNs, &gpuConsistencyNs, &gpuReconstructNs, &gpuCopyNs, &gpuSamples);
                static uint64_t lastGpuMotionNs = 0, lastGpuConsistencyNs = 0;
                static uint64_t lastGpuReconstructNs = 0, lastGpuCopyNs = 0, lastGpuSamples = 0;
                const uint64_t gpuSampleDelta = gpuSamples - lastGpuSamples;
                if (gpuSampleDelta > 0) {
                    TM_INFO("FrameGen GPU-time us/frame (async): motion=%.1f consistency=%.1f reconstruct=%.1f history-copy=%.1f samples=%llu",
                        double(gpuMotionNs - lastGpuMotionNs) / 1000.0 / gpuSampleDelta,
                        double(gpuConsistencyNs - lastGpuConsistencyNs) / 1000.0 / gpuSampleDelta,
                        double(gpuReconstructNs - lastGpuReconstructNs) / 1000.0 / gpuSampleDelta,
                        double(gpuCopyNs - lastGpuCopyNs) / 1000.0 / gpuSampleDelta,
                        (unsigned long long)gpuSampleDelta);
                } else {
                    TM_INFO("FrameGen GPU-time: waiting for asynchronous timestamp results");
                }
                lastGpuMotionNs = gpuMotionNs; lastGpuConsistencyNs = gpuConsistencyNs;
                lastGpuReconstructNs = gpuReconstructNs; lastGpuCopyNs = gpuCopyNs;
                lastGpuSamples = gpuSamples;
            } else {
                TM_INFO("FrameGen: OFF");
            }
            uint64_t lns, lin, lout; uint32_t lk, lsh;
            acBridgeLockStats(&lns, &lin, &lout, &lk, &lsh);
            TM_INFO("buffer locks: %.0f per frame (%.0f shadowed), copied in %.1f KB, out %.1f KB, %.2f ms per frame", double(lk) / ft_frames,
                    double(lsh) / ft_frames, lin / 1024.0 / ft_frames, lout / 1024.0 / ft_frames, lns / 1e6 / ft_frames);
            uint32_t d3dMethods[8]{}, d3dSamples[8]{};
            uint64_t d3dNs[8]{};
            uint64_t cacheRender=0, cacheSampler=0, cacheVs=0, cachePs=0;
            acBridgeD3DStateCacheStats(&cacheRender, &cacheSampler, &cacheVs, &cachePs);
            TM_INFO("D3D9 state cache skipped: render=%llu sampler=%llu VSconst=%llu PSconst=%llu",
                static_cast<unsigned long long>(cacheRender), static_cast<unsigned long long>(cacheSampler),
                static_cast<unsigned long long>(cacheVs), static_cast<unsigned long long>(cachePs));
            uint64_t cacheTexture=0, cacheStream=0;
            acBridgeD3DObjectStateCacheStats(&cacheTexture, &cacheStream);
            TM_INFO("D3D9 object state cache skipped: texture=%llu stream=%llu",
                static_cast<unsigned long long>(cacheTexture), static_cast<unsigned long long>(cacheStream));
            const size_t d3dCount = acBridgeD3DProfileTake(d3dMethods, d3dSamples, d3dNs, 8);
            for (size_t i = 0; i < d3dCount; ++i) {
                const uint32_t kind = d3dMethods[i] >> 8;
                const uint32_t method = d3dMethods[i] & 0xFF;
                TM_INFO("D3D9 CPU hot #%zu kind=%u method=%u samples=%u sampled=%.2f ms avg=%.2f us",
                    i + 1, kind, method, d3dSamples[i], double(d3dNs[i]) / 1e6,
                    d3dSamples[i] ? double(d3dNs[i]) / 1000.0 / d3dSamples[i] : 0.0);
            }
            ft_cpu = ft_present = ft_thread_cpu = 0;
            ft_machine_wait = ft_file_read = 0;
            ft_frames = 0; ft_win_start = end;
        }
        ft_prev_end = end;
        ft_prev_thread_cpu_end = ft_thread_cpu_now();
    }
    static int fps = -1;
    if (fps < 0) { const char* e = getenv("TM_MAX_FPS"); fps = e ? atoi(e) : 0; if (g_max_fps.load() <= 0) g_max_fps = fps; }
    int limit = g_max_fps.load(std::memory_order_relaxed);
#ifdef __ANDROID__
    if (last_cpu_ns > 0) adpf_report(last_cpu_ns, limit);
#endif
    static int vsync = -1; if (vsync < 0) { const char* e = getenv("AC_VSYNC"); vsync = e && *e == '1'; }
    if (limit <= 0 || (vsync && limit >= 60)) return;  /* vsync paces 60 fps itself; 30 fps adds the limiter */
    using clk = std::chrono::steady_clock;
    static clk::time_point next = clk::now();
    auto period = std::chrono::nanoseconds(1000000000ll / limit);
    auto now = clk::now();
    next += period;
    if (next < now - period) next = now;          /* far behind: do not try to catch up */
    if (next > now) {
        int held = tm_machine_held();
        if (held) tm_machine_unlock();
        std::this_thread::sleep_until(next);
        if (held) tm_machine_lock();
    }
}
extern "C" uint32_t tm_gfx_present_count(void) { return g_presents.load(); }
extern "C" void tm_gfx_set_max_fps(int fps) { g_max_fps = fps; }
extern "C" void tm_wsi_pause(int paused, int wait_ms) {
    (void)wait_ms;
    { std::lock_guard<std::mutex> lk(g_pause_mu); g_paused = paused != 0; }
    g_pause_cv.notify_all();
}

/* Diagnostic trace (AC_D3D_TRACE): 1 = log every distinct render state value, FOURCC format checks,
 * query types and render-target/depth resources once; 2 = also one line per frame with draws,
 * occlusion-query results, readbacks and the first texel of small locked surfaces. */
static int g_trace = -1;
static std::string fourcc(uint32_t f) {
    char b[16];
    if (f > 0xff) snprintf(b, sizeof b, "'%c%c%c%c'", f & 0xff, (f >> 8) & 0xff, (f >> 16) & 0xff, f >> 24);
    else snprintf(b, sizeof b, "%u", f);
    return b;
}
struct FrameTrace { uint32_t draws, clears, qok, qwait, qsum, rtdata, stretch, locks; std::string lockinfo; };
static FrameTrace g_ft;
static void trace_after(uint32_t kind, uint32_t method, const uint32_t* a, uint32_t result) {
    static std::mutex mu; std::lock_guard<std::mutex> lk(mu);
    static std::map<uint64_t, int> seen;
    auto once = [](uint64_t key) { return seen.emplace(key, 1).second; };
    if (kind == 2 && method == 57 && once((1ull << 60) | (uint64_t(a[1]) << 32) | a[2]))
        TM_INFO("D3DTRACE rs %u = %08X (%s)", a[1], a[2], fourcc(a[2]).c_str());
    else if (kind == 1 && method == 10 && a[6] > 0xff && once((2ull << 60) | (uint64_t(a[6]) << 8) | (a[5] << 4) | (a[4] & 0xf)))
        TM_INFO("D3DTRACE CheckDeviceFormat(usage %08X, rtype %u, %s) -> %08X", a[4], a[5], fourcc(a[6]).c_str(), result);
    else if (kind == 1 && method == 5 && result == 0) {
        const uint8_t* id = static_cast<const uint8_t*>(G2H(a[3]));
        uint32_t vendor; memcpy(&vendor, id + 512 + 512 + 32 + 8, 4);
        TM_INFO("D3DTRACE adapter '%.64s' vendor %04X", (const char*)id + 512, vendor);
    } else if (kind == 2 && method == 118)
        TM_INFO("D3DTRACE CreateQuery(type %u) -> %08X obj %08X", a[1], result, a[2] ? rd32(a[2]) : 0);
    else if (kind == 2 && method == 23 && (a[4] & 3))
        TM_INFO("D3DTRACE CreateTexture %ux%u lv %u usage %08X fmt %s pool %u -> %08X obj %08X", a[1], a[2], a[3], a[4], fourcc(a[5]).c_str(), a[6], result, rd32(a[7]));
    else if (kind == 2 && (method == 28 || method == 29 || method == 36))
        TM_INFO("D3DTRACE Create%s %ux%u fmt %s ms %u -> %08X obj %08X", method == 28 ? "RenderTarget" : method == 29 ? "DepthStencil" : "OffscreenPlain",
                a[1], a[2], fourcc(a[3]).c_str(), method == 36 ? 0 : a[4], result, rd32(method == 28 ? a[7] : method == 29 ? a[7] : a[5]));
    if (g_trace < 2) return;
    if (kind == 2 && method >= 81 && method <= 84) g_ft.draws++;
    else if (kind == 2 && method == 43) g_ft.clears++;
    else if (kind == 2 && method == 32) g_ft.rtdata++;
    else if (kind == 2 && method == 34) g_ft.stretch++;
    else if (kind == 12 && method == 7) {
        if (result == 0 && a[1] && a[2] >= 4) { g_ft.qok++; g_ft.qsum += rd32(a[1]); }
        else if (result == 1) g_ft.qwait++;
    } else if (kind == 5 && method == 13 && result == 0) {
        g_ft.locks++;
        if (g_ft.lockinfo.size() < 200) {
            uint32_t bits = rd32(a[1] + 4); char b[64];
            snprintf(b, sizeof b, " [%08X:%08X %08X]", a[0], rd32(bits), rd32(bits + 4));
            g_ft.lockinfo += b;
        }
    }
}
static void trace_frame() {
    if (g_trace < 2) return;
    TM_INFO("D3DFRAME %u draws %u clears %u occl ok %u (sum %u) wait %u rtdata %u stretch %u locks %u%s", g_presents.load(), g_ft.draws, g_ft.clears,
            g_ft.qok, g_ft.qsum, g_ft.qwait, g_ft.rtdata, g_ft.stretch, g_ft.locks, g_ft.lockinfo.c_str());
    g_ft = FrameTrace{};
}

/* Frame dump (AC_D3D_DUMP_FILE=<path>): when that file appears, the next whole frame's D3D9 calls
 * are logged with their arguments, plus the data of vertex/index buffer locks (at Unlock) and of
 * DrawPrimitiveUP; the file is removed. */
static int g_dump = 0;                                     /* 0 off, 1 armed, 2 dumping */
static std::map<uint32_t, std::pair<uint32_t, uint32_t>> g_dump_locks;   /* buffer -> guest ptr, size */
static void dump_floats(const char* what, uint32_t va, uint32_t bytes) {
    char line[900]; int n = snprintf(line, sizeof line, "DUMP   %s:", what);
    for (uint32_t o = 0; o + 4 <= bytes && o < 4 * 48 && n < (int)sizeof line - 24; o += 4) {
        uint32_t v = rd32(va + o); float f; memcpy(&f, &v, 4);
        n += (f > -1e7f && f < 1e7f && (v == 0 || (v >> 23 & 0xff) != 0)) ? snprintf(line + n, sizeof line - n, " %g", f)
                                                                         : snprintf(line + n, sizeof line - n, " #%08X", v);
    }
    TM_INFO("%s", line);
}
static void dump_check_present() {
    if (g_dump == 2) { g_dump = 0; TM_INFO("DUMP end of frame %u", g_presents.load()); return; }
    if (g_dump == 1) { g_dump = 2; TM_INFO("DUMP frame %u", g_presents.load() + 1); return; }
    static const char* path = getenv("AC_D3D_DUMP_FILE");
    if (path && *path && g_presents.load() % 30 == 0 && remove(path) == 0) g_dump = 1;
}
static void dump_before(uint32_t kind, uint32_t method, const uint32_t* a) {
    if ((kind == 6 || kind == 7) && method == 12) {
        auto it = g_dump_locks.find(a[0]);
        if (it != g_dump_locks.end()) { dump_floats(kind == 6 ? "vb data" : "ib data", it->second.first, it->second.second); g_dump_locks.erase(it); }
    } else if (kind == 2 && method == 83) {
        uint32_t prims = a[2], stride = a[4], type = a[1];
        uint32_t verts = type == 4 ? prims * 3 : type == 5 || type == 6 ? prims + 2 : prims * 2;
        dump_floats("up data", a[3], std::min(verts * stride, 4u * 48));
    }
}
static void dump_after(uint32_t kind, uint32_t method, const uint32_t* a, uint32_t result) {
    TM_INFO("DUMP %s_%u %08X %08X %08X %08X %08X %08X %08X -> %08X", kind ? kKindNames[kind] + 9 : "?", method, a[0], a[1], a[2], a[3], a[4], a[5], a[6], result);
    if ((kind == 6 || kind == 7) && method == 11 && result == 0) g_dump_locks[a[0]] = {rd32(a[3]), a[2] ? a[2] : 256};
}

static __attribute__((noinline, cold)) void call_bridge_slow(uint32_t kind, uint32_t method) {
    const bool present = (kind == 2 && method == 17) || (kind == 13 && method == 3);
    if (g_trace < 0) { const char* e = getenv("AC_D3D_TRACE"); g_trace = e ? atoi(e) : 0; }
    if (present) { trace_frame(); dump_check_present(); before_present(); }
    const uint32_t* args = static_cast<const uint32_t*>(G2H(g_esp + 4u));
    if (g_dump == 2) dump_before(kind, method, args);
    uint32_t count = 0, result = 0;
    try {
        if (acD3D9CanSkipBridgeLock(kind, method, args[0])) {
            result = dispatchGuestD3D9(kMethodBase + kind * 4096u + method * 16u, args, &count);
        } else {
            std::lock_guard<std::mutex> d3d_lk(g_d3d_bridge_mu);
            result = dispatchGuestD3D9(kMethodBase + kind * 4096u + method * 16u, args, &count);
        }
    } catch (const std::exception& e) {
        tm_fatal("D3D9 %s method %u (this=%08X, caller %08X): %s", kKindNames[kind], method, args[0], g_cur_func, e.what());
    } catch (...) {
        tm_fatal("D3D9 %s method %u (this=%08X): unknown exception", kKindNames[kind], method, args[0]);
    }
    if (g_trace > 0) trace_after(kind, method, args, result);
    if (g_dump == 2) dump_after(kind, method, args, result);
    g_eax = result;
    g_esp += 4u + 4u * count;
    if (present) after_present();
}

#ifdef RECOMP_REG_ABI
__attribute__((visibility("hidden"))) recomp_regs_t acD3D9CallBridgeReg(
    uint32_t l_eax, uint32_t l_ecx, uint32_t l_edx, uint32_t l_esp,
    uint32_t l_ebx, uint32_t l_esi, uint32_t l_edi, uint32_t l_ebp,
    uint32_t kind, uint32_t method) {
    if (__builtin_expect((kind == 2 && method == 17) || (kind == 13 && method == 3) || g_trace != 0 || g_dump == 2, 0)) {
        recomp_cpu_t* cpu = RECOMP_CPU_GLOBAL;
        cpu->c_eax = l_eax; cpu->c_ecx = l_ecx; cpu->c_edx = l_edx; cpu->c_esp = l_esp;
        cpu->c_ebx = l_ebx; cpu->c_esi = l_esi; cpu->c_edi = l_edi; cpu->c_ebp = l_ebp;
        call_bridge_slow(kind, method);
        recomp_regs_t r;
        r.lo = recomp_v4u32{cpu->c_eax, cpu->c_ecx, cpu->c_edx, cpu->c_esp};
        r.hi = recomp_v4u32{cpu->c_ebx, cpu->c_esi, cpu->c_edi, cpu->c_ebp};
        return r;
    }
    const uint32_t* args = reinterpret_cast<const uint32_t*>(static_cast<uintptr_t>(l_esp + 4u) + g_mem_base);
    uint32_t count = 0;
    uint32_t res = dispatchGuestD3D9(kMethodBase + (kind << 12) + (method << 4), args, &count);
    recomp_regs_t r;
    r.lo = recomp_v4u32{res, l_ecx, l_edx, l_esp + 4u + (count << 2)};
    r.hi = recomp_v4u32{l_ebx, l_esi, l_edi, l_ebp};
    return r;
}

template <uint32_t K, uint32_t M> static recomp_regs_t thunk(
    uint32_t a, uint32_t c, uint32_t d, uint32_t sp,
    uint32_t b, uint32_t si, uint32_t di, uint32_t bp) {
    return acD3D9CallBridgeReg(a, c, d, sp, b, si, di, bp, K, M);
}
template <uint32_t K, uint32_t... M>
static constexpr std::array<recomp_func_t, sizeof...(M)> row(std::integer_sequence<uint32_t, M...>) { return {{&thunk<K, M>...}}; }
template <uint32_t K> static const std::array<recomp_func_t, kMaxMethods>& table() {
    static const auto t = row<K>(std::make_integer_sequence<uint32_t, kMaxMethods>{});
    return t;
}
static recomp_func_t thunk_for(uint32_t kind, uint32_t method) {
    switch (kind) {
#define K(n) case n: return table<n>()[method];
    K(1) K(2) K(3) K(4) K(5) K(6) K(7) K(8) K(9) K(10) K(11) K(12) K(13) K(14) K(15)
#undef K
    default: return nullptr;
    }
}
#else
__attribute__((visibility("hidden"))) void acD3D9CallBridge(uint32_t kind, uint32_t method) {
    if (__builtin_expect((kind == 2 && method == 17) || (kind == 13 && method == 3) || g_trace != 0 || g_dump == 2, 0)) {
        call_bridge_slow(kind, method);
        return;
    }
    recomp_cpu_t* cpu = RECOMP_CPU_GLOBAL;
    const uint32_t* args = reinterpret_cast<const uint32_t*>(static_cast<uintptr_t>(cpu->c_esp + 4u) + g_mem_base);
    uint32_t count = 0;
    if (acD3D9CanSkipBridgeLock(kind, method, args[0])) {
        cpu->c_eax = dispatchGuestD3D9(kMethodBase + (kind << 12) + (method << 4), args, &count);
    } else {
        std::lock_guard<std::mutex> d3d_lk(g_d3d_bridge_mu);
        cpu->c_eax = dispatchGuestD3D9(kMethodBase + (kind << 12) + (method << 4), args, &count);
    }
    cpu->c_esp += 4u + (count << 2);
}

template <uint32_t K, uint32_t M> static void thunk() { acD3D9CallBridge(K, M); }
template <uint32_t K, uint32_t... M>
static constexpr std::array<tm_shim_fn, sizeof...(M)> row(std::integer_sequence<uint32_t, M...>) { return {{&thunk<K, M>...}}; }
template <uint32_t K> static const std::array<tm_shim_fn, kMaxMethods>& table() {
    static const auto t = row<K>(std::make_integer_sequence<uint32_t, kMaxMethods>{});
    return t;
}
static tm_shim_fn thunk_for(uint32_t kind, uint32_t method) {
    switch (kind) {
#define K(n) case n: return table<n>()[method];
    K(1) K(2) K(3) K(4) K(5) K(6) K(7) K(8) K(9) K(10) K(11) K(12) K(13) K(14) K(15)
#undef K
    default: return nullptr;
    }
}
#endif

static uint32_t g_vas[kKinds][kMaxMethods];
extern "C" uint32_t acD3D9MethodVA(uint32_t kind, uint32_t method) {
    if (kind >= kKinds || method >= kSizes[kind]) tm_fatal("D3D9 bridge: bad method %u/%u", kind, method);
    uint32_t& va = g_vas[kind][method];
    if (!va) {
        char name[64]; snprintf(name, sizeof name, "%s_%u", kKindNames[kind], method);
#ifdef RECOMP_REG_ABI
        tm_register_lifted_export("d3d9bridge.dll", name, thunk_for(kind, method));
        va = tm_import_va("d3d9bridge.dll", name, 0);
#else
        tm_shim_def d = {"d3d9bridge.dll", strdup(name), thunk_for(kind, method)};
        tm_register_shims(&d, 1);
        va = tm_import_va("d3d9bridge.dll", d.name, 0);
#endif
    }
    return va;
}

static uint32_t guest_alloc(uint32_t n) { return tm_galloc(n); }
static void guest_free(uint32_t va) { tm_gfree(va); }

static void shim_Direct3DCreate9() {
    static bool configured = false;
    if (!configured) {
        configured = true;
        configureD3D9Bridge(reinterpret_cast<void*>(g_mem_base), guest_alloc, guest_free);
    }
    uint32_t sdk = ARG(0), obj = 0;
    try { obj = createGuestD3D9(sdk); }
    catch (const std::exception& e) { tm_fatal("Direct3DCreate9(%u): %s", sdk, e.what()); }
    TM_INFO("Direct3DCreate9(%u) -> %08X", sdk, obj);
    RET(obj, 1);
}

extern "C" void ac_d3d9_register(void) {
    static const tm_shim_def defs[] = {{"d3d9.dll", "Direct3DCreate9", shim_Direct3DCreate9}};
    tm_register_shims(defs, 1);
}

/* Platform side (Android surface / host test window). */
extern "C" void ac_d3d9_set_window(void* window, int available) {
    setD3D9HostWindow(static_cast<ANativeWindow*>(window));
    acknowledgeD3D9Surface(available != 0);
}
extern "C" int ac_d3d9_wants_surface(void) { return d3d9RequestsSurface() ? 1 : 0; }
extern "C" void ac_d3d9_set_render_size(unsigned w, unsigned h) { setD3D9RenderSize(w, h); }
