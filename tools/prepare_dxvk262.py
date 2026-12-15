#!/usr/bin/env python3
"""Prepare the pinned official DXVK 2.6.2 source with this port's Android WSI."""
from __future__ import annotations
import argparse
import pathlib
import shutil
import subprocess

PIN = "9d6f54a1ade20d1d27dd421024717a636f3d8c68"
ROOT = pathlib.Path(__file__).resolve().parents[1]
ANDROID_SDK = ROOT / "third_party/dxvk-android"
ANDROID_SDK_PIN = "8eb26bbec59ab48a1781df5c2200699664b38d00"
ADAPTER = ANDROID_SDK / "android/native/wsi_android.cpp"

def replace_once(path: pathlib.Path, old: str, new: str) -> None:
    data = path.read_text()
    count = data.count(old)
    if count != 1:
        raise SystemExit(f"DXVK 2.6.2 patch mismatch in {path}: expected one match, got {count}")
    path.write_text(data.replace(old, new, 1))

def main() -> None:
    parser = argparse.ArgumentParser()
    parser.add_argument("source", type=pathlib.Path)
    parser.add_argument("output", type=pathlib.Path)
    args = parser.parse_args()
    source = args.source.resolve()
    output = args.output.resolve()

    revision = subprocess.check_output(
        ["git", "-C", str(source), "rev-parse", "HEAD"], text=True
    ).strip()
    if revision != PIN:
        raise SystemExit(f"Unexpected DXVK 2.6.2 revision: {revision}; expected {PIN}")
    if not ADAPTER.is_file():
        raise SystemExit(f"Missing shared DXVK-Android WSI adapter: {ADAPTER}; run tools/fetch_deps.sh first")
    android_revision = subprocess.check_output(
        ["git", "-C", str(ANDROID_SDK), "rev-parse", "HEAD"], text=True
    ).strip()
    if android_revision != ANDROID_SDK_PIN:
        raise SystemExit(f"Unexpected DXVK-Android revision: {android_revision}; expected {ANDROID_SDK_PIN}")

    if output.exists():
        shutil.rmtree(output)
    shutil.copytree(source, output, ignore=shutil.ignore_patterns(".git"))

    # Android is a native DXVK platform here, not SDL/GLFW. Keep the upstream
    # WSI driver dispatcher but compile only the Android implementation.
    meson_root = output / "meson.build"
    replace_once(
        meson_root,
        "dep_displayinfo = dependency(\n  'libdisplay-info',\n  version: ['>= 0.0.0', '< 0.2.0'],\n  fallback: ['libdisplay-info', 'di_dep'],\n  default_options: ['default_library=static'],\n)",
        "dep_displayinfo = dependency(\n  'libdisplay-info',\n  version: ['>= 0.0.0', '< 0.2.0'],\n  fallback: ['libdisplay-info', 'di_dep'],\n  default_options: ['default_library=static'],\n)"
    )
    replace_once(
        meson_root,
        "  lib_sdl3 = dependency('sdl3', required: get_option('native_sdl3'))\n  lib_sdl2 = dependency('sdl2', required: get_option('native_sdl2'))\n  lib_glfw = dependency('glfw', required: get_option('native_glfw'))\n  if lib_sdl3.found()\n    compiler_args += ['-DDXVK_WSI_SDL3']\n  endif\n  if lib_sdl2.found()\n    compiler_args += ['-DDXVK_WSI_SDL2']\n  endif\n  if lib_glfw.found()\n    compiler_args += ['-DDXVK_WSI_GLFW']\n  endif\n  if (not lib_sdl3.found() and not lib_sdl2.found() and not lib_glfw.found())\n    error('SDL3, SDL2, or GLFW are required to build dxvk-native')\n  endif\n  \n  dxvk_name_prefix = 'dxvk_'\n  dxvk_pkg_prefix = 'dxvk-'",
        "  if platform == 'android'\n    compiler_args += ['-DDXVK_WSI_ANDROID']\n    link_args += ['-Wl,-z,max-page-size=16384']\n    dxvk_name_prefix = 'dxvk262_'\n    dxvk_pkg_prefix = 'dxvk262-'\n  else\n    lib_sdl3 = dependency('sdl3', required: get_option('native_sdl3'))\n    lib_sdl2 = dependency('sdl2', required: get_option('native_sdl2'))\n    lib_glfw = dependency('glfw', required: get_option('native_glfw'))\n    if lib_sdl3.found()\n      compiler_args += ['-DDXVK_WSI_SDL3']\n    endif\n    if lib_sdl2.found()\n      compiler_args += ['-DDXVK_WSI_SDL2']\n    endif\n    if lib_glfw.found()\n      compiler_args += ['-DDXVK_WSI_GLFW']\n    endif\n    if (not lib_sdl3.found() and not lib_sdl2.found() and not lib_glfw.found())\n      error('SDL3, SDL2, or GLFW are required to build dxvk-native')\n    endif\n    dxvk_name_prefix = 'dxvk_'\n    dxvk_pkg_prefix = 'dxvk-'\n  endif"
    )

    wsi_manifest = output / "src/wsi/meson.build"
    replace_once(
        wsi_manifest,
        "wsi_src = [\n  'wsi_edid.cpp',\n  'wsi_platform.cpp',",
        "if platform == 'android'\n  wsi_src = [\n    'wsi_edid.cpp',\n    'wsi_platform.cpp',\n    'android/wsi_android.cpp',\n  ]\n  wsi_deps = [ dep_displayinfo ]\nelse\n  wsi_src = [\n  'wsi_edid.cpp',\n  'wsi_platform.cpp',"
    )
    replace_once(
        wsi_manifest,
        "wsi_deps = [ dep_displayinfo ]\n\nif platform == 'windows'",
        "wsi_deps = [ dep_displayinfo ]\n\nif platform == 'windows'"
    )
    # Close the desktop-only source/dependency branch before the target declarations.
    replace_once(
        wsi_manifest,
        "endif\n\nwsi_lib = static_library('wsi', wsi_src,",
        "endif\nendif # platform != android\n\nwsi_lib = static_library('wsi', wsi_src,"
    )

    platform_h = output / "src/wsi/wsi_platform.h"
    replace_once(
        platform_h,
        "#if defined(DXVK_WSI_GLFW)\n  extern WsiBootstrap GlfwWSI;\n#endif",
        "#if defined(DXVK_WSI_GLFW)\n  extern WsiBootstrap GlfwWSI;\n#endif\n#if defined(DXVK_WSI_ANDROID)\n  extern WsiBootstrap AndroidWSI;\n#endif"
    )
    vulkan_loader_h = output / "src/vulkan/vulkan_loader.h"
    replace_once(
        vulkan_loader_h,
        "#define VK_USE_PLATFORM_WIN32_KHR 1\n#include <vulkan/vulkan.h>",
        "#if !defined(__ANDROID__)\n#define VK_USE_PLATFORM_WIN32_KHR 1\n#endif\n#include <vulkan/vulkan.h>\n#if defined(__ANDROID__)\n#ifndef NOMINMAX\n#define NOMINMAX 1\n#endif\n#include <windows.h>\n#include <vulkan/vulkan_win32.h>\n#endif"
    )

    # Android surface lifecycle calls live in libandroid; DXVK's Unix loader
    # compatibility layer also uses dlopen/dlsym from libdl.
    replace_once(
        wsi_manifest,
        "  wsi_deps = [ dep_displayinfo ]",
        "  wsi_deps = [ dep_displayinfo, cpp.find_library('android'), cpp.find_library('log') ]"
    )

    dxvk_manifest = output / "src/dxvk/meson.build"
    replace_once(
        dxvk_manifest,
        "if platform == 'linux'\n  dxvk_extra_deps += [ cpp.find_library('dl', required: false) ]\nendif",
        "if platform == 'linux' or platform == 'android'\n  dxvk_extra_deps += [ cpp.find_library('dl', required: false) ]\nendif"
    )

    platform_cpp = output / "src/wsi/wsi_platform.cpp"
    replace_once(
        platform_cpp,
        "#if defined(DXVK_WSI_GLFW)\n    &GlfwWSI,\n#endif",
        "#if defined(DXVK_WSI_GLFW)\n    &GlfwWSI,\n#endif\n#if defined(DXVK_WSI_ANDROID)\n    &AndroidWSI,\n#endif"
    )

    instance_cpp = output / "src/dxvk/dxvk_instance.cpp"
    replace_once(
        instance_cpp,
        '#include "dxvk_instance.h"\n',
        '#include "dxvk_instance.h"\n#ifdef DXVK_WSI_ANDROID\nextern "C" PFN_vkGetInstanceProcAddr dxvkAndroidGetInstanceProcAddr();\n#endif\n'
    )
    replace_once(
        instance_cpp,
        "  void DxvkInstance::createLibraryLoader(const DxvkInstanceImportInfo& args) {\n    m_vkl = args.loaderProc\n      ? new vk::LibraryFn(args.loaderProc)\n      : new vk::LibraryFn();\n  }",
        "  void DxvkInstance::createLibraryLoader(const DxvkInstanceImportInfo& args) {\n    auto loaderProc = args.loaderProc;\n#ifdef DXVK_WSI_ANDROID\n    if (!loaderProc)\n      loaderProc = dxvkAndroidGetInstanceProcAddr();\n#endif\n    m_vkl = loaderProc\n      ? new vk::LibraryFn(loaderProc)\n      : new vk::LibraryFn();\n  }"
    )

    android_wsi = output / "src/wsi/android/wsi_android.cpp"
    android_wsi.parent.mkdir(parents=True, exist_ok=True)
    shutil.copy2(ADAPTER, android_wsi)

    # Export only the narrow C ABI consumed by the recomp bridge. DXVK's normal
    # D3D9 exports remain unchanged and all other C++ symbols stay local.
    d3d9_sym = output / "src/d3d9/d3d9.sym"
    replace_once(
        d3d9_sym,
        "    Direct3DCreate9On12Ex;\n",
        "    Direct3DCreate9On12Ex;\n    dxvkAndroidSetInstanceProcAddr;\n    dxvkAndroidGetInstanceProcAddr;\n    dxvkAndroidSetWindow;\n    dxvkAndroidGetWindowHandle;\n    dxvkAndroidSetRenderSize;\n"
    )

    # Match the Android portability policy already used by the 1.9.2b
    # backend: never enable optional Vulkan features the selected physical
    # device did not report. Keep shader/rasterizer generation consistent
    # with the negotiated feature set.
    device_cpp = output / "src/d3d9/d3d9_device.cpp"
    replace_once(
        device_cpp,
        "namespace dxvk {\n",
        "namespace dxvk {\n\n"
        "  bool g_dxvk262ClipDistance = true;\n"
        "  bool g_dxvk262DepthClamp = true;\n"
        "  bool g_dxvk262FillModeNonSolid = true;\n"
    )
    replace_once(
        device_cpp,
        "    DxvkDeviceFeatures supported = adapter->features();\n"
        "    DxvkDeviceFeatures enabled = {};\n",
        "    DxvkDeviceFeatures supported = adapter->features();\n"
        "    DxvkDeviceFeatures enabled = {};\n"
        "    g_dxvk262ClipDistance = supported.core.features.shaderClipDistance;\n"
        "    g_dxvk262DepthClamp = supported.core.features.depthClamp;\n"
        "    g_dxvk262FillModeNonSolid = supported.core.features.fillModeNonSolid;\n"
    )
    optional_features = {
        "enabled.core.features.geometryShader = VK_TRUE;":
            "enabled.core.features.geometryShader = supported.core.features.geometryShader;",
        "enabled.vk12.samplerMirrorClampToEdge = VK_TRUE;":
            "enabled.vk12.samplerMirrorClampToEdge = supported.vk12.samplerMirrorClampToEdge;",
        "enabled.vk13.shaderDemoteToHelperInvocation = VK_TRUE;":
            "enabled.vk13.shaderDemoteToHelperInvocation = supported.vk13.shaderDemoteToHelperInvocation;",
        "enabled.core.features.imageCubeArray = VK_TRUE;":
            "enabled.core.features.imageCubeArray = supported.core.features.imageCubeArray;",
        "enabled.core.features.depthClamp = VK_TRUE;":
            "enabled.core.features.depthClamp = supported.core.features.depthClamp;",
        "enabled.core.features.depthBiasClamp = VK_TRUE;":
            "enabled.core.features.depthBiasClamp = supported.core.features.depthBiasClamp;",
        "enabled.core.features.fillModeNonSolid = VK_TRUE;":
            "enabled.core.features.fillModeNonSolid = supported.core.features.fillModeNonSolid;",
        "enabled.core.features.sampleRateShading = VK_TRUE;":
            "enabled.core.features.sampleRateShading = supported.core.features.sampleRateShading;",
        "enabled.core.features.shaderClipDistance = VK_TRUE;":
            "enabled.core.features.shaderClipDistance = supported.core.features.shaderClipDistance;",
        "enabled.core.features.shaderCullDistance = VK_TRUE;":
            "enabled.core.features.shaderCullDistance = supported.core.features.shaderCullDistance;",
        "enabled.core.features.textureCompressionBC = VK_TRUE;":
            "enabled.core.features.textureCompressionBC = supported.core.features.textureCompressionBC;",
        "enabled.core.features.occlusionQueryPrecise = VK_TRUE;":
            "enabled.core.features.occlusionQueryPrecise = supported.core.features.occlusionQueryPrecise;",
        "enabled.core.features.multiViewport = VK_TRUE;":
            "enabled.core.features.multiViewport = supported.core.features.multiViewport;",
        "enabled.core.features.independentBlend = VK_TRUE;":
            "enabled.core.features.independentBlend = supported.core.features.independentBlend;",
    }
    for old, new in optional_features.items():
        replace_once(device_cpp, old, new)

    replace_once(
        device_cpp,
        "    state.setPolygonMode(DecodeFillMode(D3DFILLMODE(rs[D3DRS_FILLMODE])));\n",
        "    state.setPolygonMode(g_dxvk262FillModeNonSolid\n"
        "      ? DecodeFillMode(D3DFILLMODE(rs[D3DRS_FILLMODE]))\n"
        "      : VK_POLYGON_MODE_FILL);\n"
    )

    dxso_cpp = output / "src/dxso/dxso_compiler.cpp"
    replace_once(
        dxso_cpp,
        "namespace dxvk {\n",
        "namespace dxvk {\n\n  extern bool g_dxvk262ClipDistance;\n"
    )
    replace_once(
        dxso_cpp,
        "    m_module.enableCapability(spv::CapabilityClipDistance);\n",
        "    if (g_dxvk262ClipDistance)\n"
        "      m_module.enableCapability(spv::CapabilityClipDistance);\n"
    )
    replace_once(
        dxso_cpp,
        "    this->emitLinkerOutputSetup();\n\n"
        "    this->emitVsClipping();\n",
        "    this->emitLinkerOutputSetup();\n\n"
        "    if (g_dxvk262ClipDistance)\n"
        "      this->emitVsClipping();\n"
    )

    fixed_cpp = output / "src/d3d9/d3d9_fixed_function.cpp"
    replace_once(
        fixed_cpp,
        "namespace dxvk {\n",
        "namespace dxvk {\n\n  extern bool g_dxvk262ClipDistance;\n"
    )
    replace_once(
        fixed_cpp,
        "    m_module.enableCapability(spv::CapabilityClipDistance);\n",
        "    if (g_dxvk262ClipDistance)\n"
        "      m_module.enableCapability(spv::CapabilityClipDistance);\n"
    )
    replace_once(
        fixed_cpp,
        "    if (m_vsKey.Data.Contents.VertexClipping)\n"
        "      emitVsClipping(vtx);\n",
        "    if (m_vsKey.Data.Contents.VertexClipping && g_dxvk262ClipDistance)\n"
        "      emitVsClipping(vtx);\n"
    )

    graphics_cpp = output / "src/dxvk/dxvk_graphics.cpp"
    replace_once(
        graphics_cpp,
        "namespace dxvk {\n",
        "namespace dxvk {\n\n  extern bool g_dxvk262DepthClamp;\n"
    )
    replace_once(
        graphics_cpp,
        "    rsInfo.depthClampEnable         = VK_TRUE;\n",
        "    rsInfo.depthClampEnable         = g_dxvk262DepthClamp;\n"
    )
    replace_once(
        graphics_cpp,
        "      rsInfo.depthClampEnable = !state.rs.depthClipEnable();\n",
        "      rsInfo.depthClampEnable = g_dxvk262DepthClamp && !state.rs.depthClipEnable();\n"
    )

    for relative in ("src/dxvk/dxvk_meta_copy.cpp", "src/dxvk/dxvk_meta_resolve.cpp"):
        meta_cpp = output / relative
        replace_once(
            meta_cpp,
            "namespace dxvk {\n",
            "namespace dxvk {\n\n  extern bool g_dxvk262DepthClamp;\n"
        )
        old_depth_clamp = (
            "    rsState.depthClampEnable = VK_TRUE;\n"
            if relative.endswith("meta_copy.cpp")
            else "    rsState.depthClampEnable    = VK_TRUE;\n"
        )
        if relative.endswith("meta_copy.cpp"):
            meta_text = meta_cpp.read_text()
            if meta_text.count(old_depth_clamp) != 2:
                raise SystemExit(f"DXVK 2.6.2 patch mismatch in {meta_cpp}: expected two depth-clamp states")
            meta_cpp.write_text(meta_text.replace(old_depth_clamp, "    rsState.depthClampEnable = g_dxvk262DepthClamp;\n"))
        else:
            replace_once(meta_cpp, old_depth_clamp, "    rsState.depthClampEnable = g_dxvk262DepthClamp;\n")

    # DXVK's default native logger writes to stderr. Mirror its messages to
    # logcat so the existing offline FC3 log export contains Vulkan/D3D errors.
    log_cpp = output / "src/util/log/log.cpp"
    replace_once(
        log_cpp,
        '#include "log.h"\n',
        '#include "log.h"\n#ifdef __ANDROID__\n#include <android/log.h>\n#endif\n'
    )
    replace_once(
        log_cpp,
        "          std::cerr << adjusted;\n",
        "          std::cerr << adjusted;\n"
        "#ifdef __ANDROID__\n"
        "          if (level >= LogLevel::Info)\n"
        "            __android_log_print(level >= LogLevel::Error ? ANDROID_LOG_ERROR\n"
        "              : level >= LogLevel::Warn ? ANDROID_LOG_WARN : ANDROID_LOG_INFO,\n"
        '              "DXVK", "%s", adjusted.c_str());\n'
        "#endif\n"
    )

    # Android landscape surfaces can report VK_SUBOPTIMAL_KHR persistently while
    # remaining usable. Treat it as a successful acquire/present; otherwise DXVK
    # destroys and recreates the swapchain on every frame.
    presenter_cpp = output / "src/dxvk/dxvk_presenter.cpp"
    replace_once(
        presenter_cpp,
        "    if (m_acquireStatus != VK_SUCCESS && m_swapchain)\n      Logger::info(str::format(\"Presenter: Got \", m_acquireStatus, \", recreating swapchain\"));",
        "#ifdef DXVK_WSI_ANDROID\n    if (m_acquireStatus != VK_SUCCESS && m_acquireStatus != VK_SUBOPTIMAL_KHR && m_swapchain)\n#else\n    if (m_acquireStatus != VK_SUCCESS && m_swapchain)\n#endif\n      Logger::info(str::format(\"Presenter: Got \", m_acquireStatus, \", recreating swapchain\"));"
    )
    replace_once(
        presenter_cpp,
        "    if (m_acquireStatus != VK_SUCCESS || !m_swapchain) {",
        "#ifdef DXVK_WSI_ANDROID\n    if ((m_acquireStatus != VK_SUCCESS && m_acquireStatus != VK_SUBOPTIMAL_KHR) || !m_swapchain) {\n#else\n    if (m_acquireStatus != VK_SUCCESS || !m_swapchain) {\n#endif"
    )
    replace_once(
        presenter_cpp,
        "    if (status == VK_SUCCESS) {\n      PresenterSync& nextSync = m_semaphores.at(m_frameIndex);",
        "#ifdef DXVK_WSI_ANDROID\n    if (status == VK_SUCCESS || status == VK_SUBOPTIMAL_KHR) {\n#else\n    if (status == VK_SUCCESS) {\n#endif\n      PresenterSync& nextSync = m_semaphores.at(m_frameIndex);"
    )
    replace_once(
        presenter_cpp,
        "    // Recreate the swapchain on the next acquire, even if we get suboptimal.\n    // There is no guarantee that suboptimal state is returned by both functions.\n    std::lock_guard lock(m_surfaceMutex);\n\n    if (status != VK_SUCCESS) {\n      Logger::info(str::format(\"Presenter: Got \", status, \", recreating swapchain\"));\n\n      m_dirtySwapchain = true;\n    }",
        "    // Android landscape surfaces may remain suboptimal without requiring a\n    // swapchain rebuild. Other WSI backends retain the upstream recreation policy.\n    std::lock_guard lock(m_surfaceMutex);\n\n#ifdef DXVK_WSI_ANDROID\n    if (status != VK_SUCCESS && status != VK_SUBOPTIMAL_KHR) {\n#else\n    if (status != VK_SUCCESS) {\n#endif\n      Logger::info(str::format(\"Presenter: Got \", status, \", recreating swapchain\"));\n\n      m_dirtySwapchain = true;\n    }"
    )

    # VK_SUBOPTIMAL_KHR still represents a usable frame on Android. Keep
    # DXVK's latency accounting active instead of discarding every frame sample.
    swapchain_cpp = output / "src/d3d9/d3d9_swapchain.cpp"
    replace_once(
        swapchain_cpp,
        "      if (status == VK_SUCCESS)\n        m_latencyTracker->notifyCpuPresentEnd(m_wctx->frameId);\n      else",
        "#ifdef DXVK_WSI_ANDROID\n      if (status == VK_SUCCESS || status == VK_SUBOPTIMAL_KHR)\n#else\n      if (status == VK_SUCCESS)\n#endif\n        m_latencyTracker->notifyCpuPresentEnd(m_wctx->frameId);\n      else"
    )
    replace_once(
        swapchain_cpp,
        "    if (m_latencyTracker && status == VK_SUCCESS) {",
        "#ifdef DXVK_WSI_ANDROID\n    if (m_latencyTracker && (status == VK_SUCCESS || status == VK_SUBOPTIMAL_KHR)) {\n#else\n    if (m_latencyTracker && status == VK_SUCCESS) {\n#endif"
    )

    marker = output / "DXVK_ANDROID_WSI_PATCHED"
    marker.write_text(f"upstream={PIN}\nandroid_wsi=DXVK-Android@{ANDROID_SDK_PIN}\n")
    print(f"Prepared DXVK 2.6.2 Android WSI source: {output}")
    print(f"Verified upstream revision: {revision}")

if __name__ == "__main__":
    main()
