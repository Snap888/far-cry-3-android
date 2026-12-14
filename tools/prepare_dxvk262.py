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
ANDROID_SDK_PIN = "5eb921e5ec4de2d1cc17d0a850b03ebce4dfed71"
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
        "if platform == 'android'\n  dep_displayinfo = declare_dependency()\nelse\n  dep_displayinfo = dependency(\n    'libdisplay-info',\n    version: ['>= 0.0.0', '< 0.2.0'],\n    fallback: ['libdisplay-info', 'di_dep'],\n    default_options: ['default_library=static'],\n  )\nendif"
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
        "    Direct3DCreate9On12Ex;\n    dxvkAndroidSetInstanceProcAddr;\n    dxvkAndroidSetWindow;\n    dxvkAndroidGetWindowHandle;\n    dxvkAndroidSetRenderSize;\n"
    )

    marker = output / "DXVK_ANDROID_WSI_PATCHED"
    marker.write_text(f"upstream={PIN}\nandroid_wsi=DXVK-Android@{ANDROID_SDK_PIN}\n")
    print(f"Prepared DXVK 2.6.2 Android WSI source: {output}")
    print(f"Verified upstream revision: {revision}")

if __name__ == "__main__":
    main()
