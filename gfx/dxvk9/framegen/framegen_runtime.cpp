#include "framegen_runtime.h"
#include "../util/log/log.h"

#include <algorithm>
#include <atomic>
#include <chrono>

namespace dxvk {

namespace {
std::atomic<uint64_t> g_frameGenAttempts{0};
std::atomic<uint64_t> g_frameGenGenerated{0};
std::atomic<uint64_t> g_frameGenPrimed{0};
std::atomic<uint64_t> g_frameGenUnsupported{0};
std::atomic<uint32_t> g_frameGenState{0}; // 0 idle/off, 1 priming, 2 active, 3 unsupported
// CPU-side command-recording cost only; these are not GPU execution timestamps.
std::atomic<uint64_t> g_frameGenGpuMotionNs{0};
std::atomic<uint64_t> g_frameGenGpuLogForwardNs{0};
std::atomic<uint64_t> g_frameGenGpuLogBackwardNs{0};
std::atomic<uint64_t> g_frameGenGpuLogConsistencyNs{0};
std::atomic<uint64_t> g_frameGenGpuLogReconstructNs{0};
std::atomic<uint64_t> g_frameGenGpuLogHistoryNs{0};
std::atomic<uint64_t> g_frameGenGpuConsistencyNs{0};
std::atomic<uint64_t> g_frameGenGpuReconstructNs{0};
std::atomic<uint64_t> g_frameGenGpuHistoryCopyNs{0};
std::atomic<uint64_t> g_frameGenGpuSamples{0};
std::atomic<uint64_t> g_frameGenMotionSubmitNs{0};
std::atomic<uint64_t> g_frameGenConsistencySubmitNs{0};
std::atomic<uint64_t> g_frameGenReconstructSubmitNs{0};
std::atomic<uint64_t> g_frameGenHistoryCopyNs{0};
std::atomic<uint64_t> g_frameGenTotalSubmitNs{0};
using FrameGenClock = std::chrono::steady_clock;
static uint64_t frameGenElapsedNs(FrameGenClock::time_point start) {
  return uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(
    FrameGenClock::now() - start).count());
}
}

extern "C" void dxvkFrameGenGetStats(
    uint64_t* attempts, uint64_t* generated, uint64_t* primed,
    uint64_t* unsupported, uint32_t* state) {
  if (attempts) *attempts = g_frameGenAttempts.load(std::memory_order_relaxed);
  if (generated) *generated = g_frameGenGenerated.load(std::memory_order_relaxed);
  if (primed) *primed = g_frameGenPrimed.load(std::memory_order_relaxed);
  if (unsupported) *unsupported = g_frameGenUnsupported.load(std::memory_order_relaxed);
  if (state) *state = g_frameGenState.load(std::memory_order_relaxed);
}

extern "C" void dxvkFrameGenGetTiming(
    uint64_t* motionNs, uint64_t* consistencyNs, uint64_t* reconstructNs,
    uint64_t* historyCopyNs, uint64_t* totalSubmitNs) {
  if (motionNs) *motionNs = g_frameGenMotionSubmitNs.load(std::memory_order_relaxed);
  if (consistencyNs) *consistencyNs = g_frameGenConsistencySubmitNs.load(std::memory_order_relaxed);
  if (reconstructNs) *reconstructNs = g_frameGenReconstructSubmitNs.load(std::memory_order_relaxed);
  if (historyCopyNs) *historyCopyNs = g_frameGenHistoryCopyNs.load(std::memory_order_relaxed);
  if (totalSubmitNs) *totalSubmitNs = g_frameGenTotalSubmitNs.load(std::memory_order_relaxed);
}

extern "C" void dxvkFrameGenGetGpuTiming(
    uint64_t* motionNs, uint64_t* consistencyNs, uint64_t* reconstructNs,
    uint64_t* historyCopyNs, uint64_t* samples) {
  if (motionNs) *motionNs = g_frameGenGpuMotionNs.load(std::memory_order_relaxed);
  if (consistencyNs) *consistencyNs = g_frameGenGpuConsistencyNs.load(std::memory_order_relaxed);
  if (reconstructNs) *reconstructNs = g_frameGenGpuReconstructNs.load(std::memory_order_relaxed);
  if (historyCopyNs) *historyCopyNs = g_frameGenGpuHistoryCopyNs.load(std::memory_order_relaxed);
  if (samples) *samples = g_frameGenGpuSamples.load(std::memory_order_relaxed);
}

void DxvkFrameGenRuntime::collectGpuTimings(GpuTimingSlot& slot) {
  if (!slot.pending)
    return;
  DxvkQueryData beginData[GpuTimingStageCount] = { };
  DxvkQueryData endData[GpuTimingStageCount] = { };
  for (uint32_t i = 0; i < GpuTimingStageCount; i++) {
    const auto beginStatus = slot.start[i]->getData(beginData[i]);
    const auto endStatus = slot.end[i]->getData(endData[i]);
    if (beginStatus == DxvkGpuQueryStatus::Pending || endStatus == DxvkGpuQueryStatus::Pending)
      return;
    if (beginStatus != DxvkGpuQueryStatus::Available || endStatus != DxvkGpuQueryStatus::Available) {
      slot.pending = false;
      return;
    }
  }
  uint64_t elapsed[GpuTimingStageCount] = { };
  for (uint32_t i = 0; i < GpuTimingStageCount; i++) {
    const uint64_t ticks = endData[i].timestamp.time - beginData[i].timestamp.time;
    elapsed[i] = uint64_t(double(ticks) * double(m_timestampPeriod));
  }
  g_frameGenGpuMotionNs.fetch_add(elapsed[0] + elapsed[1], std::memory_order_relaxed);
  g_frameGenGpuConsistencyNs.fetch_add(elapsed[2], std::memory_order_relaxed);
  g_frameGenGpuReconstructNs.fetch_add(elapsed[3], std::memory_order_relaxed);
  g_frameGenGpuHistoryCopyNs.fetch_add(elapsed[4], std::memory_order_relaxed);
  g_frameGenGpuLogForwardNs.fetch_add(elapsed[0], std::memory_order_relaxed);
  g_frameGenGpuLogBackwardNs.fetch_add(elapsed[1], std::memory_order_relaxed);
  g_frameGenGpuLogConsistencyNs.fetch_add(elapsed[2], std::memory_order_relaxed);
  g_frameGenGpuLogReconstructNs.fetch_add(elapsed[3], std::memory_order_relaxed);
  g_frameGenGpuLogHistoryNs.fetch_add(elapsed[4], std::memory_order_relaxed);
  const uint64_t sample = g_frameGenGpuSamples.fetch_add(1, std::memory_order_relaxed) + 1;
  if (sample % 120 == 0) {
    const double divisor = 120000.0; // ns -> average ms per completed GPU sample
    Logger::info(str::format("FC3 FrameGen GPU avg/120 samples: forward=",
      double(g_frameGenGpuLogForwardNs.exchange(0, std::memory_order_relaxed)) / divisor,
      " ms backward=", double(g_frameGenGpuLogBackwardNs.exchange(0, std::memory_order_relaxed)) / divisor,
      " ms consistency=", double(g_frameGenGpuLogConsistencyNs.exchange(0, std::memory_order_relaxed)) / divisor,
      " ms reconstruct=", double(g_frameGenGpuLogReconstructNs.exchange(0, std::memory_order_relaxed)) / divisor,
      " ms history=", double(g_frameGenGpuLogHistoryNs.exchange(0, std::memory_order_relaxed)) / divisor, " ms"));
  }
  slot.pending = false;
}

void DxvkFrameGenRuntime::reset() {
  g_frameGenState.store(0, std::memory_order_relaxed);
  m_historyValid = false;
  m_unavailable = false;
  m_device = nullptr;
  m_extent = { 0, 0, 0 };
  m_sourceFormat = VK_FORMAT_UNDEFINED;
  m_motionShader = nullptr;
  m_consistencyShader = nullptr;
  m_reconstructShader = nullptr;
  m_sampler = nullptr;
  m_historyImage = nullptr;
  m_historyView = nullptr;
  m_outputImage = nullptr;
  m_outputStorageView = nullptr;
  m_outputView = nullptr;
  m_forwardMotion = nullptr;
  m_backwardMotion = nullptr;
  m_consistentMotion = nullptr;
  for (auto& slot : m_gpuTimingSlots) {
    slot.pending = false;
    for (auto& query : slot.start) query = nullptr;
    for (auto& query : slot.end) query = nullptr;
  }
  m_gpuTimingCursor = 0;
  m_timestampPeriod = 0.0f;
}

bool DxvkFrameGenRuntime::hasHistoryFor(const Rc<DxvkImage>& currentImage) const {
  return m_historyValid && currentImage != nullptr
      && m_extent.width == currentImage->info().extent.width
      && m_extent.height == currentImage->info().extent.height
      && m_sourceFormat == currentImage->info().format;
}

bool DxvkFrameGenRuntime::createResources(
    DxvkDevice* device,
    const Rc<DxvkImage>& currentImage) {
  if (device == nullptr || currentImage == nullptr)
    return false;

  const DxvkImageCreateInfo& source = currentImage->info();
  if (source.type != VK_IMAGE_TYPE_2D
   || source.sampleCount != VK_SAMPLE_COUNT_1_BIT
   || !(source.usage & VK_IMAGE_USAGE_SAMPLED_BIT)
   || !(source.usage & VK_IMAGE_USAGE_TRANSFER_SRC_BIT)
   || source.extent.width == 0 || source.extent.height == 0)
    return false;

  const VkFormat outputFormat = VK_FORMAT_R8G8B8A8_UNORM;
  VkFormatProperties outputProperties = device->adapter()->formatProperties(outputFormat);
  if (!(outputProperties.optimalTilingFeatures & VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT)
   || !(outputProperties.optimalTilingFeatures & VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT))
    return false;

  VkImageFormatProperties imageProperties = { };
  VkImageUsageFlags outputUsage = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
  if (device->adapter()->imageFormatProperties(
        outputFormat, VK_IMAGE_TYPE_2D, VK_IMAGE_TILING_OPTIMAL,
        outputUsage, 0, imageProperties) != VK_SUCCESS
   || source.extent.width > imageProperties.maxExtent.width
   || source.extent.height > imageProperties.maxExtent.height)
    return false;

  VkImageFormatProperties historyProperties = { };
  VkImageUsageFlags historyUsage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
  if (device->adapter()->imageFormatProperties(
        source.format, VK_IMAGE_TYPE_2D, VK_IMAGE_TILING_OPTIMAL,
        historyUsage, 0, historyProperties) != VK_SUCCESS
   || source.extent.width > historyProperties.maxExtent.width
   || source.extent.height > historyProperties.maxExtent.height)
    return false;

  const uint32_t tilesPerRow = (source.extent.width + 7u) / 8u;
  const uint32_t tileRows = (source.extent.height + 7u) / 8u;
  const VkDeviceSize motionBytes = VkDeviceSize(tilesPerRow) * tileRows * 4u * sizeof(float);

  m_motionShader = DxvkFrameGenBackend::createMotionEstimator(device);
  m_consistencyShader = DxvkFrameGenBackend::createMotionConsistency(device);
  m_reconstructShader = DxvkFrameGenBackend::createMidpointReconstruction(device);
  if (m_motionShader == nullptr || m_consistencyShader == nullptr || m_reconstructShader == nullptr)
    return false;

  DxvkSamplerCreateInfo samplerInfo = { };
  samplerInfo.magFilter = VK_FILTER_LINEAR;
  samplerInfo.minFilter = VK_FILTER_LINEAR;
  samplerInfo.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
  samplerInfo.mipmapLodBias = 0.0f;
  samplerInfo.mipmapLodMin = 0.0f;
  samplerInfo.mipmapLodMax = 0.0f;
  samplerInfo.useAnisotropy = VK_FALSE;
  samplerInfo.maxAnisotropy = 1.0f;
  samplerInfo.addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
  samplerInfo.addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
  samplerInfo.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
  samplerInfo.compareToDepth = VK_FALSE;
  samplerInfo.compareOp = VK_COMPARE_OP_ALWAYS;
  samplerInfo.borderColor = { };
  samplerInfo.usePixelCoord = VK_FALSE;
  m_sampler = device->createSampler(samplerInfo);
  if (m_sampler == nullptr)
    return false;

  DxvkImageCreateInfo historyInfo = { };
  historyInfo.type = VK_IMAGE_TYPE_2D;
  historyInfo.format = source.format;
  historyInfo.flags = 0;
  historyInfo.sampleCount = VK_SAMPLE_COUNT_1_BIT;
  historyInfo.extent = source.extent;
  historyInfo.numLayers = 1;
  historyInfo.mipLevels = 1;
  historyInfo.usage = historyUsage;
  historyInfo.stages = VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT;
  historyInfo.access = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT;
  historyInfo.tiling = VK_IMAGE_TILING_OPTIMAL;
  historyInfo.layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
  m_historyImage = device->createImage(historyInfo, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
  if (m_historyImage == nullptr)
    return false;

  DxvkImageViewCreateInfo historyViewInfo = { };
  historyViewInfo.type = VK_IMAGE_VIEW_TYPE_2D;
  historyViewInfo.format = source.format;
  historyViewInfo.usage = VK_IMAGE_USAGE_SAMPLED_BIT;
  historyViewInfo.aspect = VK_IMAGE_ASPECT_COLOR_BIT;
  historyViewInfo.minLevel = 0;
  historyViewInfo.numLevels = 1;
  historyViewInfo.minLayer = 0;
  historyViewInfo.numLayers = 1;
  m_historyView = device->createImageView(m_historyImage, historyViewInfo);
  if (m_historyView == nullptr)
    return false;

  DxvkImageCreateInfo outputInfo = { };
  outputInfo.type = VK_IMAGE_TYPE_2D;
  outputInfo.format = outputFormat;
  outputInfo.flags = 0;
  outputInfo.sampleCount = VK_SAMPLE_COUNT_1_BIT;
  outputInfo.extent = source.extent;
  outputInfo.numLayers = 1;
  outputInfo.mipLevels = 1;
  outputInfo.usage = outputUsage;
  outputInfo.stages = VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
  outputInfo.access = VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_SHADER_READ_BIT;
  outputInfo.tiling = VK_IMAGE_TILING_OPTIMAL;
  outputInfo.layout = VK_IMAGE_LAYOUT_GENERAL;
  m_outputImage = device->createImage(outputInfo, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
  if (m_outputImage == nullptr)
    return false;

  DxvkImageViewCreateInfo outputViewInfo = { };
  outputViewInfo.type = VK_IMAGE_VIEW_TYPE_2D;
  outputViewInfo.format = outputFormat;
  outputViewInfo.usage = VK_IMAGE_USAGE_STORAGE_BIT;
  outputViewInfo.aspect = VK_IMAGE_ASPECT_COLOR_BIT;
  outputViewInfo.minLevel = 0;
  outputViewInfo.numLevels = 1;
  outputViewInfo.minLayer = 0;
  outputViewInfo.numLayers = 1;
  m_outputStorageView = device->createImageView(m_outputImage, outputViewInfo);
  if (m_outputStorageView == nullptr)
    return false;

  outputViewInfo.usage = VK_IMAGE_USAGE_SAMPLED_BIT;
  m_outputView = device->createImageView(m_outputImage, outputViewInfo);
  if (m_outputView == nullptr)
    return false;

  DxvkBufferCreateInfo bufferInfo = { };
  bufferInfo.size = motionBytes;
  bufferInfo.usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
  bufferInfo.stages = VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT;
  bufferInfo.access = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
  m_forwardMotion = device->createBuffer(bufferInfo, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
  m_backwardMotion = device->createBuffer(bufferInfo, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
  m_consistentMotion = device->createBuffer(bufferInfo, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
  if (m_forwardMotion == nullptr || m_backwardMotion == nullptr || m_consistentMotion == nullptr)
    return false;

  const auto& limits = device->properties().core.properties.limits;
  if (limits.timestampComputeAndGraphics && limits.timestampPeriod > 0.0f) {
    m_timestampPeriod = limits.timestampPeriod;
    bool queryAllocationOk = true;
    for (auto& slot : m_gpuTimingSlots) {
      for (uint32_t i = 0; i < GpuTimingStageCount; i++) {
        slot.start[i] = device->createGpuQuery(VK_QUERY_TYPE_TIMESTAMP, 0, 0);
        slot.end[i] = device->createGpuQuery(VK_QUERY_TYPE_TIMESTAMP, 0, 0);
        queryAllocationOk &= slot.start[i] != nullptr && slot.end[i] != nullptr;
      }
    }
    if (!queryAllocationOk) {
      for (auto& slot : m_gpuTimingSlots) {
        for (auto& query : slot.start) query = nullptr;
        for (auto& query : slot.end) query = nullptr;
      }
      m_timestampPeriod = 0.0f;
      Logger::warn("FC3 FrameGen: GPU timestamp query allocation failed; asynchronous GPU timing disabled");
    } else {
      Logger::info(str::format("FC3 FrameGen: asynchronous GPU timestamps enabled (4-frame readback ring)"));
    }
  } else {
    m_timestampPeriod = 0.0f;
    Logger::info("FC3 FrameGen: GPU timestamp queries unsupported; CPU-submit timing remains available");
  }

  m_device = device;
  m_extent = source.extent;
  m_sourceFormat = source.format;
  m_historyValid = false;
  Logger::info(str::format("FC3 FrameGen: resources ready ",
    source.extent.width, "x", source.extent.height, ", motion buffer ", motionBytes, " bytes"));
  return true;
}

bool DxvkFrameGenRuntime::prepareFrame(
    DxvkContext* context,
    DxvkDevice* device,
    const Rc<DxvkImage>& currentImage,
    const Rc<DxvkImageView>& currentView) {
  if (context == nullptr || device == nullptr || currentImage == nullptr || currentView == nullptr)
    return false;

  g_frameGenAttempts.fetch_add(1, std::memory_order_relaxed);

  const DxvkImageCreateInfo& source = currentImage->info();
  const bool matches = m_device == device
    && m_extent.width == source.extent.width
    && m_extent.height == source.extent.height
    && m_sourceFormat == source.format
    && m_historyImage != nullptr && m_outputView != nullptr;

  if (m_unavailable && m_device == device
      && m_extent.width == source.extent.width
      && m_extent.height == source.extent.height
      && m_sourceFormat == source.format)
    return false;

  if (!matches) {
    reset();
    try {
      if (!createResources(device, currentImage)) {
        // createResources may have allocated some shaders/images/buffers before
        // discovering an unsupported later resource. Release that partial set
        // immediately instead of retaining it for the lifetime of the swap chain.
        reset();
        m_device = device;
        m_extent = source.extent;
        m_sourceFormat = source.format;
        m_unavailable = true;
        g_frameGenUnsupported.fetch_add(1, std::memory_order_relaxed);
        g_frameGenState.store(3, std::memory_order_relaxed);
        Logger::warn("FC3 FrameGen: unsupported image/device configuration; partial resources released, disabled until swap-chain reset");
        return false;
      }
    } catch (const DxvkError& e) {
      Logger::warn(str::format("FC3 FrameGen: resource creation failed: ", e.message()));
      reset();
      m_device = device;
      m_extent = source.extent;
      m_sourceFormat = source.format;
      m_unavailable = true;
      g_frameGenUnsupported.fetch_add(1, std::memory_order_relaxed);
      g_frameGenState.store(3, std::memory_order_relaxed);
      return false;
    } catch (...) {
      Logger::warn("FC3 FrameGen: resource creation failed with an unknown error");
      reset();
      m_device = device;
      m_extent = source.extent;
      m_sourceFormat = source.format;
      m_unavailable = true;
      g_frameGenUnsupported.fetch_add(1, std::memory_order_relaxed);
      g_frameGenState.store(3, std::memory_order_relaxed);
      return false;
    }
  }

  VkImageSubresourceLayers subresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 };
  VkOffset3D offset = { 0, 0, 0 };
  if (!m_historyValid) {
    const auto copyStart = FrameGenClock::now();
    context->copyImage(m_historyImage, subresource, offset,
                       currentImage, subresource, offset, source.extent);
    g_frameGenHistoryCopyNs.fetch_add(frameGenElapsedNs(copyStart), std::memory_order_relaxed);
    m_historyValid = true;
    g_frameGenPrimed.fetch_add(1, std::memory_order_relaxed);
    g_frameGenState.store(1, std::memory_order_relaxed);
    return false;
  }

  const uint32_t tilesPerRow = (source.extent.width + 7u) / 8u;
  const uint32_t tileRows = (source.extent.height + 7u) / 8u;
  DxvkFrameGenMotionParams motionParams = {
    int32_t(source.extent.width), int32_t(source.extent.height), tilesPerRow, 16u
  };
  DxvkFrameGenConsistencyParams consistencyParams = {
    source.extent.width, source.extent.height, tilesPerRow, tileRows, 2.5f, 0.05f
  };
  DxvkFrameGenReconstructParams reconstructParams = {
    int32_t(source.extent.width), int32_t(source.extent.height), tilesPerRow, 0.05f
  };

  GpuTimingSlot* gpuTiming = nullptr;
  if (m_timestampPeriod > 0.0f) {
    auto& candidate = m_gpuTimingSlots[m_gpuTimingCursor++ % GpuTimingRingSize];
    collectGpuTimings(candidate);
    if (!candidate.pending)
      gpuTiming = &candidate;
  }
  const auto totalSubmitStart = FrameGenClock::now();
  auto stageStart = FrameGenClock::now();
  if (gpuTiming) context->writeTimestamp(gpuTiming->start[0]);
  DxvkFrameGenBackend::dispatchMotionEstimator(
    context, m_motionShader, m_historyView, currentView, m_sampler, m_forwardMotion, motionParams);
  if (gpuTiming) {
    context->writeTimestamp(gpuTiming->end[0]);
    context->writeTimestamp(gpuTiming->start[1]);
  }
  DxvkFrameGenBackend::dispatchMotionEstimator(
    context, m_motionShader, currentView, m_historyView, m_sampler, m_backwardMotion, motionParams);
  if (gpuTiming) context->writeTimestamp(gpuTiming->end[1]);
  g_frameGenMotionSubmitNs.fetch_add(frameGenElapsedNs(stageStart), std::memory_order_relaxed);

  stageStart = FrameGenClock::now();
  if (gpuTiming) context->writeTimestamp(gpuTiming->start[2]);
  DxvkFrameGenBackend::dispatchMotionConsistency(
    context, m_consistencyShader, m_forwardMotion, m_backwardMotion,
    m_consistentMotion, consistencyParams);
  if (gpuTiming) context->writeTimestamp(gpuTiming->end[2]);
  g_frameGenConsistencySubmitNs.fetch_add(frameGenElapsedNs(stageStart), std::memory_order_relaxed);

  stageStart = FrameGenClock::now();
  if (gpuTiming) context->writeTimestamp(gpuTiming->start[3]);
  DxvkFrameGenBackend::dispatchMidpointReconstruction(
    context, m_reconstructShader, m_historyView, currentView, m_sampler,
    m_consistentMotion, m_backwardMotion, m_outputStorageView, reconstructParams);
  if (gpuTiming) context->writeTimestamp(gpuTiming->end[3]);
  g_frameGenReconstructSubmitNs.fetch_add(frameGenElapsedNs(stageStart), std::memory_order_relaxed);

  // Keep history in the same DXVK command stream, after all reads of the old frame.
  const auto copyStart = FrameGenClock::now();
  if (gpuTiming) context->writeTimestamp(gpuTiming->start[4]);
  context->copyImage(m_historyImage, subresource, offset,
                     currentImage, subresource, offset, source.extent);
  if (gpuTiming) {
    context->writeTimestamp(gpuTiming->end[4]);
    gpuTiming->pending = true;
  }
  g_frameGenHistoryCopyNs.fetch_add(frameGenElapsedNs(copyStart), std::memory_order_relaxed);
  g_frameGenTotalSubmitNs.fetch_add(frameGenElapsedNs(totalSubmitStart), std::memory_order_relaxed);
  g_frameGenGenerated.fetch_add(1, std::memory_order_relaxed);
  g_frameGenState.store(2, std::memory_order_relaxed);
  return true;
}

}
