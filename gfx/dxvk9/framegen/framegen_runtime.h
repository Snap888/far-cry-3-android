#pragma once

#include "framegen_backend.h"
#include "dxvk_gpu_query.h"

#include <array>

namespace dxvk {

/**
 * Persistent, opt-in FrameGen resources for one D3D9 swap chain.
 * The caller must invoke prepareFrame only while recording on the DXVK context.
 */
class DxvkFrameGenRuntime {
public:
  bool hasHistoryFor(const Rc<DxvkImage>& currentImage) const;
  bool prepareFrame(
    DxvkContext* context,
    DxvkDevice* device,
    const Rc<DxvkImage>& currentImage,
    const Rc<DxvkImageView>& currentView);
  const Rc<DxvkImageView>& outputView() const { return m_outputView; }
  void reset();

private:
  DxvkDevice* m_device = nullptr;
  VkExtent3D m_extent = { 0, 0, 0 };
  VkFormat m_sourceFormat = VK_FORMAT_UNDEFINED;
  bool m_historyValid = false;
  bool m_unavailable = false;

  Rc<DxvkShader> m_motionShader;
  Rc<DxvkShader> m_consistencyShader;
  Rc<DxvkShader> m_reconstructShader;
  Rc<DxvkSampler> m_sampler;

  Rc<DxvkImage> m_historyImage;
  Rc<DxvkImageView> m_historyView;
  Rc<DxvkImage> m_outputImage;
  Rc<DxvkImageView> m_outputStorageView;
  Rc<DxvkImageView> m_outputView;

  Rc<DxvkBuffer> m_forwardMotion;
  Rc<DxvkBuffer> m_backwardMotion;
  Rc<DxvkBuffer> m_consistentMotion;

  static constexpr uint32_t GpuTimingRingSize = 4;
  static constexpr uint32_t GpuTimingStageCount = 5;
  struct GpuTimingSlot {
    std::array<Rc<DxvkGpuQuery>, GpuTimingStageCount> start;
    std::array<Rc<DxvkGpuQuery>, GpuTimingStageCount> end;
    bool pending = false;
  };
  std::array<GpuTimingSlot, GpuTimingRingSize> m_gpuTimingSlots;
  uint32_t m_gpuTimingCursor = 0;
  float m_timestampPeriod = 0.0f;

  bool createResources(DxvkDevice* device, const Rc<DxvkImage>& currentImage);
  void collectGpuTimings(GpuTimingSlot& slot);
};

}
