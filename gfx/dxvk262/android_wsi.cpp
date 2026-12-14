// Android WSI adapter for official DXVK 2.6.2.
// This file is compiled only into the isolated libdxvk262.so target.
#include <android/native_window.h>
#include <vulkan/vulkan.h>
#include <vulkan/vulkan_android.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <vector>
#include <iterator>

#include "../wsi_platform.h"
#include "../wsi_monitor.h"
#include "../wsi_window.h"

namespace dxvk::wsi {
namespace {

constexpr uintptr_t kMonitorToken = 1;
std::mutex g_mutex;
ANativeWindow* g_window = nullptr;
uintptr_t g_windowGeneration = 0x262000;
HWND g_windowHandle = nullptr;
uint32_t g_screenWidth = 1280;
uint32_t g_screenHeight = 720;
uint32_t g_bufferWidth = 0;
uint32_t g_bufferHeight = 0;
uint32_t g_renderWidth = 0;
uint32_t g_renderHeight = 0;
std::atomic<PFN_vkGetInstanceProcAddr> g_loaderProcAddr{ nullptr };

HMONITOR monitorToken() {
  return reinterpret_cast<HMONITOR>(kMonitorToken);
}

bool validWindowLocked(HWND handle) {
  return g_window && handle && handle == g_windowHandle;
}

class AndroidWsiDriver final : public WsiDriver {
public:
  std::vector<const char*> getInstanceExtensions() override {
    return { VK_KHR_SURFACE_EXTENSION_NAME, VK_KHR_ANDROID_SURFACE_EXTENSION_NAME };
  }

  HMONITOR getDefaultMonitor() override {
    return monitorToken();
  }

  HMONITOR enumMonitors(uint32_t index) override {
    return index == 0 ? monitorToken() : nullptr;
  }

  HMONITOR enumMonitors(const LUID*[], uint32_t, uint32_t index) override {
    return enumMonitors(index);
  }

  bool getDisplayName(HMONITOR monitor, WCHAR (&name)[32]) override {
    if (monitor != monitorToken())
      return false;
    std::fill(std::begin(name), std::end(name), WCHAR{});
    constexpr WCHAR kName[] = L"Android Display";
    std::copy(std::begin(kName), std::end(kName), name);
    return true;
  }

  bool getDesktopCoordinates(HMONITOR monitor, RECT* rect) override {
    if (monitor != monitorToken() || !rect)
      return false;
    std::lock_guard<std::mutex> lock(g_mutex);
    *rect = { 0, 0, static_cast<LONG>(g_screenWidth), static_cast<LONG>(g_screenHeight) };
    return true;
  }

  bool getDisplayMode(HMONITOR monitor, uint32_t index, WsiMode* mode) override {
    if (monitor != monitorToken() || !mode)
      return false;

    static constexpr std::array<std::array<uint32_t, 2>, 6> kModes{{
      {{640, 480}}, {{800, 600}}, {{1024, 768}},
      {{1280, 720}}, {{1280, 960}}, {{1920, 1080}}
    }};

    std::lock_guard<std::mutex> lock(g_mutex);
    if (index < kModes.size()) {
      *mode = { kModes[index][0], kModes[index][1], {60, 1}, 32, false };
      return true;
    }
    if (index == kModes.size()) {
      *mode = { g_screenWidth, g_screenHeight, {60, 1}, 32, false };
      return true;
    }
    return false;
  }

  bool getCurrentDisplayMode(HMONITOR monitor, WsiMode* mode) override {
    if (monitor != monitorToken() || !mode)
      return false;
    std::lock_guard<std::mutex> lock(g_mutex);
    *mode = { g_screenWidth, g_screenHeight, {60, 1}, 32, false };
    return true;
  }

  bool getDesktopDisplayMode(HMONITOR monitor, WsiMode* mode) override {
    return getCurrentDisplayMode(monitor, mode);
  }

  WsiEdidData getMonitorEdid(HMONITOR) override {
    // Android does not expose a desktop EDID through the app-facing NDK API.
    return {};
  }

  void getWindowSize(HWND handle, uint32_t* width, uint32_t* height) override {
    std::lock_guard<std::mutex> lock(g_mutex);
    const bool valid = validWindowLocked(handle);
    if (width)
      *width = valid ? (g_bufferWidth ? g_bufferWidth : g_screenWidth) : 0;
    if (height)
      *height = valid ? (g_bufferHeight ? g_bufferHeight : g_screenHeight) : 0;
  }

  void resizeWindow(HWND handle, DxvkWindowState*, uint32_t width, uint32_t height) override {
    std::lock_guard<std::mutex> lock(g_mutex);
    if (!validWindowLocked(handle))
      return;
    if (ANativeWindow_setBuffersGeometry(g_window, static_cast<int32_t>(width),
                                         static_cast<int32_t>(height), 0) == 0) {
      g_bufferWidth = width;
      g_bufferHeight = height;
    }
  }

  bool setWindowMode(HMONITOR monitor, HWND handle, DxvkWindowState*,
                     const WsiMode&) override {
    std::lock_guard<std::mutex> lock(g_mutex);
    return monitor == monitorToken() && validWindowLocked(handle);
  }

  bool enterFullscreenMode(HMONITOR monitor, HWND handle, DxvkWindowState*,
                           bool) override {
    std::lock_guard<std::mutex> lock(g_mutex);
    return monitor == monitorToken() && validWindowLocked(handle);
  }

  bool leaveFullscreenMode(HWND handle, DxvkWindowState*, bool) override {
    std::lock_guard<std::mutex> lock(g_mutex);
    return validWindowLocked(handle);
  }

  bool restoreDisplayMode() override {
    return true;
  }

  HMONITOR getWindowMonitor(HWND handle) override {
    std::lock_guard<std::mutex> lock(g_mutex);
    return validWindowLocked(handle) ? monitorToken() : nullptr;
  }

  bool isWindow(HWND handle) override {
    std::lock_guard<std::mutex> lock(g_mutex);
    return validWindowLocked(handle);
  }

  bool isMinimized(HWND) override {
    return false;
  }

  bool isOccluded(HWND) override {
    return false;
  }

  void updateFullscreenWindow(HMONITOR, HWND, bool) override {
    // Surface placement and fullscreen transitions are owned by Android.
  }

  VkResult createSurface(HWND handle, PFN_vkGetInstanceProcAddr getProc,
                         VkInstance instance, VkSurfaceKHR* surface) override {
    std::fprintf(stderr, "[DXVK262-WSI] createSurface begin hwnd=%p getProc=%p instance=%p\n",
                 reinterpret_cast<void*>(handle), reinterpret_cast<void*>(getProc),
                 reinterpret_cast<void*>(instance));
    std::fflush(stderr);
    if (!getProc || !surface) {
      std::fprintf(stderr, "[DXVK262-WSI] createSurface invalid arguments\n");
      std::fflush(stderr);
      return VK_ERROR_INITIALIZATION_FAILED;
    }

    std::lock_guard<std::mutex> lock(g_mutex);
    if (!validWindowLocked(handle)) {
      std::fprintf(stderr, "[DXVK262-WSI] createSurface invalid window hwnd=%p current=%p window=%p\n",
                   reinterpret_cast<void*>(handle), reinterpret_cast<void*>(g_windowHandle),
                   reinterpret_cast<void*>(g_window));
      std::fflush(stderr);
      return VK_ERROR_SURFACE_LOST_KHR;
    }

    auto createAndroidSurface =
      reinterpret_cast<PFN_vkCreateAndroidSurfaceKHR>(getProc(instance, "vkCreateAndroidSurfaceKHR"));
    if (!createAndroidSurface) {
      std::fprintf(stderr, "[DXVK262-WSI] vkCreateAndroidSurfaceKHR unavailable\n");
      std::fflush(stderr);
      return VK_ERROR_EXTENSION_NOT_PRESENT;
    }

    VkAndroidSurfaceCreateInfoKHR info{ VK_STRUCTURE_TYPE_ANDROID_SURFACE_CREATE_INFO_KHR };
    info.window = g_window;
    std::fprintf(stderr, "[DXVK262-WSI] vkCreateAndroidSurfaceKHR begin window=%p size=%ux%u\n",
                 reinterpret_cast<void*>(g_window), g_screenWidth, g_screenHeight);
    std::fflush(stderr);
    VkResult result = createAndroidSurface(instance, &info, nullptr, surface);
    std::fprintf(stderr, "[DXVK262-WSI] vkCreateAndroidSurfaceKHR end result=%d surface=%p\n",
                 int(result), surface ? reinterpret_cast<void*>(*surface) : nullptr);
    std::fflush(stderr);
    return result;
  }
};

bool createAndroidDriver(WsiDriver** driver) {
  if (!driver)
    return false;
  *driver = new AndroidWsiDriver();
  return true;
}

} // anonymous namespace

WsiBootstrap AndroidWSI{ "Android", createAndroidDriver };

} // namespace dxvk::wsi

extern "C" void dxvk262AndroidSetVulkanProcAddr(PFN_vkGetInstanceProcAddr proc) {
  setenv("DXVK_WSI_DRIVER", "Android", 1);
  dxvk::wsi::g_loaderProcAddr.store(proc, std::memory_order_release);
}

extern "C" PFN_vkGetInstanceProcAddr dxvk262AndroidGetVulkanProcAddr() {
  return dxvk::wsi::g_loaderProcAddr.load(std::memory_order_acquire);
}

extern "C" void dxvk262AndroidSetWindow(ANativeWindow* window) {
  std::fprintf(stderr, "[DXVK262-WSI] setWindow window=%p\n", reinterpret_cast<void*>(window));
  std::fflush(stderr);
  std::lock_guard<std::mutex> lock(dxvk::wsi::g_mutex);
  if (window == dxvk::wsi::g_window)
    return;

  if (window) {
    ANativeWindow_acquire(window);
    dxvk::wsi::g_screenWidth = static_cast<uint32_t>(ANativeWindow_getWidth(window));
    dxvk::wsi::g_screenHeight = static_cast<uint32_t>(ANativeWindow_getHeight(window));
  }
  if (dxvk::wsi::g_window)
    ANativeWindow_release(dxvk::wsi::g_window);

  dxvk::wsi::g_window = window;
  dxvk::wsi::g_bufferWidth = 0;
  dxvk::wsi::g_bufferHeight = 0;
  dxvk::wsi::g_windowHandle = window
    ? reinterpret_cast<HWND>(++dxvk::wsi::g_windowGeneration)
    : nullptr;

  if (window && dxvk::wsi::g_renderWidth && dxvk::wsi::g_renderHeight
      && dxvk::wsi::g_renderWidth < dxvk::wsi::g_screenWidth
      && dxvk::wsi::g_renderHeight < dxvk::wsi::g_screenHeight
      && ANativeWindow_setBuffersGeometry(window, static_cast<int32_t>(dxvk::wsi::g_renderWidth),
                                          static_cast<int32_t>(dxvk::wsi::g_renderHeight), 0) == 0) {
    dxvk::wsi::g_bufferWidth = dxvk::wsi::g_renderWidth;
    dxvk::wsi::g_bufferHeight = dxvk::wsi::g_renderHeight;
  }
}

extern "C" HWND dxvk262AndroidGetWindowHandle() {
  std::lock_guard<std::mutex> lock(dxvk::wsi::g_mutex);
  return dxvk::wsi::g_windowHandle;
}

extern "C" void dxvk262AndroidSetRenderSize(uint32_t width, uint32_t height) {
  std::lock_guard<std::mutex> lock(dxvk::wsi::g_mutex);
  dxvk::wsi::g_renderWidth = width;
  dxvk::wsi::g_renderHeight = height;
  if (dxvk::wsi::g_window && !dxvk::wsi::g_bufferWidth && width && height
      && width < dxvk::wsi::g_screenWidth && height < dxvk::wsi::g_screenHeight
      && ANativeWindow_setBuffersGeometry(dxvk::wsi::g_window, static_cast<int32_t>(width),
                                          static_cast<int32_t>(height), 0) == 0) {
    dxvk::wsi::g_bufferWidth = width;
    dxvk::wsi::g_bufferHeight = height;
  }
}
