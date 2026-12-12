#include "framegen_backend.h"

#include "../spirv/spirv_code_buffer.h"
#include "dxvk_pipelayout.h"
#include "framegen_motion_estimate.h"

namespace dxvk {

Rc<DxvkShader> DxvkFrameGenBackend::createMotionEstimator(DxvkDevice* device) {
  if (device == nullptr)
    return nullptr;

  // These slots exactly match set=0 bindings 0..2 in motion_estimate.comp.
  const DxvkResourceSlot slots[] = {
    { 0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
      VK_IMAGE_VIEW_TYPE_2D, VK_ACCESS_SHADER_READ_BIT },
    { 1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
      VK_IMAGE_VIEW_TYPE_2D, VK_ACCESS_SHADER_READ_BIT },
    { 2, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
      VK_IMAGE_VIEW_TYPE_MAX_ENUM, VK_ACCESS_SHADER_WRITE_BIT },
  };

  DxvkInterfaceSlots iface = { };
  iface.pushConstOffset = 0;
  iface.pushConstSize = sizeof(DxvkFrameGenMotionParams);

  SpirvCodeBuffer code(
    sizeof(framegen_motion_estimate) / sizeof(framegen_motion_estimate[0]),
    framegen_motion_estimate);

  Rc<DxvkShader> shader = device->createShader(
    VK_SHADER_STAGE_COMPUTE_BIT,
    sizeof(slots) / sizeof(slots[0]),
    slots,
    iface,
    code);

  if (shader != nullptr)
    device->registerShader(shader);

  return shader;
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

  // The shader maps one invocation to one 8x8 pixel tile, while its workgroup
  // contains 8x8 invocations. Dispatch over the tile grid, not the pixel grid.
  const uint32_t tileRows = (uint32_t(params.frameHeight) + 7u) / 8u;
  const uint32_t groupsX = (params.tilesPerRow + 7u) / 8u;
  const uint32_t groupsY = (tileRows + 7u) / 8u;
  context->dispatch(groupsX, groupsY, 1);
}

}
