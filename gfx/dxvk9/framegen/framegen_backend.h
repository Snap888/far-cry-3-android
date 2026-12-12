#pragma once

#include "dxvk_buffer.h"
#include "dxvk_context.h"
#include "dxvk_device.h"
#include "dxvk_image.h"
#include "dxvk_sampler.h"
#include "dxvk_shader.h"

namespace dxvk {

/**
 * Parameters shared with framegen_motion_estimate.comp.
 * Keep this layout in sync with the GLSL push-constant block.
 */
struct DxvkFrameGenMotionParams {
  int32_t frameWidth;
  int32_t frameHeight;
  uint32_t tilesPerRow;
  uint32_t searchRadius;
};

/**
 * First host-side FrameGen compute stage.
 *
 * This object owns no frame history and does not schedule presentation. The caller
 * supplies the two sampled source views and a device-local storage buffer whose size
 * is at least ceil(width/8) * ceil(height/8) * 16 bytes. The caller must retain the
 * supplied resources until the command list retires.
 */
class DxvkFrameGenBackend {
public:
  static Rc<DxvkShader> createMotionEstimator(DxvkDevice* device);

  static void dispatchMotionEstimator(
    DxvkContext* context,
    const Rc<DxvkShader>& shader,
    const Rc<DxvkImageView>& previousFrame,
    const Rc<DxvkImageView>& currentFrame,
    const Rc<DxvkSampler>& sampler,
    const Rc<DxvkBuffer>& motionBuffer,
    const DxvkFrameGenMotionParams& params);
};

}
