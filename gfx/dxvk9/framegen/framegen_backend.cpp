#include "framegen_backend.h"

#include "../spirv/spirv_code_buffer.h"
#include "dxvk_pipelayout.h"
#include "framegen_motion_estimate.h"
#include "framegen_motion_consistency.h"
#include "framegen_reconstruct_midpoint.h"

namespace dxvk {

namespace {

template<size_t N>
Rc<DxvkShader> createComputeShader(
    DxvkDevice* device,
    const DxvkResourceSlot (&slots)[N],
    uint32_t pushConstantSize,
    const uint32_t* spirv,
    uint32_t spirvDwords) {
  if (device == nullptr || spirv == nullptr || spirvDwords == 0)
    return nullptr;

  DxvkInterfaceSlots iface = { };
  iface.pushConstOffset = 0;
  iface.pushConstSize = pushConstantSize;

  SpirvCodeBuffer code(spirvDwords, spirv);
  Rc<DxvkShader> shader = device->createShader(
    VK_SHADER_STAGE_COMPUTE_BIT, N, slots, iface, code);

  if (shader != nullptr)
    device->registerShader(shader);

  return shader;
}

}

Rc<DxvkShader> DxvkFrameGenBackend::createMotionEstimator(DxvkDevice* device) {
  const DxvkResourceSlot slots[] = {
    { 0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, VK_IMAGE_VIEW_TYPE_2D, VK_ACCESS_SHADER_READ_BIT },
    { 1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, VK_IMAGE_VIEW_TYPE_2D, VK_ACCESS_SHADER_READ_BIT },
    { 2, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, VK_IMAGE_VIEW_TYPE_MAX_ENUM, VK_ACCESS_SHADER_WRITE_BIT },
  };
  return createComputeShader(
    device, slots, sizeof(DxvkFrameGenMotionParams),
    framegen_motion_estimate,
    sizeof(framegen_motion_estimate) / sizeof(framegen_motion_estimate[0]));
}

Rc<DxvkShader> DxvkFrameGenBackend::createMotionConsistency(DxvkDevice* device) {
  const DxvkResourceSlot slots[] = {
    { 0, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, VK_IMAGE_VIEW_TYPE_MAX_ENUM, VK_ACCESS_SHADER_READ_BIT },
    { 1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, VK_IMAGE_VIEW_TYPE_MAX_ENUM, VK_ACCESS_SHADER_READ_BIT },
    { 2, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, VK_IMAGE_VIEW_TYPE_MAX_ENUM, VK_ACCESS_SHADER_WRITE_BIT },
  };
  return createComputeShader(
    device, slots, sizeof(DxvkFrameGenConsistencyParams),
    framegen_motion_consistency,
    sizeof(framegen_motion_consistency) / sizeof(framegen_motion_consistency[0]));
}

Rc<DxvkShader> DxvkFrameGenBackend::createMidpointReconstruction(DxvkDevice* device) {
  const DxvkResourceSlot slots[] = {
    { 0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, VK_IMAGE_VIEW_TYPE_2D, VK_ACCESS_SHADER_READ_BIT },
    { 1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, VK_IMAGE_VIEW_TYPE_2D, VK_ACCESS_SHADER_READ_BIT },
    { 2, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, VK_IMAGE_VIEW_TYPE_MAX_ENUM, VK_ACCESS_SHADER_READ_BIT },
    { 3, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, VK_IMAGE_VIEW_TYPE_MAX_ENUM, VK_ACCESS_SHADER_READ_BIT },
    { 4, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, VK_IMAGE_VIEW_TYPE_2D, VK_ACCESS_SHADER_WRITE_BIT },
  };
  return createComputeShader(
    device, slots, sizeof(DxvkFrameGenReconstructParams),
    framegen_reconstruct_midpoint,
    sizeof(framegen_reconstruct_midpoint) / sizeof(framegen_reconstruct_midpoint[0]));
}


void DxvkFrameGenBackend::dispatchMotionEstimator(
    DxvkContext* context,
    const Rc<DxvkShader>& shader,
    const Rc<DxvkImageView>& previousFrame,
    const Rc<DxvkImageView>& currentFrame,
    const Rc<DxvkSampler>& sampler,
    const Rc<DxvkBuffer>& motionBuffer,
    const DxvkFrameGenMotionParams& params) {
  if (context == nullptr || shader == nullptr
   || previousFrame == nullptr || currentFrame == nullptr
   || sampler == nullptr || motionBuffer == nullptr
   || params.frameWidth <= 0 || params.frameHeight <= 0
   || params.tilesPerRow == 0)
    return;

  context->bindShader(VK_SHADER_STAGE_COMPUTE_BIT, shader);
  context->bindResourceView(0, previousFrame, nullptr);
  context->bindResourceSampler(0, sampler);
  context->bindResourceView(1, currentFrame, nullptr);
  context->bindResourceSampler(1, sampler);
  context->bindResourceBuffer(2, DxvkBufferSlice(motionBuffer));
  context->pushConstants(0, sizeof(params), &params);

  // One invocation handles one 8x8 pixel tile; one workgroup handles 8x8 tiles.
  const uint32_t tileRows = (uint32_t(params.frameHeight) + 7u) / 8u;
  context->dispatch((params.tilesPerRow + 7u) / 8u, (tileRows + 7u) / 8u, 1);
}


void DxvkFrameGenBackend::dispatchMotionConsistency(
    DxvkContext* context,
    const Rc<DxvkShader>& shader,
    const Rc<DxvkBuffer>& forwardMotion,
    const Rc<DxvkBuffer>& backwardMotion,
    const Rc<DxvkBuffer>& consistentMotion,
    const DxvkFrameGenConsistencyParams& params) {
  if (context == nullptr || shader == nullptr
   || forwardMotion == nullptr || backwardMotion == nullptr || consistentMotion == nullptr
   || params.frameWidth == 0 || params.frameHeight == 0
   || params.tilesPerRow == 0 || params.tileRows == 0)
    return;

  context->bindShader(VK_SHADER_STAGE_COMPUTE_BIT, shader);
  context->bindResourceBuffer(0, DxvkBufferSlice(forwardMotion));
  context->bindResourceBuffer(1, DxvkBufferSlice(backwardMotion));
  context->bindResourceBuffer(2, DxvkBufferSlice(consistentMotion));
  context->pushConstants(0, sizeof(params), &params);
  context->dispatch(
    (params.tilesPerRow + 7u) / 8u,
    (params.tileRows + 7u) / 8u,
    1);
}


void DxvkFrameGenBackend::dispatchMidpointReconstruction(
    DxvkContext* context,
    const Rc<DxvkShader>& shader,
    const Rc<DxvkImageView>& previousFrame,
    const Rc<DxvkImageView>& currentFrame,
    const Rc<DxvkSampler>& sampler,
    const Rc<DxvkBuffer>& consistentForwardMotion,
    const Rc<DxvkBuffer>& backwardMotion,
    const Rc<DxvkImageView>& midpointOutput,
    const DxvkFrameGenReconstructParams& params) {
  if (context == nullptr || shader == nullptr
   || previousFrame == nullptr || currentFrame == nullptr
   || sampler == nullptr || consistentForwardMotion == nullptr
   || backwardMotion == nullptr || midpointOutput == nullptr
   || params.frameWidth <= 0 || params.frameHeight <= 0
   || params.tilesPerRow == 0)
    return;

  context->bindShader(VK_SHADER_STAGE_COMPUTE_BIT, shader);
  context->bindResourceView(0, previousFrame, nullptr);
  context->bindResourceSampler(0, sampler);
  context->bindResourceView(1, currentFrame, nullptr);
  context->bindResourceSampler(1, sampler);
  context->bindResourceBuffer(2, DxvkBufferSlice(consistentForwardMotion));
  context->bindResourceBuffer(3, DxvkBufferSlice(backwardMotion));
  context->bindResourceView(4, midpointOutput, nullptr);
  context->pushConstants(0, sizeof(params), &params);
  context->dispatch(
    (uint32_t(params.frameWidth) + 7u) / 8u,
    (uint32_t(params.frameHeight) + 7u) / 8u,
    1);
}

}
