// Custom Vulkan driver loader via libadrenotools (BSD-2-Clause) with safe dlopen fallback.
// Supports:
//   - AC_VK_DRIVER=custom (+ AC_VK_DRIVER_DIR, AC_VK_DRIVER_LIB, optional AC_VK_DRIVER_NAME)
//   - AC_VK_DRIVER=turnip (bundled Mesa Turnip libvulkan_turnip.so)
//   - AC_VK_DRIVER=system (stock Android libvulkan.so)
//   - AC_VK_DRIVER=auto   (bundled Mesa Turnip on Qualcomm Adreno 6xx/7xx, system on Adreno 8xx & Mali)
// Any custom/Turnip load or adapter-probe failure falls back safely to System Vulkan.
#include <android/log.h>
#include <dlfcn.h>
#include <unistd.h>
#include <atomic>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vulkan/vulkan.h>
#ifdef AC_ADRENOTOOLS
#include <adrenotools/driver.h>
#endif

extern "C" void dxvkAndroidSetInstanceProcAddr(void* entry);

static std::atomic<PFN_vkGetInstanceProcAddr> g_selectedVulkanProc{nullptr};
extern "C" PFN_vkGetInstanceProcAddr acGetVulkanInstanceProcAddr() {
    auto proc = g_selectedVulkanProc.load(std::memory_order_acquire);
    return proc ? proc : vkGetInstanceProcAddr;
}

static char g_vk_summary[384] = "Vulkan driver: Not initialized (loader selection runs at nativeStart)";
extern "C" const char* acGetVulkanDriverSummary(void) { return g_vk_summary; }

static void setSummary(const char* fmt, const char* a = "", const char* b = "", const char* c = "") {
    std::snprintf(g_vk_summary, sizeof(g_vk_summary), fmt, a ? a : "", b ? b : "", c ? c : "");
    __android_log_print(ANDROID_LOG_INFO, "FC3Recomp", "%s", g_vk_summary);
}

static bool probeVulkanDriverHasAdapter(void* gipaRaw, std::string* outName = nullptr) {
    auto gipa = reinterpret_cast<PFN_vkGetInstanceProcAddr>(gipaRaw);
    if (!gipa) return false;
    auto createInst = reinterpret_cast<PFN_vkCreateInstance>(gipa(VK_NULL_HANDLE, "vkCreateInstance"));
    if (!createInst) return false;
    VkApplicationInfo app{};
    app.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO;
    app.apiVersion = VK_API_VERSION_1_1;
    VkInstanceCreateInfo ici{};
    ici.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
    ici.pApplicationInfo = &app;
    VkInstance inst = VK_NULL_HANDLE;
    if (createInst(&ici, nullptr, &inst) != VK_SUCCESS || !inst) return false;
    auto enumDevs = reinterpret_cast<PFN_vkEnumeratePhysicalDevices>(gipa(inst, "vkEnumeratePhysicalDevices"));
    auto getProps = reinterpret_cast<PFN_vkGetPhysicalDeviceProperties>(gipa(inst, "vkGetPhysicalDeviceProperties"));
    auto destroyInst = reinterpret_cast<PFN_vkDestroyInstance>(gipa(inst, "vkDestroyInstance"));
    uint32_t count = 0;
    bool ok = enumDevs && enumDevs(inst, &count, nullptr) == VK_SUCCESS && count > 0;
    if (ok && outName && getProps) {
        VkPhysicalDevice dev = VK_NULL_HANDLE;
        uint32_t one = 1;
        if (enumDevs(inst, &one, &dev) == VK_SUCCESS && dev != VK_NULL_HANDLE) {
            VkPhysicalDeviceProperties props{};
            getProps(dev, &props);
            *outName = props.deviceName;
        }
    }
    if (destroyInst) destroyInst(inst, nullptr);
    return ok;
}

static std::string readKgslModel() {
    FILE* fp = std::fopen("/sys/class/kgsl/kgsl-3d0/gpu_model", "r");
    if (!fp) return {};
    char buf[128]{};
    size_t n = std::fread(buf, 1, sizeof(buf) - 1, fp);
    std::fclose(fp);
    while (n > 0 && (buf[n - 1] == '\n' || buf[n - 1] == '\r' || buf[n - 1] == ' ')) --n;
    return std::string(buf, n);
}

static std::string querySystemVulkanGpu(uint32_t* outVendorId) {
    if (outVendorId) *outVendorId = 0;
    void* sysVk = dlopen("libvulkan.so", RTLD_NOW | RTLD_LOCAL);
    if (!sysVk) return {};
    auto gipa = reinterpret_cast<PFN_vkGetInstanceProcAddr>(dlsym(sysVk, "vkGetInstanceProcAddr"));
    std::string name;
    if (gipa) {
        auto createInst = reinterpret_cast<PFN_vkCreateInstance>(gipa(VK_NULL_HANDLE, "vkCreateInstance"));
        if (createInst) {
            VkApplicationInfo app{};
            app.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO;
            app.apiVersion = VK_API_VERSION_1_1;
            VkInstanceCreateInfo ici{};
            ici.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
            ici.pApplicationInfo = &app;
            VkInstance inst = VK_NULL_HANDLE;
            if (createInst(&ici, nullptr, &inst) == VK_SUCCESS && inst) {
                auto enumDevs = reinterpret_cast<PFN_vkEnumeratePhysicalDevices>(gipa(inst, "vkEnumeratePhysicalDevices"));
                auto getProps = reinterpret_cast<PFN_vkGetPhysicalDeviceProperties>(gipa(inst, "vkGetPhysicalDeviceProperties"));
                auto destroyInst = reinterpret_cast<PFN_vkDestroyInstance>(gipa(inst, "vkDestroyInstance"));
                uint32_t count = 1;
                VkPhysicalDevice dev = VK_NULL_HANDLE;
                if (enumDevs && getProps && enumDevs(inst, &count, &dev) == VK_SUCCESS && count > 0 && dev) {
                    VkPhysicalDeviceProperties props{};
                    getProps(dev, &props);
                    if (outVendorId) *outVendorId = props.vendorID;
                    name = props.deviceName;
                }
                if (destroyInst) destroyInst(inst, nullptr);
            }
        }
    }
    dlclose(sysVk);
    return name;
}

static bool isTurnipAutoGpu(const std::string& raw, uint32_t vendorId) {
    if (vendorId != 0 && vendorId != 0x5143) return false;
    std::string lower;
    lower.reserve(raw.size());
    for (char c : raw) lower.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
    size_t pos = lower.find("adreno");
    if (pos == std::string::npos) return false;
    pos += 6;
    while (pos < lower.size() && !std::isdigit(static_cast<unsigned char>(lower[pos]))) ++pos;
    if (pos >= lower.size()) return false;
    char series = lower[pos];
    return series == '6' || series == '7';
}

static void* openCustomVulkanLib(const char* tempDir, const std::string& hooks,
                                 const std::string& drvDir, const std::string& drvLib,
                                 const std::string& fullPath, std::string* outLoader) {
    void* h = nullptr;
#ifdef AC_ADRENOTOOLS
    h = adrenotools_open_libvulkan(RTLD_NOW, ADRENOTOOLS_DRIVER_CUSTOM,
        tempDir && *tempDir ? tempDir : nullptr, hooks.c_str(), drvDir.c_str(), drvLib.c_str(), nullptr, nullptr);
    if (h) {
        if (outLoader) *outLoader = "libadrenotools";
        return h;
    }
#else
    (void)tempDir;
    (void)hooks;
    (void)drvDir;
    (void)drvLib;
#endif
    h = dlopen(fullPath.c_str(), RTLD_NOW | RTLD_LOCAL);
    if (h && outLoader) *outLoader = "dlopen";
    return h;
}

static void* resolveInstanceProcAddr(void* h) {
    void* fn = dlsym(h, "vkGetInstanceProcAddr");
    if (!fn) fn = dlsym(h, "vk_icdGetInstanceProcAddr");
    return fn;
}

extern "C" void acLoadCustomVulkanDriver(const char* tempDir) {
    g_selectedVulkanProc.store(nullptr, std::memory_order_release);
    Dl_info dli{};
    std::string hooks;
    if (dladdr(reinterpret_cast<const void*>(&acLoadCustomVulkanDriver), &dli) && dli.dli_fname) {
        hooks = dli.dli_fname;
        auto slash = hooks.rfind('/');
        if (slash != std::string::npos) hooks.resize(slash + 1);
        else hooks.clear();
    }

    const char* mode = std::getenv("AC_VK_DRIVER");
    if (!mode || !*mode) mode = "auto";
    const char* extDir = std::getenv("AC_VK_DRIVER_DIR");
    const char* extLib = std::getenv("AC_VK_DRIVER_LIB");
    const char* extName = std::getenv("AC_VK_DRIVER_NAME");

    if (std::strcmp(mode, "system") == 0) {
        setSummary("Vulkan driver: System (selected, path=libvulkan.so)");
        setenv("AC_VSYNC", "1", 0);
        return;
    }

    std::string drvDir, drvLib, label, detectedGpu;
    uint32_t detectedVendorId = 0;
    bool isCustom = std::strcmp(mode, "custom") == 0;
    // Auto prefers the installed custom driver only on Qualcomm Adreno 6xx/7xx,
    // where the bundled Turnip path has been less reliable in this FC3/DXVK run.
    // Explicit "system" and "turnip" modes retain their original behavior.
    if (!isCustom && std::strcmp(mode, "auto") == 0
        && extDir && *extDir && extLib && *extLib) {
        detectedGpu = readKgslModel();
        if (detectedGpu.empty())
            detectedGpu = querySystemVulkanGpu(&detectedVendorId);
        isCustom = isTurnipAutoGpu(detectedGpu, detectedVendorId);
    }

    if (isCustom) {
        if (!extDir || !*extDir || !extLib || !*extLib) {
            setSummary("Vulkan driver: System fallback (custom mode selected but no driver imported)");
            setenv("AC_VSYNC", "1", 0);
            return;
        }
        drvDir = extDir;
        drvLib = extLib;
        label = (extName && *extName) ? extName : drvLib;
    } else {
        std::string bundled = hooks + "libvulkan_turnip.so";
        if (hooks.empty() || access(bundled.c_str(), R_OK) != 0) {
            setSummary("Vulkan driver: System (no bundled Turnip, path=libvulkan.so)");
            setenv("AC_VSYNC", "1", 0);
            return;
        }
        if (std::strcmp(mode, "turnip") == 0) {
            detectedGpu = "manual";
            drvDir = hooks;
            drvLib = "libvulkan_turnip.so";
            label = "Mesa Turnip (bundled)";
        } else {
            if (detectedGpu.empty()) {
                detectedGpu = readKgslModel();
                if (detectedGpu.empty()) detectedGpu = querySystemVulkanGpu(&detectedVendorId);
            }
            if (!isTurnipAutoGpu(detectedGpu, detectedVendorId)) {
                setSummary("Vulkan driver: System (auto, gpu='%s', path=libvulkan.so)", detectedGpu.c_str());
                setenv("AC_VSYNC", "1", 0);
                return;
            }
            drvDir = hooks;
            drvLib = "libvulkan_turnip.so";
            label = "Mesa Turnip (bundled, auto)";
        }
    }

    if (!drvDir.empty() && drvDir.back() != '/') drvDir += '/';
    std::string fullPath = drvDir + drvLib;
    if (access(fullPath.c_str(), R_OK) != 0) {
        setSummary("Vulkan driver: System fallback (driver file missing: %s)", fullPath.c_str());
        setenv("AC_VSYNC", "1", 0);
        return;
    }

    std::string loader;
    void* h = openCustomVulkanLib(tempDir, hooks, drvDir, drvLib, fullPath, &loader);
    if (h) {
        void* fn = resolveInstanceProcAddr(h);
        std::string adapterName;
        if (fn && probeVulkanDriverHasAdapter(fn, &adapterName)) {
            g_selectedVulkanProc.store(reinterpret_cast<PFN_vkGetInstanceProcAddr>(fn), std::memory_order_release);
            dxvkAndroidSetInstanceProcAddr(fn);
            setenv("AC_VSYNC", "0", 0);
            setSummary("Vulkan driver: %s (adapter='%s', path='%s')",
                label.c_str(),
                adapterName.empty() ? drvLib.c_str() : adapterName.c_str(),
                fullPath.c_str());
        } else {
            dlclose(h);
            setenv("AC_VSYNC", "1", 0);
            setSummary("Vulkan driver: System fallback (%s yielded 0 adapters, path='%s')",
                label.c_str(), fullPath.c_str());
        }
    } else {
        const char* err = dlerror();
        setenv("AC_VSYNC", "1", 0);
        setSummary("Vulkan driver: System fallback (%s load failed: %s, path='%s')",
            label.c_str(), err ? err : "unknown", fullPath.c_str());
    }
}
