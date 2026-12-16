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
    # Android Adreno/Turnip stability: do not enable GPL pipeline compilation
    # automatically and do not spawn one compiler worker per logical CPU. The
    # runtime profile also sets these options, but defaults must remain safe when
    # DXVK_CONFIG_FILE is supplied externally or cannot be created.
    options_cpp = output / "src/dxvk/dxvk_options.cpp"
    replace_once(
        options_cpp,
        '    numCompilerThreads    = config.getOption<int32_t> ("dxvk.numCompilerThreads",     0);',
        '    numCompilerThreads    = config.getOption<int32_t> ("dxvk.numCompilerThreads",     2);'
    )
    replace_once(
        options_cpp,
        '    enableGraphicsPipelineLibrary = config.getOption<Tristate>("dxvk.enableGraphicsPipelineLibrary", Tristate::Auto);',
        '    enableGraphicsPipelineLibrary = config.getOption<Tristate>("dxvk.enableGraphicsPipelineLibrary", Tristate::False);'
    )
    replace_once(
        options_cpp,
        '    tilerMode             = config.getOption<Tristate>("dxvk.tilerMode",              Tristate::Auto);',
        '    tilerMode             = config.getOption<Tristate>("dxvk.tilerMode",              Tristate::Auto);\n'
        '#ifdef DXVK_WSI_ANDROID\n'
        '    // Turnip/Adreno: keep shader compilation on the conservative monolithic path.\n'
        '    numCompilerThreads = 2;\n'
        '    enableGraphicsPipelineLibrary = Tristate::False;\n'
        '#endif'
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
    # Trace the exact D3D9 shader and graphics-pipeline stage that stalls on
    # mobile drivers. Missing END records distinguish SPIR-V generation,
    # VkShaderModule creation, and vkCreateGraphicsPipelines.
    replace_once(
        graphics_cpp,
        "    DxvkShaderStageInfo stageInfo(m_device);\n"
        "    stageInfo.addStage(VK_SHADER_STAGE_VERTEX_BIT, getShaderCode(m_shaders.vs, key.shState.vsInfo), &key.scState.scInfo);",
        "    DxvkShaderStageInfo stageInfo(m_device);\n"
        "    static uint32_t acPipelineSeq = 0;\n"
        "    uint32_t acPipelineId = __atomic_add_fetch(&acPipelineSeq, 1u, __ATOMIC_RELAXED);\n"
        "    Logger::info(str::format(\"DXVK_ANDROID_PIPELINE_BEGIN id=\", acPipelineId));\n"
        "    Logger::info(str::format(\"DXVK_ANDROID_SHADER_CODE_BEGIN id=\", acPipelineId, \" stage=vs\"));\n"
        "    auto acVsCode = getShaderCode(m_shaders.vs, key.shState.vsInfo);\n"
        "    uint32_t acVsDwords = acVsCode.dwords();\n"
        "    Logger::info(str::format(\"DXVK_ANDROID_SHADER_CODE_READY id=\", acPipelineId, \" stage=vs dwords=\", acVsDwords));\n"
        "    stageInfo.addStage(VK_SHADER_STAGE_VERTEX_BIT, std::move(acVsCode), &key.scState.scInfo);\n"
        "    Logger::info(str::format(\"DXVK_ANDROID_SHADER_MODULE_READY id=\", acPipelineId, \" stage=vs\"));\n"
    )
    replace_once(
        graphics_cpp,
        "    if (m_shaders.fs != nullptr)\n"
        "      stageInfo.addStage(VK_SHADER_STAGE_FRAGMENT_BIT, getShaderCode(m_shaders.fs, key.shState.fsInfo), &key.scState.scInfo);",
        "    if (m_shaders.fs != nullptr) {\n"
        "      Logger::info(str::format(\"DXVK_ANDROID_SHADER_CODE_BEGIN id=\", acPipelineId, \" stage=ps\"));\n"
        "      auto acPsCode = getShaderCode(m_shaders.fs, key.shState.fsInfo);\n"
        "      uint32_t acPsDwords = acPsCode.dwords();\n"
        "      Logger::info(str::format(\"DXVK_ANDROID_SHADER_CODE_READY id=\", acPipelineId, \" stage=ps dwords=\", acPsDwords));\n"
        "      stageInfo.addStage(VK_SHADER_STAGE_FRAGMENT_BIT, std::move(acPsCode), &key.scState.scInfo);\n"
        "      Logger::info(str::format(\"DXVK_ANDROID_SHADER_MODULE_READY id=\", acPipelineId, \" stage=ps\"));\n"
        "    }"
    )
    replace_once(
        graphics_cpp,
        "    VkResult vr = vk->vkCreateGraphicsPipelines(vk->device(), VK_NULL_HANDLE, 1, &info, nullptr, &pipeline);\n\n"
        "    if (vr != VK_SUCCESS) {\n"
        "      Logger::err(str::format(\"DxvkGraphicsPipeline: Failed to compile pipeline: \", vr));",
        "    Logger::info(str::format(\"DXVK_ANDROID_PIPELINE_CREATE_BEGIN id=\", acPipelineId, \" stages=\", stageInfo.getStageCount()));\n"
        "    VkResult vr = vk->vkCreateGraphicsPipelines(vk->device(), VK_NULL_HANDLE, 1, &info, nullptr, &pipeline);\n"
        "    Logger::info(str::format(\"DXVK_ANDROID_PIPELINE_CREATE_END id=\", acPipelineId, \" result=\", vr));\n\n"
        "    if (vr != VK_SUCCESS) {\n"
        "      Logger::err(str::format(\"DxvkGraphicsPipeline: Failed to compile pipeline: \", vr));"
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
        "    if (m_acquireStatus != VK_SUCCESS && m_acquireStatus != VK_SUBOPTIMAL_KHR && m_swapchain)\n      Logger::info(str::format(\"Presenter: Got \", m_acquireStatus, \", recreating swapchain\"));"
    )
    replace_once(
        presenter_cpp,
        "    if (m_acquireStatus != VK_SUCCESS || !m_swapchain) {",
        "    if ((m_acquireStatus != VK_SUCCESS && m_acquireStatus != VK_SUBOPTIMAL_KHR) || !m_swapchain) {"
    )
    replace_once(
        presenter_cpp,
        "    if (status == VK_SUCCESS) {\n      PresenterSync& nextSync = m_semaphores.at(m_frameIndex);",
        "    if (status == VK_SUCCESS || status == VK_SUBOPTIMAL_KHR) {\n      PresenterSync& nextSync = m_semaphores.at(m_frameIndex);"
    )
    replace_once(
        presenter_cpp,
        "    // Recreate the swapchain on the next acquire, even if we get suboptimal.\n    // There is no guarantee that suboptimal state is returned by both functions.\n    std::lock_guard lock(m_surfaceMutex);\n\n    if (status != VK_SUCCESS) {\n      Logger::info(str::format(\"Presenter: Got \", status, \", recreating swapchain\"));\n\n      m_dirtySwapchain = true;\n    }",
        "    // Android landscape surfaces may remain suboptimal without requiring a\n    // swapchain rebuild.\n    std::lock_guard lock(m_surfaceMutex);\n\n    if (status != VK_SUCCESS && status != VK_SUBOPTIMAL_KHR) {\n      Logger::info(str::format(\"Presenter: Got \", status, \", recreating swapchain\"));\n\n      m_dirtySwapchain = true;\n    }"
    )

    # VK_SUBOPTIMAL_KHR still represents a usable frame on Android. Keep
    # DXVK's latency accounting active instead of discarding every frame sample.
    swapchain_cpp = output / "src/d3d9/d3d9_swapchain.cpp"
    replace_once(
        swapchain_cpp,
        "      if (status == VK_SUCCESS)\n        m_latencyTracker->notifyCpuPresentEnd(m_wctx->frameId);\n      else",
        "      if (status == VK_SUCCESS || status == VK_SUBOPTIMAL_KHR)\n        m_latencyTracker->notifyCpuPresentEnd(m_wctx->frameId);\n      else"
    )
    replace_once(
        swapchain_cpp,
        "    if (m_latencyTracker && status == VK_SUCCESS) {",
        "    if (m_latencyTracker && (status == VK_SUCCESS || status == VK_SUBOPTIMAL_KHR)) {"
    )

    # Adreno 7xx and other mobile Vulkan drivers may omit optional scaled
    # vertex formats. Emulate UBYTE4/SHORT2/SHORT4 with UNORM/SNORM inputs and
    # a vertex-shader specialization mask, preserving the Dunia engine's data.
    spec_constants = output / "src/d3d9/d3d9_spec_constants.h"
    replace_once(
        spec_constants,
        "    SpecClipPlaneCount,     // 3 bits for 6 clip planes       | Bits : 3",
        "    SpecClipPlaneCount,     // 3 bits for 6 clip planes       | Bits : 3\n    SpecVertexInputScaledMask, // 32-bit scaled vertex input mask"
    )
    replace_once(
        spec_constants,
        "    static constexpr uint32_t MaxSpecDwords = 6;",
        "    static constexpr uint32_t MaxSpecDwords = 7;"
    )
    replace_once(
        spec_constants,
        "      { 5, 0, 3 },   // ClipPlaneCount\n    }};",
        "      { 5, 0, 3 },   // ClipPlaneCount\n      { 6, 0, 32 },  // VertexInputScaledMask\n    }};"
    )
    replace_once(
        spec_constants,
        "    uint32_t get(SpirvModule &module, uint32_t specUbo, D3D9SpecConstantId id, uint32_t bitOffset, uint32_t bitCount, uint32_t uboOverride = 0) {\n      const auto &layout = D3D9SpecializationInfo::Layout[id];",
        "    uint32_t get(SpirvModule &module, uint32_t specUbo, D3D9SpecConstantId id, uint32_t bitOffset, uint32_t bitCount, uint32_t uboOverride = 0) {\n      if (id == SpecVertexInputScaledMask)\n        return getSpecConstDword(module, D3D9SpecializationInfo::Layout[id].dwordOffset);\n      const auto &layout = D3D9SpecializationInfo::Layout[id];"
    )

    dxso_h = output / "src/dxso/dxso_compiler.h"
    replace_once(
        dxso_h,
        "  struct DxsoCompilerVsPart {\n    uint32_t functionId       = 0;\n",
        "  struct DxsoCompilerVsPart {\n    uint32_t functionId       = 0;\n    uint32_t inputScaledSpec  = 0;\n"
    )
    replace_once(
        dxso_cpp,
        "    // Main function of the vertex shader\n    m_vs.functionId = m_module.allocateId();",
        "    m_vs.inputScaledSpec = m_spec.get(m_module, m_specUbo, SpecVertexInputScaledMask, 0, 32);\n"
        "    m_module.setDebugName(m_vs.inputScaledSpec, \"vs_input_scaled\");\n\n"
        "    // Main function of the vertex shader\n    m_vs.functionId = m_module.allocateId();"
    )
    replace_once(
        dxso_cpp,
        "      workingReg.id = m_module.opVectorShuffle(getVectorTypeId(workingReg.type),\n"
        "        workingReg.id, indexVal.id, 4, indices.data());\n",
        "      workingReg.id = m_module.opVectorShuffle(getVectorTypeId(workingReg.type),\n"
        "        workingReg.id, indexVal.id, 4, indices.data());\n\n"
        "      if (m_programInfo.type() == DxsoProgramType::VertexShader && slot < 16) {\n"
        "        uint32_t u32Type  = m_module.defIntType(32, 0);\n"
        "        uint32_t bType    = m_module.defBoolType();\n"
        "        uint32_t vec4Type = getVectorTypeId(workingReg.type);\n"
        "        uint32_t bvec4    = m_module.defVectorType(bType, 4);\n"
        "        uint32_t code = m_module.opBitwiseAnd(u32Type,\n"
        "          m_module.opShiftRightLogical(u32Type, m_vs.inputScaledSpec, m_module.constu32(slot * 2)),\n"
        "          m_module.constu32(3u));\n"
        "        auto splatBool = [&](uint32_t b) {\n"
        "          std::array<uint32_t, 4> c = { b, b, b, b };\n"
        "          return m_module.opCompositeConstruct(bvec4, 4, c.data());\n"
        "        };\n"
        "        uint32_t isUbyte4 = m_module.opIEqual(bType, code, m_module.constu32(1u));\n"
        "        uint32_t isShort2 = m_module.opIEqual(bType, code, m_module.constu32(2u));\n"
        "        uint32_t isShort4 = m_module.opIEqual(bType, code, m_module.constu32(3u));\n"
        "        uint32_t isAny    = m_module.opINotEqual(bType, code, m_module.constu32(0u));\n"
        "        uint32_t scale = m_module.constvec4f32(1.0f, 1.0f, 1.0f, 1.0f);\n"
        "        scale = m_module.opSelect(vec4Type, splatBool(isUbyte4), m_module.constvec4f32(255.0f, 255.0f, 255.0f, 255.0f), scale);\n"
        "        scale = m_module.opSelect(vec4Type, splatBool(isShort2), m_module.constvec4f32(32767.0f, 32767.0f, 1.0f, 1.0f), scale);\n"
        "        scale = m_module.opSelect(vec4Type, splatBool(isShort4), m_module.constvec4f32(32767.0f, 32767.0f, 32767.0f, 32767.0f), scale);\n"
        "        uint32_t scaled  = m_module.opFMul(vec4Type, workingReg.id, scale);\n"
        "        uint32_t rounded = m_module.opRound(vec4Type, scaled);\n"
        "        workingReg.id = m_module.opSelect(vec4Type, splatBool(isAny), rounded, workingReg.id);\n"
        "      }\n"
    )

    replace_once(
        device_cpp,
        "    if (m_state.vertexDecl == nullptr) {\n      EmitCs([&cIaState = m_iaState] (DxvkContext* ctx) {\n        cIaState.streamsUsed = 0;\n        ctx->setInputLayout(0, nullptr, 0, nullptr);\n      });",
        "    if (m_state.vertexDecl == nullptr) {\n      if (m_specInfo.set<SpecVertexInputScaledMask>(0u))\n        m_flags.set(D3D9DeviceFlag::DirtySpecializationEntries);\n      EmitCs([&cIaState = m_iaState] (DxvkContext* ctx) {\n        cIaState.streamsUsed = 0;\n        ctx->setInputLayout(0, nullptr, 0, nullptr);\n      });"
    )
    replace_once(
        device_cpp,
        "      if (UseProgrammableVS())\n        vertexShader = m_state.vertexShader;\n\n      EmitCs([",
        "      if (UseProgrammableVS())\n        vertexShader = m_state.vertexShader;\n\n"
        "      uint32_t unsupScaled = 0;\n"
        "      auto vkAdapter = m_adapter->GetDXVKAdapter();\n"
        "      if (!(vkAdapter->getFormatFeatures(VK_FORMAT_R8G8B8A8_USCALED).buffer & VK_FORMAT_FEATURE_2_VERTEX_BUFFER_BIT)) unsupScaled |= 1u;\n"
        "      if (!(vkAdapter->getFormatFeatures(VK_FORMAT_R16G16_SSCALED).buffer & VK_FORMAT_FEATURE_2_VERTEX_BUFFER_BIT)) unsupScaled |= 2u;\n"
        "      if (!(vkAdapter->getFormatFeatures(VK_FORMAT_R16G16B16A16_SSCALED).buffer & VK_FORMAT_FEATURE_2_VERTEX_BUFFER_BIT)) unsupScaled |= 4u;\n"
        "\n"
        "      uint32_t scaledMask = 0;\n"
        "      const auto& elements = m_state.vertexDecl->GetElements();\n"
        "      const auto& isgn = vertexShader != nullptr\n"
        "        ? GetCommonShader(vertexShader)->GetIsgn()\n"
        "        : GetFixedFunctionIsgn();\n"
        "      for (uint32_t i = 0; i < isgn.elemCount && i < 16; i++) {\n"
        "        const auto& decl = isgn.elems[i];\n"
        "        for (const auto& element : elements) {\n"
        "          DxsoSemantic elementSemantic = { static_cast<DxsoUsage>(element.Usage), element.UsageIndex };\n"
        "          if (elementSemantic.usage == DxsoUsage::PositionT)\n"
        "            elementSemantic.usage = DxsoUsage::Position;\n"
        "          if (elementSemantic == decl.semantic) {\n"
        "            VkFormat format = DecodeDecltype(D3DDECLTYPE(element.Type));\n"
        "            if (format == VK_FORMAT_R8G8B8A8_USCALED && (unsupScaled & 1u)) scaledMask |= 1u << (i * 2);\n"
        "            else if (format == VK_FORMAT_R16G16_SSCALED && (unsupScaled & 2u)) scaledMask |= 2u << (i * 2);\n"
        "            else if (format == VK_FORMAT_R16G16B16A16_SSCALED && (unsupScaled & 4u)) scaledMask |= 3u << (i * 2);\n"
        "            break;\n"
        "          }\n"
        "        }\n"
        "      }\n"
        "      if (m_specInfo.set<SpecVertexInputScaledMask>(scaledMask))\n"
        "        m_flags.set(D3D9DeviceFlag::DirtySpecializationEntries);\n"
        "      if (unsupScaled) {\n"
        "        static bool loggedScaledFallback = false;\n"
        "        if (!loggedScaledFallback) {\n"
        "          Logger::warn(str::format(\"D3D9: scaled vertex input fallback enabled, mask=\", unsupScaled));\n"
        "          loggedScaledFallback = true;\n"
        "        }\n"
        "      }\n\n"
        "      EmitCs(["
    )
    replace_once(
        device_cpp,
        "        cStreamFreq       = streamFreq\n      ] (DxvkContext* ctx) {",
        "        cStreamFreq       = streamFreq,\n"
        "        cUnsupScaled      = unsupScaled\n"
        "      ] (DxvkContext* ctx) {"
    )
    replace_once(
        device_cpp,
        "              attrib.format  = DecodeDecltype(D3DDECLTYPE(element.Type));\n"
        "              attrib.offset  = element.Offset;",
        "              attrib.format  = DecodeDecltype(D3DDECLTYPE(element.Type));\n"
        "              if (attrib.format == VK_FORMAT_R8G8B8A8_USCALED && (cUnsupScaled & 1u))\n"
        "                attrib.format = VK_FORMAT_R8G8B8A8_UNORM;\n"
        "              else if (attrib.format == VK_FORMAT_R16G16_SSCALED && (cUnsupScaled & 2u))\n"
        "                attrib.format = VK_FORMAT_R16G16_SNORM;\n"
        "              else if (attrib.format == VK_FORMAT_R16G16B16A16_SSCALED && (cUnsupScaled & 4u))\n"
        "                attrib.format = VK_FORMAT_R16G16B16A16_SNORM;\n"
        "              attrib.offset  = element.Offset;"
    )

    # Adreno Vulkan drivers can dereference descriptor state while resetting
    # command buffers if the descriptor pools were recycled first. Reset the
    # command pools while all resources referenced by those buffers still exist.
    cmdlist_cpp = output / "src/dxvk/dxvk_cmdlist.cpp"
    replace_once(
        cmdlist_cpp,
        "  void DxvkCommandList::reset() {\n"
        "    // Free resources and other objects\n"
        "    // that are no longer in use\n"
        "    m_objectTracker.clear();",
        "  void DxvkCommandList::reset() {\n"
        "    // Android: invalidate recorded command buffers before recycling\n"
        "    // descriptor pools or releasing resources they reference.\n"
        "    m_graphicsPool->reset();\n"
        "    m_transferPool->reset();\n\n"
        "    // Free resources and other objects\n"
        "    // that are no longer in use\n"
        "    m_objectTracker.clear();"
    )
    replace_once(
        cmdlist_cpp,
        "    // Reset actual command buffers and pools\n"
        "    m_graphicsPool->reset();\n"
        "    m_transferPool->reset();",
        "    // Command buffers were reset before releasing their referenced resources."
    )

    # Keep adapter-level caps consistent with the hardware-VP device caps.
    # DXVK 2.6.2 reported zero here although GetDeviceCaps on the created HWVP
    # device reports eight, unlike the working 1.9.2b backend.
    adapter_cpp = output / "src/d3d9/d3d9_adapter.cpp"
    replace_once(
        adapter_cpp,
        "    pCaps->MaxVertexBlendMatrixIndex = 0;",
        "    pCaps->MaxVertexBlendMatrixIndex = 8;"
    )

    # D3D9 callers may wait for different command-stream sequence numbers.
    # notify_one can wake a waiter whose sequence is not complete while leaving
    # a waiter with a satisfied predicate asleep indefinitely.
    cs_cpp = output / "src/dxvk/dxvk_cs.cpp"
    replace_once(
        cs_cpp,
        "            m_condOnSync.notify_one();",
        "            m_condOnSync.notify_all();"
    )

    # Keep the surface teardown safe when Android destroys the native window
    # before the presenter has finished its lifecycle transition.
    replace_once(
        presenter_cpp,
        "    m_vki->vkDestroySurfaceKHR(m_vki->instance(), m_surface, nullptr);",
        "    if (m_surface != VK_NULL_HANDLE)\n"
        "      m_vki->vkDestroySurfaceKHR(m_vki->instance(), m_surface, nullptr);"
    )

    shader_cpp = output / "src/dxvk/dxvk_shader.cpp"
    replace_once(
        shader_cpp,
        "namespace dxvk {\n",
        "namespace dxvk {\n\n  extern bool g_dxvk262DepthClamp;\n"
    )
    replace_once(
        shader_cpp,
        "    rsInfo.depthClampEnable   = VK_TRUE;",
        "    rsInfo.depthClampEnable   = g_dxvk262DepthClamp ? VK_TRUE : VK_FALSE;"
    )

    # Match the conservative pipeline behavior of the working 1.9.2b Android
    # build. Turnip exposes GPL/cache-control, but the 2.6.2 asynchronous path
    # can fan out compilation across every CPU core before the first Present.
    dxvk_device_cpp = output / "src/dxvk/dxvk_device.cpp"
    replace_once(
        dxvk_device_cpp,
        "  bool DxvkDevice::canUseGraphicsPipelineLibrary() const {\n",
        "  bool DxvkDevice::canUseGraphicsPipelineLibrary() const {\n"
        "    return false;\n"
    )
    replace_once(
        dxvk_device_cpp,
        "  bool DxvkDevice::canUsePipelineCacheControl() const {\n",
        "  bool DxvkDevice::canUsePipelineCacheControl() const {\n"
        "    return false;\n"
    )

    pipemanager_cpp = output / "src/dxvk/dxvk_pipemanager.cpp"
    replace_once(
        pipemanager_cpp,
        "      if (m_device->config().numCompilerThreads > 0)\n"
        "        workerCount = m_device->config().numCompilerThreads;\n\n"
        "      // Number of workers that can process pipeline pipelines with normal\n",
        "      if (m_device->config().numCompilerThreads > 0)\n"
        "        workerCount = m_device->config().numCompilerThreads;\n"
        "      workerCount = std::min(workerCount, 5u);\n\n"
        "      // Number of workers that can process pipeline pipelines with normal\n"
    )
    replace_once(
        pipemanager_cpp,
        "    Logger::info(str::format(\"DXVK: Graphics pipeline libraries \",\n",
        "    Logger::info(\"DXVK Android: conservative pipeline mode (GPL/cache-control off, max 5 workers)\");\n"
        "    Logger::info(str::format(\"DXVK: Graphics pipeline libraries \",\n"
    )


    # Turnip's Android WSI reports swapchain-maintenance1, but its present-fence
    # path can leave vkQueuePresentKHR blocked for tens of seconds. DXVK has a
    # semaphore-ring fallback when this feature is disabled; use that on Android.
    adapter_cpp = output / "src/dxvk/dxvk_adapter.cpp"
    replace_once(
        adapter_cpp,
        "    enabledFeatures.extSwapchainMaintenance1.swapchainMaintenance1 =\n"
        "      m_deviceFeatures.extSwapchainMaintenance1.swapchainMaintenance1 &&\n"
        "      instance->extensions().extSurfaceMaintenance1;",
        "    enabledFeatures.extSwapchainMaintenance1.swapchainMaintenance1 =\n"
        "      m_deviceFeatures.extSwapchainMaintenance1.swapchainMaintenance1 &&\n"
        "      instance->extensions().extSurfaceMaintenance1;\n"
        "#ifdef DXVK_WSI_ANDROID\n"
        "    if (enabledFeatures.extSwapchainMaintenance1.swapchainMaintenance1)\n"
        "      Logger::warn(\"DXVK Android: disabling swapchain-maintenance1 present fences on Turnip\");\n"
        "    enabledFeatures.extSwapchainMaintenance1.swapchainMaintenance1 = VK_FALSE;\n"
        "#endif"
    )

    # Log the exact queue-present call boundary. A BEGIN without END proves that
    # the selected Vulkan driver's vkQueuePresentKHR itself is blocked.
    presenter_cpp = output / "src/dxvk/dxvk_presenter.cpp"
    replace_once(
        presenter_cpp,
        "#include <algorithm>\n",
        "#include <algorithm>\n#ifdef DXVK_WSI_ANDROID\n#include <chrono>\n#endif\n"
    )
    replace_once(
        presenter_cpp,
        "    VkResult status = m_vkd->vkQueuePresentKHR(\n"
        "      m_device->queues().graphics.queueHandle, &info);",
        "#ifdef DXVK_WSI_ANDROID\n"
        "    static uint32_t androidPresentSeq = 0;\n"
        "    uint32_t androidPresentId = __atomic_add_fetch(&androidPresentSeq, 1u, __ATOMIC_RELAXED);\n"
        "    bool androidTracePresent = androidPresentId <= 128u || (androidPresentId % 120u) == 0u;\n"
        "    auto androidPresentStart = std::chrono::steady_clock::now();\n"
        "    if (androidTracePresent)\n"
        "      Logger::info(str::format(\"DXVK_ANDROID_QUEUE_PRESENT_BEGIN id=\", androidPresentId,\n"
        "        \" mode=\", m_presentMode, \" image=\", m_imageIndex, \" frameSlot=\", m_frameIndex));\n"
        "#endif\n"
        "    VkResult status = m_vkd->vkQueuePresentKHR(\n"
        "      m_device->queues().graphics.queueHandle, &info);\n"
        "#ifdef DXVK_WSI_ANDROID\n"
        "    auto androidPresentMs = std::chrono::duration_cast<std::chrono::milliseconds>(\n"
        "      std::chrono::steady_clock::now() - androidPresentStart).count();\n"
        "    if (androidTracePresent || androidPresentMs >= 10)\n"
        "      Logger::info(str::format(\"DXVK_ANDROID_QUEUE_PRESENT_END id=\", androidPresentId,\n"
        "        \" result=\", status, \" duration_ms=\", androidPresentMs));\n"
        "#endif"
    )


    # Trace D3D9 texture allocation at the API boundary. FC3's current watchdog
    # stack is in its texture-resource factory; this distinguishes a failed
    # CreateTexture from a Vulkan initializer that never returns.
    replace_once(
        device_cpp,
        "  HRESULT STDMETHODCALLTYPE D3D9DeviceEx::CreateTexture(\n"
        "          UINT                Width,\n"
        "          UINT                Height,\n"
        "          UINT                Levels,\n"
        "          DWORD               Usage,\n"
        "          D3DFORMAT           Format,\n"
        "          D3DPOOL             Pool,\n"
        "          IDirect3DTexture9** ppTexture,\n"
        "          HANDLE*             pSharedHandle) {\n"
        "    InitReturnPtr(ppTexture);\n\n"
        "    if (unlikely(ppTexture == nullptr))\n"
        "      return D3DERR_INVALIDCALL;",
        "  HRESULT STDMETHODCALLTYPE D3D9DeviceEx::CreateTexture(\n"
        "          UINT                Width,\n"
        "          UINT                Height,\n"
        "          UINT                Levels,\n"
        "          DWORD               Usage,\n"
        "          D3DFORMAT           Format,\n"
        "          D3DPOOL             Pool,\n"
        "          IDirect3DTexture9** ppTexture,\n"
        "          HANDLE*             pSharedHandle) {\n"
        "    InitReturnPtr(ppTexture);\n"
        "#ifdef DXVK_WSI_ANDROID\n"
        "    static uint32_t androidCreateTextureSeq = 0;\n"
        "    uint32_t androidCreateTextureId = __atomic_add_fetch(&androidCreateTextureSeq, 1u, __ATOMIC_RELAXED);\n"
        "    bool androidTraceTexture = androidCreateTextureId <= 96u || (androidCreateTextureId % 120u) == 0u;\n"
        "    if (androidTraceTexture)\n"
        "      Logger::info(str::format(\"DXVK_ANDROID_CREATE_TEXTURE_BEGIN id=\", androidCreateTextureId,\n"
        "        \" size=\", Width, \"x\", Height, \" levels=\", Levels, \" usage=\", Usage,\n"
        "        \" format=\", uint32_t(Format), \" pool=\", uint32_t(Pool),\n"
        "        \" shared=\", pSharedHandle != nullptr));\n"
        "#endif\n"
        "    if (unlikely(ppTexture == nullptr)) {\n"
        "#ifdef DXVK_WSI_ANDROID\n"
        "      if (androidTraceTexture) Logger::warn(str::format(\"DXVK_ANDROID_CREATE_TEXTURE_END id=\", androidCreateTextureId, \" hr=\", uint32_t(D3DERR_INVALIDCALL), \" reason=null-output\"));\n"
        "#endif\n"
        "      return D3DERR_INVALIDCALL;\n"
        "    }"
    )
    replace_once(
        device_cpp,
        "    if (FAILED(D3D9CommonTexture::NormalizeTextureProperties(this, D3DRTYPE_TEXTURE, &desc)))\n"
        "      return D3DERR_INVALIDCALL;",
        "    HRESULT normalizeTextureHr = D3D9CommonTexture::NormalizeTextureProperties(this, D3DRTYPE_TEXTURE, &desc);\n"
        "    if (FAILED(normalizeTextureHr)) {\n"
        "#ifdef DXVK_WSI_ANDROID\n"
        "      if (androidTraceTexture) Logger::warn(str::format(\"DXVK_ANDROID_CREATE_TEXTURE_END id=\", androidCreateTextureId, \" hr=\", uint32_t(normalizeTextureHr), \" reason=normalize\"));\n"
        "#endif\n"
        "      return D3DERR_INVALIDCALL;\n"
        "    }"
    )
    replace_once(
        device_cpp,
        "      if (pSharedHandle != nullptr && Pool != D3DPOOL_DEFAULT)\n"
        "        return D3DERR_INVALIDCALL;",
        "      if (pSharedHandle != nullptr && Pool != D3DPOOL_DEFAULT) {\n"
        "#ifdef DXVK_WSI_ANDROID\n"
        "        if (androidTraceTexture) Logger::warn(str::format(\"DXVK_ANDROID_CREATE_TEXTURE_END id=\", androidCreateTextureId, \" hr=\", uint32_t(D3DERR_INVALIDCALL), \" reason=shared-pool\"));\n"
        "#endif\n"
        "        return D3DERR_INVALIDCALL;\n"
        "      }"
    )
    replace_once(
        device_cpp,
        "      *ppTexture = texture.ref();\n\n"
        "      if (desc.Pool == D3DPOOL_DEFAULT)\n"
        "        m_losableResourceCounter++;\n\n"
        "      return D3D_OK;\n"
        "    }\n"
        "    catch (const DxvkError& e) {\n"
        "      Logger::err(e.message());\n"
        "      return D3DERR_OUTOFVIDEOMEMORY;\n"
        "    }",
        "      *ppTexture = texture.ref();\n\n"
        "      if (desc.Pool == D3DPOOL_DEFAULT)\n"
        "        m_losableResourceCounter++;\n"
        "#ifdef DXVK_WSI_ANDROID\n"
        "      if (androidTraceTexture) Logger::info(str::format(\"DXVK_ANDROID_CREATE_TEXTURE_END id=\", androidCreateTextureId, \" hr=0 ptr=\", *ppTexture));\n"
        "#endif\n"
        "      return D3D_OK;\n"
        "    }\n"
        "    catch (const DxvkError& e) {\n"
        "      Logger::err(e.message());\n"
        "#ifdef DXVK_WSI_ANDROID\n"
        "      if (androidTraceTexture) Logger::err(str::format(\"DXVK_ANDROID_CREATE_TEXTURE_END id=\", androidCreateTextureId, \" hr=\", uint32_t(D3DERR_OUTOFVIDEOMEMORY), \" reason=exception\"));\n"
        "#endif\n"
        "      return D3DERR_OUTOFVIDEOMEMORY;\n"
        "    }"
    )


    # Turnip's mutable-format image creation path can stall during FC3's first
    # A8R8G8B8 render-target allocation when VkImageFormatListCreateInfo is
    # chained into vkCreateImage. Keep MUTABLE_FORMAT and DXVK's internal
    # compatible-view list, but omit the optional Vulkan format-list pNext on
    # Android. Vulkan still permits format-compatible views without that list.
    image_cpp = output / "src/dxvk/dxvk_image.cpp"
    replace_once(
        image_cpp,
        "    const DxvkFormatInfo* formatInfo = lookupFormatInfo(m_info.format);\n"
        "    small_vector<VkFormat, 4> localViewFormats;\n\n"
        "    VkImageCreateInfo imageInfo = getImageCreateInfo(usageInfo);\n\n"
        "    // Set up view format list so that drivers can better enable\n"
        "    // compression. Skip for planar formats due to validation errors.\n"
        "    VkImageFormatListCreateInfo formatList = { VK_STRUCTURE_TYPE_IMAGE_FORMAT_LIST_CREATE_INFO };\n\n"
        "    if (!(formatInfo->aspectMask & VK_IMAGE_ASPECT_PLANE_0_BIT)) {\n"
        "      if (usageInfo.viewFormatCount) {\n"
        "        for (uint32_t i = 0; i < m_viewFormats.size(); i++)\n"
        "          localViewFormats.push_back(m_viewFormats[i]);\n\n"
        "        for (uint32_t i = 0; i < usageInfo.viewFormatCount; i++) {\n"
        "          if (!isViewCompatible(usageInfo.viewFormats[i]))\n"
        "            localViewFormats.push_back(usageInfo.viewFormats[i]);\n"
        "        }\n\n"
        "        formatList.viewFormatCount = localViewFormats.size();\n"
        "        formatList.pViewFormats = localViewFormats.data();\n"
        "      } else {\n"
        "        formatList.viewFormatCount = m_viewFormats.size();\n"
        "        formatList.pViewFormats = m_viewFormats.data();\n"
        "      }\n"
        "    }\n\n"
        "    if ((m_info.flags & VK_IMAGE_CREATE_MUTABLE_FORMAT_BIT) && formatList.viewFormatCount)\n"
        "      formatList.pNext = std::exchange(imageInfo.pNext, &formatList);",
        "    VkImageCreateInfo imageInfo = getImageCreateInfo(usageInfo);\n"
        "#ifndef DXVK_WSI_ANDROID\n"
        "    const DxvkFormatInfo* formatInfo = lookupFormatInfo(m_info.format);\n"
        "    small_vector<VkFormat, 4> localViewFormats;\n\n"
        "    // Set up view format list so that drivers can better enable\n"
        "    // compression. Skip for planar formats due to validation errors.\n"
        "    VkImageFormatListCreateInfo formatList = { VK_STRUCTURE_TYPE_IMAGE_FORMAT_LIST_CREATE_INFO };\n\n"
        "    if (!(formatInfo->aspectMask & VK_IMAGE_ASPECT_PLANE_0_BIT)) {\n"
        "      if (usageInfo.viewFormatCount) {\n"
        "        for (uint32_t i = 0; i < m_viewFormats.size(); i++)\n"
        "          localViewFormats.push_back(m_viewFormats[i]);\n\n"
        "        for (uint32_t i = 0; i < usageInfo.viewFormatCount; i++) {\n"
        "          if (!isViewCompatible(usageInfo.viewFormats[i]))\n"
        "            localViewFormats.push_back(usageInfo.viewFormats[i]);\n"
        "        }\n\n"
        "        formatList.viewFormatCount = localViewFormats.size();\n"
        "        formatList.pViewFormats = localViewFormats.data();\n"
        "      } else {\n"
        "        formatList.viewFormatCount = m_viewFormats.size();\n"
        "        formatList.pViewFormats = m_viewFormats.data();\n"
        "      }\n"
        "    }\n\n"
        "    if ((m_info.flags & VK_IMAGE_CREATE_MUTABLE_FORMAT_BIT) && formatList.viewFormatCount)\n"
        "      formatList.pNext = std::exchange(imageInfo.pNext, &formatList);\n"
        "#endif"
    )

    dxvk_device_cpp = output / "src/dxvk/dxvk_device.cpp"
    replace_once(
        dxvk_device_cpp,
        "    VkImageFormatListCreateInfo formatList = { VK_STRUCTURE_TYPE_IMAGE_FORMAT_LIST_CREATE_INFO };\n\n"
        "    VkImageCreateInfo info = { VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO };",
        "#ifndef DXVK_WSI_ANDROID\n"
        "    VkImageFormatListCreateInfo formatList = { VK_STRUCTURE_TYPE_IMAGE_FORMAT_LIST_CREATE_INFO };\n"
        "#endif\n"
        "    VkImageCreateInfo info = { VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO };"
    )
    replace_once(
        dxvk_device_cpp,
        "    if (createInfo.viewFormatCount && (createInfo.viewFormatCount > 1u || createInfo.viewFormats[0] != createInfo.format)) {\n"
        "      formatList.viewFormatCount = createInfo.viewFormatCount;\n"
        "      formatList.pViewFormats = createInfo.viewFormats;\n\n"
        "      info.pNext = &formatList;\n"
        "    }",
        "#ifndef DXVK_WSI_ANDROID\n"
        "    if (createInfo.viewFormatCount && (createInfo.viewFormatCount > 1u || createInfo.viewFormats[0] != createInfo.format)) {\n"
        "      formatList.viewFormatCount = createInfo.viewFormatCount;\n"
        "      formatList.pViewFormats = createInfo.viewFormats;\n\n"
        "      info.pNext = &formatList;\n"
        "    }\n"
        "#endif"
    )

    marker = output / "DXVK_ANDROID_WSI_PATCHED"
    marker.write_text(f"upstream={PIN}\nandroid_wsi=DXVK-Android@{ANDROID_SDK_PIN}\n")
    print(f"Prepared DXVK 2.6.2 Android WSI source: {output}")
    print(f"Verified upstream revision: {revision}")

if __name__ == "__main__":
    main()
