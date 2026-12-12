#pragma once

#include "dxvk_buffer.h"
#include "dxvk_context.h"
#include "dxvk_device.h"
#include "dxvk_image.h"
#include "dxvk_sampler.h"
#include "dxvk_shader.h"

namespace dxvk {

struct DxvkFrameGenMotionParams {
  int32_t frameWidth;
  int32_t frameHeight;
  uint32_t tilesPerRow;
  uint32_t searchRadius;
};

struct DxvkFrameGenConsistencyParams {
  uint32_t frameWidth;
  uint32_t frameHeight;
  uint32_t tilesPerRow;
  uint32_t tileRows;
  float maximumRoundTripError;
  float minimumConfidence;
};

struct DxvkFrameGenReconstructParams {
  int32_t frameWidth;
  int32_t frameHeight;
  uint32_t tilesPerRow;
  float minimumConfidence;
};

static_assert(sizeof(DxvkFrameGenMotionParams) == 16,
  "FrameGen motion push constants must match GLSL layout");
static_assert(sizeof(DxvkFrameGenConsistencyParams) == 24,
  "FrameGen consistency push constants must match GLSL layout");
static_assert(sizeof(DxvkFrameGenReconstructParams) == 16,
  "FrameGen reconstruction push constants must match GLSL layout");

/**
 * Host-side compute dispatch for the clean-room FrameGen shader stages.
 *
 * Resource ownership, frame history, format capability checks, and presentation
 * scheduling remain with the caller. Every supplied resource must remain alive until
 * the command list containing its dispatch has retired.
 */
class DxvkFrameGenBackend {
public:
  static Rc<DxvkShader> createMotionEstimator(DxvkDevice* device);
  static Rc<DxvkShader> createMotionConsistency(DxvkDevice* device);
  static Rc<DxvkShader> createMidpointReconstruction(DxvkDevice* device);

  static void dispatchMotionEstimator(
    DxvkContext* context,
    const Rc<DxvkShader>& shader,
    const Rc<DxvkImageView>& previousFrame,
    const Rc<DxvkImageView>& currentFrame,
    const Rc<DxvkSampler>& sampler,
    const Rc<DxvkBuffer>& motionBuffer,
    const DxvkFrameGenMotionParams& params);

  static void dispatchMotionConsistency(
    DxvkContext* context,
    const Rc<DxvkShader>& shader,
    const Rc<DxvkBuffer>& forwardMotion,
    const Rc<DxvkBuffer>& backwardMotion,
    const Rc<DxvkBuffer>& consistentMotion,
    const DxvkFrameGenConsistencyParams& params);

  static void dispatchMidpointReconstruction(
    DxvkContext* context,
    const Rc<DxvkShader>& shader,
    const Rc<DxvkImageView>& previousFrame,
    const Rc<DxvkImageView>& currentFrame,
    const Rc<DxvkSampler>& sampler,
    const Rc<DxvkBuffer>& consistentForwardMotion,
    const Rc<DxvkBuffer>& backwardMotion,
    const Rc<DxvkImageView>& midpointOutput,
    const DxvkFrameGenReconstructParams& params);
};

}
