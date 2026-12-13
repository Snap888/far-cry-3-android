"""Prepare the pinned zlib-licensed DXVK native 1.9.2b for Android ARM64."""
import argparse
import hashlib
import pathlib
import shutil
import subprocess

PIN = "c8dc91fabd00cac11d697ccf07426e798393cd40"
parser = argparse.ArgumentParser()
parser.add_argument("source", type=pathlib.Path)
parser.add_argument("output", type=pathlib.Path)
args = parser.parse_args()
revision = subprocess.check_output(["git", "-C", str(args.source), "rev-parse", "HEAD"], text=True).strip()
if revision != PIN:
    raise SystemExit("Unexpected DXVK revision: " + revision)
args.output.mkdir(parents=True, exist_ok=True)
for directory in ("src", "include"):
    shutil.copytree(args.source / directory, args.output / directory, dirs_exist_ok=True)
shutil.copy2(args.source / "LICENSE", args.output / "LICENSE")
# Copy the clean-room FrameGen compute stage into the pinned DXVK shader tree.
# shaders.py then compiles it with the same Vulkan 1.1 target and SPIR-V validator.
shutil.copy2(pathlib.Path(__file__).parent / "framegen" / "motion_estimate.comp",
             args.output / "src/dxvk/shaders/framegen_motion_estimate.comp")
shutil.copy2(pathlib.Path(__file__).parent / "framegen" / "reconstruct_midpoint.comp",
             args.output / "src/dxvk/shaders/framegen_reconstruct_midpoint.comp")
shutil.copy2(pathlib.Path(__file__).parent / "framegen" / "motion_consistency.comp",
             args.output / "src/dxvk/shaders/framegen_motion_consistency.comp")
# Compile the clean-room host-side motion dispatch into the pinned DXVK target.
for source in ("framegen_backend.h", "framegen_backend.cpp", "framegen_runtime.h", "framegen_runtime.cpp"):
    shutil.copy2(pathlib.Path(__file__).parent / "framegen" / source,
                 args.output / "src/dxvk" / source)
for header in ("vulkan_android.h", "vulkan_xlib.h"):
    shutil.copy2(pathlib.Path(__file__).parent / "include" / header, args.output / "include/vulkan" / header)

def replace(path, old, new):
    file = args.output / path
    text = file.read_text()
    if old not in text:
        raise SystemExit("Patch mismatch: " + path)
    file.write_text(text.replace(old, new))

# Attach the opt-in runtime to the D3D9 swap chain. The feature stays off unless
# FC3_FRAMEGEN=1 is set; unsupported devices safely keep the ordinary present path.
replace("src/d3d9/d3d9_swapchain.h",
        '#include "d3d9_device.h"\n',
        '#include "d3d9_device.h"\n#include "../dxvk/framegen_runtime.h"\n')
replace("src/d3d9/d3d9_swapchain.h",
        '    Rc<DxvkContext>           m_context;\n',
        '    Rc<DxvkContext>           m_context;\n    DxvkFrameGenRuntime      m_frameGen;\n')
replace("src/d3d9/d3d9_swapchain.cpp",
        '    // Retrieve the image and image view to present\n    auto swapImage = m_backBuffers[0]->GetCommonTexture()->GetImage();\n    auto swapImageView = m_backBuffers[0]->GetImageView(false);\n',
        '    // Retrieve the image and image view to present\n'
        '    auto swapImage = m_backBuffers[0]->GetCommonTexture()->GetImage();\n'
        '    auto swapImageView = m_backBuffers[0]->GetImageView(false);\n'
        '    const bool frameGenRequested = env::getEnvVar("FC3_FRAMEGEN") == "1" && SyncInterval <= 1;\n'
        '    const bool frameGenHasHistory = frameGenRequested && m_frameGen.hasHistoryFor(swapImage);\n'
        '    const uint32_t presentCount = frameGenHasHistory ? 2u : (SyncInterval > 0 ? SyncInterval : 1u);\n'
        '    bool frameGenReady = false;\n')
replace("src/d3d9/d3d9_swapchain.cpp",
        '    // Bump our frame id.\n    ++m_frameId;\n\n    for (uint32_t i = 0; i < SyncInterval || i < 1; i++) {',
        '    // Bump our frame id.\n'
        '    ++m_frameId;\n\n'
        '    for (uint32_t i = 0; i < presentCount; i++) {\n'
        '      if (frameGenHasHistory && i == 1 && !frameGenReady) break;')

replace("src/d3d9/d3d9_swapchain.cpp",
        '      m_context->beginRecording(\n        m_device->createCommandList());\n\n      VkRect2D srcRect = {',
        '      m_context->beginRecording(\n        m_device->createCommandList());\n'
        '      if (frameGenRequested && i == 0)\n'
        '        frameGenReady = m_frameGen.prepareFrame(m_context.ptr(), m_device.ptr(), swapImage, swapImageView);\n'
        '      auto presentView = (frameGenReady && i == 0) ? m_frameGen.outputView() : swapImageView;\n\n'
        '      VkRect2D srcRect = {')
replace("src/d3d9/d3d9_swapchain.cpp",
        '      m_blitter->presentImage(m_context.ptr(),\n        m_imageViews.at(imageIndex), dstRect,\n        swapImageView, srcRect);',
        '      m_blitter->presentImage(m_context.ptr(),\n        m_imageViews.at(imageIndex), dstRect,\n        presentView, srcRect);')
replace("src/d3d9/d3d9_swapchain.cpp",
        '      if (i + 1 >= SyncInterval)\n        m_context->signal(m_frameLatencySignal, m_frameId);',
        '    if (i + 1 >= presentCount)\n      m_context->signal(m_frameLatencySignal, m_frameId);')
replace("src/d3d9/d3d9_swapchain.cpp",
        '    CreateBackBuffers(m_presentParams.BackBufferCount);\n\n    return D3D_OK;\n  }',
        '  CreateBackBuffers(m_presentParams.BackBufferCount);\n  m_frameGen.reset();\n  return D3D_OK;\n}')

replace("src/util/util_bit.h", "#pragma once", "#pragma once\n#include <cstdint>")
replace("src/d3d9/d3d9_device.cpp", "enabled.core.features.textureCompressionBC = VK_TRUE;", "enabled.core.features.textureCompressionBC = supported.core.features.textureCompressionBC;")

replace("src/util/util_bit.h", "#ifndef _MSC_VER", "#if defined(__i386__) || defined(__x86_64__)\n#ifndef _MSC_VER")
replace("src/util/util_bit.h", '#include "util_likely.h"', '#endif // x86 intrinsics\n#include "util_likely.h"')
replace("src/util/util_bit.h", "#elif defined(__GNUC__) || defined(__clang__)\n    uint32_t res;", "#elif defined(__aarch64__) || defined(__arm__)\n    return n ? __builtin_ctz(n) : 32;\n    #elif defined(__GNUC__) || defined(__clang__)\n    uint32_t res;")
replace("src/util/util_bit.h", "#if defined(__GNUC__) || defined(__clang__) || defined(_MSC_VER)", "#if defined(__i386__) || defined(__x86_64__)")
replace("src/util/sync/sync_spinlock.h", "_mm_pause();", '#if defined(__aarch64__) || defined(__arm__)\n        asm volatile("yield");\n#else\n        _mm_pause();\n#endif')
replace("src/util/util_vector.h", "    __m128 value = _mm_load_ps(a.data);", "#if defined(__aarch64__) || defined(__arm__)\n    for (unsigned i = 0; i < 4; ++i) result.data[i] = a.data[i] == a.data[i] ? a.data[i] : 0.0f;\n#else\n    __m128 value = _mm_load_ps(a.data);")
replace("src/util/util_vector.h", "    _mm_store_ps(result.data, value);", "    _mm_store_ps(result.data, value);\n#endif")
# Android reports VK_SUBOPTIMAL_KHR for every landscape present (the image is not
# pre-rotated; the compositor rotates it). Treating that as a failed present recreated
# the swap chain, with a vkDeviceWaitIdle, on every frame.
replace("src/d3d9/d3d9_swapchain.cpp", '    VkResult status = m_device->waitForSubmission(&m_presentStatus);\n\n    if (status != VK_SUCCESS)\n      RecreateSwapChain(m_vsync);', '    VkResult status = m_device->waitForSubmission(&m_presentStatus);\n\n    if (status != VK_SUCCESS && status != VK_SUBOPTIMAL_KHR)\n      RecreateSwapChain(m_vsync);')
# DXVK resolves Vulkan through the driver selected at runtime, not the linked loader.
replace("src/vulkan/vulkan_loader.cpp", '  static const PFN_vkGetInstanceProcAddr GetInstanceProcAddr = vkGetInstanceProcAddr;', '  // Android: the driver chosen in the launcher (system or adrenotools), see android_wsi.cpp.\n  extern "C" PFN_vkGetInstanceProcAddr dxvkAndroidGetInstanceProcAddr();\n  static PFN_vkVoidFunction GetInstanceProcAddr(VkInstance instance, const char* name) {\n    return dxvkAndroidGetInstanceProcAddr()(instance, name);\n  }')
# D3D9 sets a single viewport; Adreno 610 (Redmi Note 8) has no multiViewport.
replace("src/d3d9/d3d9_device.cpp", '    enabled.core.features.multiViewport = VK_TRUE;', '    enabled.core.features.multiViewport = supported.core.features.multiViewport;')
# Old Adreno 6xx drivers crash resetting command buffers whose descriptor pools were
# already recycled: reset them first in reset(), not later in beginRecording().
replace("src/dxvk/dxvk_cmdlist.cpp", '    if ((m_graphicsPool && m_vkd->vkResetCommandPool(m_vkd->device(), m_graphicsPool, 0) != VK_SUCCESS)\n     || (m_transferPool && m_vkd->vkResetCommandPool(m_vkd->device(), m_transferPool, 0) != VK_SUCCESS))\n      Logger::err("DxvkCommandList: Failed to reset command buffer");\n    ', '    // Command pools were reset in reset(), once the GPU finished with them.\n    ')
replace("src/dxvk/dxvk_cmdlist.cpp", '  void DxvkCommandList::reset() {\n    // Signal resources and events to\n    // avoid stalling main thread\n    m_signalTracker.reset();', '  void DxvkCommandList::reset() {\n    // Reset the command buffers while everything they reference still exists.\n    // Recycling descriptor pools and releasing resources first is legal, but\n    // the 2020 Adreno 6xx driver (Redmi Note 8, Adreno 610) then follows freed\n    // descriptor state while resetting and calls through a null pointer.\n    if ((m_graphicsPool && m_vkd->vkResetCommandPool(m_vkd->device(), m_graphicsPool, 0) != VK_SUCCESS)\n     || (m_transferPool && m_vkd->vkResetCommandPool(m_vkd->device(), m_transferPool, 0) != VK_SUCCESS))\n      Logger::err("DxvkCommandList: Failed to reset command buffer");\n\n    // Signal resources and events to\n    // avoid stalling main thread\n    m_signalTracker.reset();')
# Mali: no clip/cull distances (its compiler crashes on them) and no geometry shaders;
# PowerVR: no sample-rate shading. Enable those only where supported.
replace('src/d3d9/d3d9_device.cpp', '    enabled.core.features.shaderClipDistance = VK_TRUE;\n    enabled.core.features.shaderCullDistance = VK_TRUE;\n', '    // Mali has no clip/cull distances and its compiler crashes (null pointer in\n    // cmpbe_v2_compile_multiple_shaders) on shaders that write them, even though\n    // vkCreateDevice accepts the feature. Without it, shaders skip user clip planes.\n    enabled.core.features.shaderClipDistance = supported.core.features.shaderClipDistance;\n    enabled.core.features.shaderCullDistance = supported.core.features.shaderCullDistance;\n    g_d3d9ClipDistance = supported.core.features.shaderClipDistance;\n')
replace('src/d3d9/d3d9_device.cpp', '    enabled.core.features.geometryShader = VK_TRUE;\n', '    enabled.core.features.geometryShader = supported.core.features.geometryShader;\n')
replace('src/d3d9/d3d9_device.cpp', '    enabled.core.features.sampleRateShading = VK_TRUE;\n', '    enabled.core.features.sampleRateShading = supported.core.features.sampleRateShading;\n')
replace('src/d3d9/d3d9_device.cpp', 'namespace dxvk {\n', 'namespace dxvk {\n\n  // Whether vertex shaders may write gl_ClipDistance (set per device creation).\n  bool g_d3d9ClipDistance = true;\n')
replace('src/dxso/dxso_compiler.cpp', '  void DxsoCompiler::emitVsInit() {\n    m_module.enableCapability(spv::CapabilityClipDistance);\n', '  void DxsoCompiler::emitVsInit() {\n    if (g_d3d9ClipDistance)\n      m_module.enableCapability(spv::CapabilityClipDistance);\n')
replace('src/dxso/dxso_compiler.cpp', '    this->emitLinkerOutputSetup();\n\n    this->emitVsClipping();\n', '    this->emitLinkerOutputSetup();\n\n    if (g_d3d9ClipDistance)\n      this->emitVsClipping();\n')
replace('src/dxso/dxso_compiler.cpp', 'namespace dxvk {\n', 'namespace dxvk {\n\n  extern bool g_d3d9ClipDistance;\n')
replace('src/d3d9/d3d9_fixed_function.cpp', '    // VS Caps\n    m_module.enableCapability(spv::CapabilityClipDistance);\n', '    // VS Caps\n    if (g_d3d9ClipDistance)\n      m_module.enableCapability(spv::CapabilityClipDistance);\n')
replace('src/d3d9/d3d9_fixed_function.cpp', '    if (m_vsKey.Data.Contents.VertexClipping)\n      emitVsClipping(vtx);\n', '    if (m_vsKey.Data.Contents.VertexClipping && g_d3d9ClipDistance)\n      emitVsClipping(vtx);\n')
replace('src/d3d9/d3d9_fixed_function.cpp', 'namespace dxvk {\n', 'namespace dxvk {\n\n  extern bool g_d3d9ClipDistance;\n')
# DXVK warnings and errors reach logcat (tag DXVK) for tester reports.
replace('src/util/log/log.cpp', '#include "log.h"\n', '#include "log.h"\n#ifdef __ANDROID__\n#include <android/log.h>\n#endif\n')
replace('src/util/log/log.cpp', '        std::cerr << prefix << line << std::endl;\n', '        std::cerr << prefix << line << std::endl;\n#ifdef __ANDROID__\n        // stderr goes nowhere on Android: send warnings and errors to logcat,\n        // so tester reports (logcat.txt) show why DXVK failed.\n        if (level >= LogLevel::Warn)\n          __android_log_print(level >= LogLevel::Error ? ANDROID_LOG_ERROR : ANDROID_LOG_WARN, "DXVK", "%s", line.c_str());\n#endif\n')
# ...and the game's own log file when the app provides one (game_log.h), so they
# survive in diagnostic reports after logcat has dropped them.
replace('src/util/log/log.cpp', '#include "log.h"\n', '#include "log.h"\n#ifdef __ANDROID__\nextern "C" __attribute__((weak)) int nfsRuntimeLog(int, const char*, const char*, ...);\n#endif\n')
replace('src/util/log/log.cpp', '          __android_log_print(level >= LogLevel::Error ? ANDROID_LOG_ERROR : ANDROID_LOG_WARN, "DXVK", "%s", line.c_str());\n',
        '          (nfsRuntimeLog ? nfsRuntimeLog : __android_log_print)(level >= LogLevel::Error ? ANDROID_LOG_ERROR : ANDROID_LOG_WARN, "DXVK", "%s", line.c_str());\n')
(args.output / "version.h").write_text('#define DXVK_VERSION "native-1.9.2b-android-arm64"\n')
(args.output / "PINNED_REVISION").write_text(PIN + "\n")
print("Prepared DXVK " + PIN)

# Mali-G52/G57/G76 drivers lack depthClamp and fillModeNonSolid (CreateDevice
# D3DERR_NOTAVAILABLE): request them only when supported.
replace('src/d3d9/d3d9_device.cpp', '    enabled.core.features.depthClamp = VK_TRUE;\n', '    // Mali-G52/G57/G76 drivers have no depthClamp: D3D9 always clips depth, so\n    // pipelines only need it when the device has it (g_dxvkDepthClamp).\n    enabled.core.features.depthClamp = supported.core.features.depthClamp;\n    g_dxvkDepthClamp = supported.core.features.depthClamp;\n')
replace('src/d3d9/d3d9_device.cpp', '    enabled.core.features.fillModeNonSolid = VK_TRUE;\n', '    // Without it D3DFILL_WIREFRAME/POINT draw filled (see the rasterizer state).\n    enabled.core.features.fillModeNonSolid = supported.core.features.fillModeNonSolid;\n')
replace('src/d3d9/d3d9_device.cpp', '    state.polygonMode     = DecodeFillMode(D3DFILLMODE(rs[D3DRS_FILLMODE]));\n', '    state.polygonMode     = DecodeFillMode(D3DFILLMODE(rs[D3DRS_FILLMODE]));\n    if (!m_dxvkDevice->features().core.features.fillModeNonSolid)\n      state.polygonMode   = VK_POLYGON_MODE_FILL;\n')
replace('src/d3d9/d3d9_device.cpp', 'namespace dxvk {\n', 'namespace dxvk {\n  extern bool g_dxvkDepthClamp;\n')
replace('src/dxvk/dxvk_graphics.cpp', 'namespace dxvk {\n', 'namespace dxvk {\n  // False when the device lacks depthClamp (set before device creation).\n  bool g_dxvkDepthClamp = true;\n')
replace('src/dxvk/dxvk_graphics.cpp', '    rsInfo.depthClampEnable       = VK_TRUE;\n', '    rsInfo.depthClampEnable       = g_dxvkDepthClamp;\n')
replace('src/dxvk/dxvk_graphics.cpp', '      rsInfo.depthClampEnable = !state.rs.depthClipEnable();\n', '      rsInfo.depthClampEnable = g_dxvkDepthClamp && !state.rs.depthClipEnable();\n')
replace('src/dxvk/dxvk_meta_blit.cpp', 'namespace dxvk {\n', 'namespace dxvk {\n  extern bool g_dxvkDepthClamp;\n')
replace('src/dxvk/dxvk_meta_blit.cpp', '    rsState.depthClampEnable    = VK_TRUE;\n', '    rsState.depthClampEnable    = g_dxvkDepthClamp;\n')
replace('src/dxvk/dxvk_meta_copy.cpp', 'namespace dxvk {\n', 'namespace dxvk {\n  extern bool g_dxvkDepthClamp;\n')
replace('src/dxvk/dxvk_meta_copy.cpp', '    rsState.depthClampEnable    = VK_TRUE;\n', '    rsState.depthClampEnable    = g_dxvkDepthClamp;\n')
replace('src/dxvk/dxvk_meta_resolve.cpp', 'namespace dxvk {\n', 'namespace dxvk {\n  extern bool g_dxvkDepthClamp;\n')
replace('src/dxvk/dxvk_meta_resolve.cpp', '    rsState.depthClampEnable    = VK_TRUE;\n', '    rsState.depthClampEnable    = g_dxvkDepthClamp;\n')

# Reset on Mali: log why the swap chain could not be recreated.
replace('src/d3d9/d3d9_swapchain.cpp', '    if (m_presenter->recreateSwapChain(presenterDesc) != VK_SUCCESS)\n      throw DxvkError("D3D9SwapChainEx: Failed to recreate swap chain");\n', '    VkResult recreated = m_presenter->recreateSwapChain(presenterDesc);\n    if (recreated != VK_SUCCESS) {\n      Logger::err(str::format("D3D9SwapChainEx: Failed to recreate swap chain: ", recreated,\n        " (", presenterDesc.imageExtent.width, "x", presenterDesc.imageExtent.height, ")"));\n      throw DxvkError("D3D9SwapChainEx: Failed to recreate swap chain");\n    }\n')
# Reset after a failed back buffer allocation: no null back buffers.
replace("src/d3d9/d3d9_swapchain.cpp", '  void D3D9SwapChainEx::DestroyBackBuffers() {\n    for (auto& backBuffer : m_backBuffers)\n      backBuffer->ClearContainer();\n', '  void D3D9SwapChainEx::DestroyBackBuffers() {\n    // Entries stay null when a previous CreateBackBuffers threw half way.\n    for (auto& backBuffer : m_backBuffers)\n      if (backBuffer != nullptr)\n        backBuffer->ClearContainer();\n')
replace("src/d3d9/d3d9_swapchain.cpp", '    for (uint32_t i = 0; i < m_backBuffers.size(); i++)\n      m_backBuffers[i] = new D3D9Surface(m_parent, &desc, this);\n', '    // Android: allocating the images can fail (out of device memory on Reset,\n    // MediaTek/Unisoc reports). Leave no null entries behind for the next\n    // Reset, which used to crash in ClearContainer.\n    try {\n      for (uint32_t i = 0; i < m_backBuffers.size(); i++)\n        m_backBuffers[i] = new D3D9Surface(m_parent, &desc, this);\n    } catch (...) {\n      DestroyBackBuffers();\n      throw;\n    }\n')
# Persistent VkPipelineCache (pipeline_cache.cpp): no recompiling every pipeline each session.
replace("src/vulkan/vulkan_presenter.cpp", '    m_vkd->vkDestroySwapchainKHR(m_vkd->device(), m_swapchain, nullptr);', '    if (m_swapchain != VK_NULL_HANDLE)\n      m_vkd->vkDestroySwapchainKHR(m_vkd->device(), m_swapchain, nullptr);')
replace("src/vulkan/vulkan_presenter.cpp", '    m_vki->vkDestroySurfaceKHR(m_vki->instance(), m_surface, nullptr);', '    if (m_surface != VK_NULL_HANDLE)\n      m_vki->vkDestroySurfaceKHR(m_vki->instance(), m_surface, nullptr);\n    m_surface = VK_NULL_HANDLE;')
# PowerVR BXM (MT6855) faults inside vkCreateGraphicsPipelines: see pipeline_guard.h.
shutil.copy2(pathlib.Path(__file__).parent / "pipeline_guard.h", args.output / "src/dxvk/dxvk_pipeline_guard.h")
replace("src/dxvk/dxvk_graphics.cpp", '#include "dxvk_graphics.h"\n', '#include "dxvk_graphics.h"\n#include "dxvk_pipeline_guard.h"\n')
replace("src/dxvk/dxvk_graphics.cpp", '''    if (m_vkd->vkCreateGraphicsPipelines(m_vkd->device(),
          m_pipeMgr->m_cache->handle(), 1, &info, nullptr, &pipeline) != VK_SUCCESS) {
''', '''    VkResult createResult;
    if (m_pipeMgr->m_device->adapter()->deviceProperties().vendorID == powervr::VendorId) {
      // Valid for every driver, plainer for this one: no shared cache object, no
      // null arrays where the states are dynamic, no vertex formats it cannot fetch.
      std::array<VkViewport, DxvkLimits::MaxNumViewports> anyViewports = { };
      std::array<VkRect2D,   DxvkLimits::MaxNumViewports> anyScissors  = { };
      vpInfo.pViewports = anyViewports.data();
      vpInfo.pScissors  = anyScissors.data();
      for (uint32_t i = 0; i < state.il.attributeCount(); i++) {
        VkFormatProperties format = m_pipeMgr->m_device->adapter()->formatProperties(viAttribs[i].format);
        if (!(format.bufferFeatures & VK_FORMAT_FEATURE_VERTEX_BUFFER_BIT))
          viAttribs[i].format = VK_FORMAT_R8G8B8A8_SNORM;
      }
      createResult = powervr::guarded([&] (int level) {
        if (level >= 1) {  // No extension structures.
          rsInfo.pNext = nullptr;
          viInfo.pNext = nullptr;
        }
        if (level >= 2) {  // Only the render targets in use (the render pass declares 8).
          uint32_t used = 0;
          for (uint32_t i = 0; i < MaxNumRenderTargets; i++)
            if (passFormat.color[i].format != VK_FORMAT_UNDEFINED)
              used = i + 1;
          cbInfo.attachmentCount = used;
        }
        if (level >= 3) {  // Shaders with their default specialization constants.
          for (auto& stage : stages)
            stage.pSpecializationInfo = nullptr;
        }
        return m_vkd->vkCreateGraphicsPipelines(m_vkd->device(), VK_NULL_HANDLE, 1, &info, nullptr, &pipeline);
      });
    } else {
      // vkCreateGraphicsPipelines and the background cache writer both access
      // the same VkPipelineCache; Vulkan requires external host synchronization.
      std::lock_guard<std::mutex> cacheLock(m_pipeMgr->m_cache->accessMutex());
      createResult = m_vkd->vkCreateGraphicsPipelines(m_vkd->device(),
        m_pipeMgr->m_cache->handle(), 1, &info, nullptr, &pipeline);
    }
    if (createResult != VK_SUCCESS) {
''')
shutil.copy2(pathlib.Path(__file__).parent / "pipeline_cache.cpp", args.output / "src/dxvk/dxvk_pipecache.cpp")
shutil.copy2(pathlib.Path(__file__).parent / "pipeline_cache.h", args.output / "src/dxvk/dxvk_pipecache.h")
replace("src/dxvk/dxvk_pipemanager.cpp", '    m_cache     (new DxvkPipelineCache(device->vkd())) {', '    m_cache     (new DxvkPipelineCache(device->vkd(), device->properties().core.properties)) {')
# Checkerboard flicker on the Adreno 830 (driver 512.800.72): in single frames the second triangle
# of a full-screen pass shows other data in 2 of every 3 32-px tiles (its 3 slices). Switches for the
# experiments (environment, read once): AC_VK_RPBARRIER (default 0) = render passes wait for earlier
# shader reads (subpass dependency + explicit execution barrier, also before meta passes);
# AC_VK_HOSTBARRIER (default 0) = host-write -> all-reads memory barrier at the start of every
# command buffer (makes the GPU invalidate its caches for data the CPU wrote, e.g. UP vertices).
# None of these ended the glitches (they only reduced them); the fix draws the game's full-screen
# quads as single triangles (drawQuadAsTriangle in gfx/d3d9/d3d9_bridge.cpp). All stay off by default.
ENVFLAG = 'namespace dxvk {\n  static inline bool acEnvFlag(const char* n, bool def) { const char* e = getenv(n); return e && *e ? *e != \'0\' : def; }\n'
replace("src/dxvk/dxvk_renderpass.cpp", 'namespace dxvk {\n', ENVFLAG)
replace("src/dxvk/dxvk_context.cpp", 'namespace dxvk {\n', ENVFLAG + '''
  // AC_VK_RPFULL: full barrier after every render pass (attachment writes complete and visible to
  // everything that follows), what D3D9 drivers give implicitly.
  static inline void acRenderPassEndBarrier(const Rc<DxvkCommandList>& cmd) {
    static const bool on = acEnvFlag("AC_VK_RPFULL", false);
    if (!on) return;
    VkMemoryBarrier mb = { VK_STRUCTURE_TYPE_MEMORY_BARRIER, nullptr,
      VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT | VK_ACCESS_SHADER_WRITE_BIT,
      VK_ACCESS_INDIRECT_COMMAND_READ_BIT | VK_ACCESS_INDEX_READ_BIT | VK_ACCESS_VERTEX_ATTRIBUTE_READ_BIT
      | VK_ACCESS_UNIFORM_READ_BIT | VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT
      | VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT
      | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT
      | VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT };
    cmd->cmdPipelineBarrier(DxvkCmdBuffer::ExecBuffer, VK_PIPELINE_STAGE_ALL_GRAPHICS_BIT,
      VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 1, &mb, 0, nullptr, 0, nullptr);
  }
''')
replace("src/dxvk/dxvk_context.cpp", "m_cmd->cmdEndRenderPass();", "m_cmd->cmdEndRenderPass(); acRenderPassEndBarrier(m_cmd);")
replace("src/dxvk/dxvk_renderpass.cpp", '''        VK_SUBPASS_EXTERNAL, 0,
        renderStages, renderStages,
        0, renderAccess };''', '''        VK_SUBPASS_EXTERNAL, 0,
        renderStages | (s_acRpBarrier ? VK_PIPELINE_STAGE_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT : 0),
        renderStages,
        0, renderAccess };''')
replace("src/dxvk/dxvk_renderpass.cpp", '  VkRenderPass DxvkRenderPass::createRenderPass(const DxvkRenderPassOps& ops) {\n',
        '  VkRenderPass DxvkRenderPass::createRenderPass(const DxvkRenderPassOps& ops) {\n    static const bool s_acRpBarrier = acEnvFlag("AC_VK_RPBARRIER", false);\n')
RPB = '''    { static const bool s_acRpBarrier = acEnvFlag("AC_VK_RPBARRIER", false);
      if (s_acRpBarrier) m_cmd->cmdPipelineBarrier(DxvkCmdBuffer::ExecBuffer,
        VK_PIPELINE_STAGE_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
        VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
        0, 0, nullptr, 0, nullptr, 0, nullptr); }
'''
replace("src/dxvk/dxvk_context.cpp", '''    m_cmd->cmdBeginRenderPass(&info,
      VK_SUBPASS_CONTENTS_INLINE);''', RPB + '''    m_cmd->cmdBeginRenderPass(&info,
      VK_SUBPASS_CONTENTS_INLINE);''')
replace("src/dxvk/dxvk_context.cpp", '''    m_cmd->cmdBeginRenderPass(&info, VK_SUBPASS_CONTENTS_INLINE);''', RPB + '''    m_cmd->cmdBeginRenderPass(&info, VK_SUBPASS_CONTENTS_INLINE);''')  # meta passes (blit, clear, resolve)
replace("src/dxvk/dxvk_context.cpp", '''    m_cmd = cmdList;
    m_cmd->beginRecording();
''', '''    m_cmd = cmdList;
    m_cmd->beginRecording();
    { static const bool s_acHostBarrier = acEnvFlag("AC_VK_HOSTBARRIER", false);
      if (s_acHostBarrier) {
        VkMemoryBarrier mb = { VK_STRUCTURE_TYPE_MEMORY_BARRIER, nullptr, VK_ACCESS_HOST_WRITE_BIT,
          VK_ACCESS_INDIRECT_COMMAND_READ_BIT | VK_ACCESS_INDEX_READ_BIT | VK_ACCESS_VERTEX_ATTRIBUTE_READ_BIT
          | VK_ACCESS_UNIFORM_READ_BIT | VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_TRANSFER_READ_BIT };
        m_cmd->cmdPipelineBarrier(DxvkCmdBuffer::ExecBuffer, VK_PIPELINE_STAGE_HOST_BIT,
          VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 1, &mb, 0, nullptr, 0, nullptr);
      } }
''')
# AC_VK_PRESENTWAIT=1 (diagnostic): after every Present wait until the GPU is idle, so the CPU never
# writes the next frame's data while the GPU still renders the previous one.
replace("src/d3d9/d3d9_swapchain.cpp", "    SyncFrameLatency();\n", """    SyncFrameLatency();
    { static const bool s_acPresentWait = [] { const char* e = getenv("AC_VK_PRESENTWAIT"); return e && *e == '1'; }();
      if (s_acPresentWait) { m_parent->SynchronizeCsThread(); m_device->waitForIdle(); } }
""")
# AC_VK_ACQFENCE=1 (experiment): acquire swap chain images with a fence as well and wait for it on the
# CPU, so the image is never written while the compositor may still read it.
replace("src/vulkan/vulkan_presenter.cpp", '#include "vulkan_presenter.h"\n', '#include "vulkan_presenter.h"\n#include <atomic>\n#include <chrono>\nextern "C" int acBridgeLog(int, const char*, const char*, ...) __attribute__((weak));\n')
replace("src/vulkan/vulkan_presenter.cpp", 'namespace dxvk::vk {\n', """namespace dxvk::vk {
  using WsiClock = std::chrono::steady_clock;
  static std::atomic<uint64_t> g_wsiAcquireNs{0}, g_wsiQueuePresentNs{0},
    g_wsiPrefetchNs{0}, g_wsiLimiterNs{0};
  static std::atomic<uint32_t> g_wsiSamples{0};
""")
replace("src/vulkan/vulkan_presenter.cpp", """    if (m_acquireStatus == VK_NOT_READY) {
      m_acquireStatus = m_vkd->vkAcquireNextImageKHR(m_vkd->device(),
        m_swapchain, std::numeric_limits<uint64_t>::max(),
        sync.acquire, VK_NULL_HANDLE, &m_imageIndex);
    }""", """    if (m_acquireStatus == VK_NOT_READY) {
      const auto start = WsiClock::now();
      m_acquireStatus = m_vkd->vkAcquireNextImageKHR(m_vkd->device(),
        m_swapchain, std::numeric_limits<uint64_t>::max(),
        sync.acquire, VK_NULL_HANDLE, &m_imageIndex);
      g_wsiAcquireNs.fetch_add(uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(
        WsiClock::now() - start).count()), std::memory_order_relaxed);
    }""")
replace("src/vulkan/vulkan_presenter.cpp", """    VkResult status = m_vkd->vkQueuePresentKHR(m_device.queue, &info);""", """    const auto queueStart = WsiClock::now();
    VkResult status = m_vkd->vkQueuePresentKHR(m_device.queue, &info);
    g_wsiQueuePresentNs.fetch_add(uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(
      WsiClock::now() - queueStart).count()), std::memory_order_relaxed);""")
replace("src/vulkan/vulkan_presenter.cpp", """    m_acquireStatus = m_vkd->vkAcquireNextImageKHR(m_vkd->device(),
      m_swapchain, std::numeric_limits<uint64_t>::max(),
      sync.acquire, VK_NULL_HANDLE, &m_imageIndex);""", """    // Prefetch without blocking the Present call. If no image is immediately
    // available, acquireNextImage() performs the normal blocking acquire when
    // the application actually needs the next back buffer.
    const auto prefetchStart = WsiClock::now();
    m_acquireStatus = m_vkd->vkAcquireNextImageKHR(m_vkd->device(),
      m_swapchain, 0, sync.acquire, VK_NULL_HANDLE, &m_imageIndex);
    g_wsiPrefetchNs.fetch_add(uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(
      WsiClock::now() - prefetchStart).count()), std::memory_order_relaxed);
    // A zero-timeout acquire is allowed to return VK_TIMEOUT (not only
    // VK_NOT_READY). Normalize both to the presenter's retry sentinel so the
    // next application acquire performs the ordinary blocking wait. Without
    // this, the presenter can propagate VK_TIMEOUT as a frame-acquire failure.
    if (m_acquireStatus == VK_TIMEOUT)
      m_acquireStatus = VK_NOT_READY;""")
replace("src/vulkan/vulkan_presenter.cpp", """    m_fpsLimiter.delay(vsync);
    return status;""", """    const auto limiterStart = WsiClock::now();
    m_fpsLimiter.delay(vsync);
    g_wsiLimiterNs.fetch_add(uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(
      WsiClock::now() - limiterStart).count()), std::memory_order_relaxed);
    if ((g_wsiSamples.fetch_add(1, std::memory_order_relaxed) + 1) % 120 == 0) {
      const double divisor = 120000000.0; // 120 frames * 1e6 ns/ms -> average milliseconds per frame
      const double acquireMs = double(g_wsiAcquireNs.exchange(0, std::memory_order_relaxed)) / divisor;
      const double queuePresentMs = double(g_wsiQueuePresentNs.exchange(0, std::memory_order_relaxed)) / divisor;
      const double preAcquireMs = double(g_wsiPrefetchNs.exchange(0, std::memory_order_relaxed)) / divisor;
      const double limiterMs = double(g_wsiLimiterNs.exchange(0, std::memory_order_relaxed)) / divisor;
      Logger::info(str::format("DXVK WSI avg/120 frames: acquire=", acquireMs,
        " ms queuePresent=", queuePresentMs, " ms preAcquire=", preAcquireMs,
        " ms limiter=", limiterMs, " ms"));
      // DXVK's own info log is separate from fc3recomp.log.txt. Mirror this
      // one low-frequency sample into the game's runtime log for tester reports.
      if (acBridgeLog)
        acBridgeLog(4, "DXVK", "DXVK WSI avg/120 frames: acquire=%.3f ms queuePresent=%.3f ms preAcquire=%.3f ms limiter=%.3f ms",
          acquireMs, queuePresentMs, preAcquireMs, limiterMs);
    }
    return status;""")
replace("src/vulkan/vulkan_presenter.cpp", 'namespace dxvk::vk {\n', """namespace dxvk::vk {

  static VkFence acAcquireFence(const Rc<DeviceFn>& vkd) {
    static const bool on = [] { const char* e = getenv("AC_VK_ACQFENCE"); return e && *e == '1'; }();
    static VkFence fence = VK_NULL_HANDLE;
    if (on && fence == VK_NULL_HANDLE) {
      VkFenceCreateInfo info = { VK_STRUCTURE_TYPE_FENCE_CREATE_INFO, nullptr, 0 };
      if (vkd->vkCreateFence(vkd->device(), &info, nullptr, &fence) != VK_SUCCESS)
        fence = VK_NULL_HANDLE;
    }
    return on ? fence : VK_NULL_HANDLE;
  }

  static void acAcquireWait(const Rc<DeviceFn>& vkd, VkResult status) {
    VkFence fence = acAcquireFence(vkd);
    if (fence == VK_NULL_HANDLE)
      return;
    if (status == VK_SUCCESS || status == VK_SUBOPTIMAL_KHR)
      vkd->vkWaitForFences(vkd->device(), 1, &fence, VK_TRUE, ~0ull);
    vkd->vkResetFences(vkd->device(), 1, &fence);
  }
""")
replace("src/vulkan/vulkan_presenter.cpp", "sync.acquire, VK_NULL_HANDLE, &m_imageIndex);", "sync.acquire, acAcquireFence(m_vkd), &m_imageIndex);\n    acAcquireWait(m_vkd, m_acquireStatus);")
# Select a deterministic Android present mode when requested in the launcher.
# MAILBOX is optional; Presenter::pickPresentMode falls back to Vulkan-guaranteed FIFO.
replace("src/d3d9/d3d9_swapchain.cpp", '#include "d3d9_swapchain.h"\n',
        '#include "d3d9_swapchain.h"\n#include <cstdlib>\n#include <cstring>\n')
replace("src/d3d9/d3d9_swapchain.cpp", '''  uint32_t D3D9SwapChainEx::PickPresentModes(
          BOOL                      Vsync,
          VkPresentModeKHR*         pDstModes) {
    uint32_t n = 0;

    if (Vsync) {
      if (m_parent->GetOptions()->tearFree == Tristate::False)
        pDstModes[n++] = VK_PRESENT_MODE_FIFO_RELAXED_KHR;
      pDstModes[n++] = VK_PRESENT_MODE_FIFO_KHR;
    } else {
      if (m_parent->GetOptions()->tearFree != Tristate::True)
        pDstModes[n++] = VK_PRESENT_MODE_IMMEDIATE_KHR;
      pDstModes[n++] = VK_PRESENT_MODE_MAILBOX_KHR;
    }

    return n;
  }''', '''  uint32_t D3D9SwapChainEx::PickPresentModes(
          BOOL                      Vsync,
          VkPresentModeKHR*         pDstModes) {
    const char* requested = std::getenv("FC3_PRESENT_MODE");
    if (requested && std::strcmp(requested, "FIFO") == 0) {
      pDstModes[0] = VK_PRESENT_MODE_FIFO_KHR;
      return 1;
    }
    if (requested && std::strcmp(requested, "MAILBOX") == 0) {
      // MAILBOX is optional. Presenter::pickPresentMode guarantees FIFO fallback.
      pDstModes[0] = VK_PRESENT_MODE_MAILBOX_KHR;
      return 1;
    }

    uint32_t n = 0;
    if (Vsync) {
      if (m_parent->GetOptions()->tearFree == Tristate::False)
        pDstModes[n++] = VK_PRESENT_MODE_FIFO_RELAXED_KHR;
      pDstModes[n++] = VK_PRESENT_MODE_FIFO_KHR;
    } else {
      if (m_parent->GetOptions()->tearFree != Tristate::True)
        pDstModes[n++] = VK_PRESENT_MODE_IMMEDIATE_KHR;
      pDstModes[n++] = VK_PRESENT_MODE_MAILBOX_KHR;
    }
    return n;
  }''')

# Report render-target feedback loops (a texture sampled while it is the bound render
# target or depth buffer) once per texture: on tilers these are where stale data shows up.
replace("src/d3d9/d3d9_device.cpp", '''        m_activeHazardsRT |= 1 << rtIdx;
      }''', '''        m_activeHazardsRT |= 1 << rtIdx;
        static std::unordered_set<const void*> s_loggedRT;
        if (s_loggedRT.size() < 32 && s_loggedRT.insert(rtSurf->GetCommonTexture()).second) {
          auto d = rtSurf->GetCommonTexture()->Desc();
          Logger::warn(str::format("D3D9: render target ", rtIdx, " sampled by s", samplerIdx, " (", d->Width, "x", d->Height, " fmt ", uint32_t(d->Format), ")"));
        }
      }''')
replace("src/d3d9/d3d9_device.cpp", '''        m_activeHazardsDS |= 1 << samplerIdx;''', '''        m_activeHazardsDS |= 1 << samplerIdx;
        static std::unordered_set<const void*> s_loggedDS;
        if (s_loggedDS.size() < 32 && s_loggedDS.insert(dsBase).second) {
          auto d = m_state.depthStencil->GetCommonTexture()->Desc();
          Logger::warn(str::format("D3D9: depth buffer sampled by s", samplerIdx, " (", d->Width, "x", d->Height, " fmt ", uint32_t(d->Format), ")"));
        }''')
replace("src/d3d9/d3d9_device.cpp", '#include "d3d9_device.h"\n', '#include "d3d9_device.h"\n#include <unordered_set>\n')
# Mobile Vulkan drivers (Adreno 730/740/750/830, Mali, PowerVR) omit optional
# *_USCALED / *_SSCALED vertex buffer formats (UBYTE4, SHORT2, SHORT4). Far Cry 2's
# Dunia engine uses UBYTE4 for terrain/mesh positions and SHORT2/SHORT4 for UVs/tangents,
# so unsupported scaled formats drop all opaque terrain, vehicle, and character geometry.
# Emulate unsupported scaled formats via mandatory UNORM/SNORM + a VS specialization
# constant (VertexInputScaledMask = 11, 2 bits per input slot 0..15) that rescales
# and rounds back to exact integer float values in the vertex shader.
replace("src/d3d9/d3d9_spec_constants.h",
        "    SamplerDepthMode  = 10,\n  };",
        "    SamplerDepthMode      = 10,\n    VertexInputScaledMask = 11,\n  };")
replace("src/dxso/dxso_compiler.h",
        "    uint32_t functionId       = 0;\n",
        "    uint32_t functionId       = 0;\n    uint32_t inputScaledSpec  = 0;\n")
replace("src/dxso/dxso_compiler.cpp",
        '    // Main function of the vertex shader\n    m_vs.functionId = m_module.allocateId();',
        '    m_vs.inputScaledSpec = m_module.specConst32(m_module.defIntType(32, 0), 0);\n'
        '    m_module.decorateSpecId(m_vs.inputScaledSpec, getSpecId(D3D9SpecConstantId::VertexInputScaledMask));\n'
        '    m_module.setDebugName(m_vs.inputScaledSpec, "vs_input_scaled");\n\n'
        '    // Main function of the vertex shader\n    m_vs.functionId = m_module.allocateId();')
replace("src/dxso/dxso_compiler.cpp",
        '      workingReg.id = m_module.opVectorShuffle(getVectorTypeId(workingReg.type),\n'
        '        workingReg.id, indexVal.id, 4, indices.data());\n',
        '      workingReg.id = m_module.opVectorShuffle(getVectorTypeId(workingReg.type),\n'
        '        workingReg.id, indexVal.id, 4, indices.data());\n\n'
        '      if (m_programInfo.type() == DxsoProgramType::VertexShader && slot < 16) {\n'
        '        uint32_t u32Type  = m_module.defIntType(32, 0);\n'
        '        uint32_t bType    = m_module.defBoolType();\n'
        '        uint32_t vec4Type = getVectorTypeId(workingReg.type);\n'
        '        uint32_t bvec4    = m_module.defVectorType(bType, 4);\n'
        '        uint32_t code = m_module.opBitwiseAnd(u32Type,\n'
        '          m_module.opShiftRightLogical(u32Type, m_vs.inputScaledSpec, m_module.constu32(slot * 2)),\n'
        '          m_module.constu32(3u));\n'
        '        auto splatBool = [&](uint32_t b) {\n'
        '          std::array<uint32_t, 4> c = { b, b, b, b };\n'
        '          return m_module.opCompositeConstruct(bvec4, 4, c.data());\n'
        '        };\n'
        '        uint32_t isUbyte4 = m_module.opIEqual(bType, code, m_module.constu32(1u));\n'
        '        uint32_t isShort2 = m_module.opIEqual(bType, code, m_module.constu32(2u));\n'
        '        uint32_t isShort4 = m_module.opIEqual(bType, code, m_module.constu32(3u));\n'
        '        uint32_t isAny    = m_module.opINotEqual(bType, code, m_module.constu32(0u));\n'
        '        uint32_t scale = m_module.constvec4f32(1.0f, 1.0f, 1.0f, 1.0f);\n'
        '        scale = m_module.opSelect(vec4Type, splatBool(isUbyte4), m_module.constvec4f32(255.0f, 255.0f, 255.0f, 255.0f), scale);\n'
        '        scale = m_module.opSelect(vec4Type, splatBool(isShort2), m_module.constvec4f32(32767.0f, 32767.0f, 1.0f, 1.0f), scale);\n'
        '        scale = m_module.opSelect(vec4Type, splatBool(isShort4), m_module.constvec4f32(32767.0f, 32767.0f, 32767.0f, 32767.0f), scale);\n'
        '        uint32_t scaled  = m_module.opFMul(vec4Type, workingReg.id, scale);\n'
        '        uint32_t rounded = m_module.opRound(vec4Type, scaled);\n'
        '        workingReg.id = m_module.opSelect(vec4Type, splatBool(isAny), rounded, workingReg.id);\n'
        '      }\n')
replace("src/d3d9/d3d9_device.cpp",
        '      EmitCs([&cIaState = m_iaState] (DxvkContext* ctx) {\n'
        '        cIaState.streamsUsed = 0;\n'
        '        ctx->setInputLayout(0, nullptr, 0, nullptr);\n'
        '      });',
        '      EmitCs([&cIaState = m_iaState] (DxvkContext* ctx) {\n'
        '        cIaState.streamsUsed = 0;\n'
        '        ctx->setInputLayout(0, nullptr, 0, nullptr);\n'
        '        ctx->setSpecConstant(VK_PIPELINE_BIND_POINT_GRAPHICS, D3D9SpecConstantId::VertexInputScaledMask, 0u);\n'
        '      });')
replace("src/d3d9/d3d9_device.cpp",
        '      EmitCs([\n'
        '        &cIaState         = m_iaState,\n'
        '        cVertexDecl       = std::move(vertexDecl),\n'
        '        cVertexShader     = std::move(vertexShader),\n'
        '        cStreamsInstanced = m_instancedData,\n'
        '        cStreamFreq       = streamFreq\n'
        '      ] (DxvkContext* ctx) {\n'
        '        cIaState.streamsInstanced = cStreamsInstanced;\n'
        '        cIaState.streamsUsed      = 0;',
        '      uint32_t unsupScaled = 0;\n'
        '      {\n'
        '        auto vkAdapter = m_adapter->GetDXVKAdapter();\n'
        '        if (!(vkAdapter->formatProperties(VK_FORMAT_R8G8B8A8_USCALED).bufferFeatures & VK_FORMAT_FEATURE_VERTEX_BUFFER_BIT)) unsupScaled |= 1u;\n'
        '        if (!(vkAdapter->formatProperties(VK_FORMAT_R16G16_SSCALED).bufferFeatures & VK_FORMAT_FEATURE_VERTEX_BUFFER_BIT)) unsupScaled |= 2u;\n'
        '        if (!(vkAdapter->formatProperties(VK_FORMAT_R16G16B16A16_SSCALED).bufferFeatures & VK_FORMAT_FEATURE_VERTEX_BUFFER_BIT)) unsupScaled |= 4u;\n'
        '      }\n\n'
        '      EmitCs([\n'
        '        &cIaState         = m_iaState,\n'
        '        cVertexDecl       = std::move(vertexDecl),\n'
        '        cVertexShader     = std::move(vertexShader),\n'
        '        cStreamsInstanced = m_instancedData,\n'
        '        cStreamFreq       = streamFreq,\n'
        '        cUnsupScaled      = unsupScaled\n'
        '      ] (DxvkContext* ctx) {\n'
        '        cIaState.streamsInstanced = cStreamsInstanced;\n'
        '        cIaState.streamsUsed      = 0;\n'
        '        uint32_t scaledMask       = 0;')
replace("src/d3d9/d3d9_device.cpp",
        '              attrib.format  = DecodeDecltype(D3DDECLTYPE(element.Type));\n'
        '              attrib.offset  = element.Offset;',
        '              attrib.format  = DecodeDecltype(D3DDECLTYPE(element.Type));\n'
        '              if (attrib.format == VK_FORMAT_R8G8B8A8_USCALED && (cUnsupScaled & 1u)) {\n'
        '                attrib.format = VK_FORMAT_R8G8B8A8_UNORM;\n'
        '                if (i < 16) scaledMask |= 1u << (i * 2);\n'
        '              } else if (attrib.format == VK_FORMAT_R16G16_SSCALED && (cUnsupScaled & 2u)) {\n'
        '                attrib.format = VK_FORMAT_R16G16_SNORM;\n'
        '                if (i < 16) scaledMask |= 2u << (i * 2);\n'
        '              } else if (attrib.format == VK_FORMAT_R16G16B16A16_SSCALED && (cUnsupScaled & 4u)) {\n'
        '                attrib.format = VK_FORMAT_R16G16B16A16_SNORM;\n'
        '                if (i < 16) scaledMask |= 3u << (i * 2);\n'
        '              }\n'
        '              attrib.offset  = element.Offset;')
replace("src/d3d9/d3d9_device.cpp",
        '        ctx->setInputLayout(\n'
        '          attrCount, attrList.data(),\n'
        '          bindCount, bindList.data());\n'
        '      });',
        '        ctx->setInputLayout(\n'
        '          attrCount, attrList.data(),\n'
        '          bindCount, bindList.data());\n'
        '        ctx->setSpecConstant(VK_PIPELINE_BIND_POINT_GRAPHICS, D3D9SpecConstantId::VertexInputScaledMask, scaledMask);\n'
        '      });')
(args.output / "ANDROID_PREPARE_SHA256").write_text(hashlib.sha256(pathlib.Path(__file__).read_bytes()).hexdigest() + "\n", encoding="ascii")
