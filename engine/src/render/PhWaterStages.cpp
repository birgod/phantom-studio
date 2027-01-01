#include "render/PhWaterStages.hpp"

#include "PhEngine.hpp"
#include "gpu/PhGpuBuffer.hpp"
#include "gpu/PhGpuComputePipeline.hpp"
#include "gpu/PhGpuDevice.hpp"
#include "gpu/PhGpuSampler.hpp"
#include "gpu/PhGpuServer.hpp"
#include "gpu/PhGpuTexture.hpp"

#include <algorithm>
#include <bit>
#include <mutex>

namespace {

struct Kept {
  std::mutex mutex;
  std::unique_ptr<PhWaterStages> stages;
  PhGpuServer *teardownServer = nullptr;
};

Kept &kept() {
  static Kept all;
  return all;
}

std::unique_ptr<PhGpuSampler> makeSampler(PhGpuDevice &device,
                                          PhGpuSamplerAddressMode mode) {
  auto sampler = device.newSampler();
  sampler->setMinFilter(PhGpuSamplerFilter::Linear);
  sampler->setMagFilter(PhGpuSamplerFilter::Linear);
  sampler->setAddressModeU(mode);
  sampler->setAddressModeV(mode);
  sampler->setAddressModeW(mode);
  // Water is mostly seen at a slant.
  sampler->setMaxAnisotropy(8.0f);
  return sampler->create() ? std::move(sampler) : nullptr;
}

} // namespace

PhWaterStages::PhWaterStages() = default;
PhWaterStages::~PhWaterStages() = default;

PhGpuDevice *PhWaterStages::device() {
  auto *server = PhEngine::instance().findSubsystem<PhGpuServer>();
  return server ? server->device() : nullptr;
}

const PhWaterStages *PhWaterStages::get() {
  Kept &all = kept();
  std::lock_guard lock(all.mutex);
  if (all.stages)
    return all.stages.get();
  auto *server = PhEngine::instance().findSubsystem<PhGpuServer>();
  if (!server || !server->device())
    return nullptr;
  if (all.teardownServer != server) {
    all.teardownServer = server;
    server->addDeviceTeardownHandler([] {
      Kept &dropped = kept();
      std::lock_guard held(dropped.mutex);
      dropped.stages.reset();
      dropped.teardownServer = nullptr;
    });
  }
  auto made = std::make_unique<PhWaterStages>();
  if (!made->make(*server->device()))
    return nullptr;
  all.stages = std::move(made);
  return all.stages.get();
}

bool PhWaterStages::make(PhGpuDevice &device) {
  _repeating = makeSampler(device, PhGpuSamplerAddressMode::Repeat);
  _ending = makeSampler(device, PhGpuSamplerAddressMode::ClampToEdge);
  _none = newTexture(device, 1, 1);
  if (!_repeating || !_ending || !_none)
    return false;
  struct Shader {
    const char *path;
    uint32_t samplers, read, textures, written, uniforms;
    bool isLine = false;
  };
  constexpr std::array<Shader, Count> kShaders = {{
      {"exe://shader/water_waves_go.comp.spv", 0, 1, 0, 1, 1},
      {"exe://shader/water_waves_sum.comp.spv", 0, 0, 0, 1, 1, true},
      {"exe://shader/water_waves_show.comp.spv", 0, 1, 2, 1, 1},
      {"exe://shader/water_ripples_clear.comp.spv", 0, 0, 0, 1, 1, true},
      {"exe://shader/water_ripples_points.comp.spv", 3, 1, 0, 1, 1, true},
      {"exe://shader/water_ripples_press.comp.spv", 3, 3, 0, 1, 2},
      {"exe://shader/water_ripples_blur.comp.spv", 0, 1, 0, 1, 1},
      {"exe://shader/water_ripples_step.comp.spv", 0, 2, 0, 2, 2},
      {"exe://shader/water_ripples_show.comp.spv", 0, 1, 1, 0, 1},
      {"exe://shader/water_mesh.comp.spv", 7, 0, 0, 1, 1},
      {"exe://shader/water_churn.comp.spv", 7, 2, 0, 2, 1},
      {"exe://shader/water_float.comp.spv", 4, 0, 0, 1, 1, true},
  }};
  for (size_t i = 0; i < Count; ++i) {
    const Shader &shader = kShaders[i];
    PhGpuComputePipeline::Desc desc;
    desc.path = shader.path;
    desc.samplers = shader.samplers;
    desc.readOnlyStorageBuffers = shader.read;
    desc.readWriteStorageTextures = shader.textures;
    desc.readWriteStorageBuffers = shader.written;
    desc.uniformBuffers = shader.uniforms;
    desc.threadsX = shader.isLine ? Line : Square;
    desc.threadsY = shader.isLine ? 1 : Square;
    auto made = device.newComputePipeline();
    if (!made->create(desc))
      return false;
    _made[i] = std::move(made);
  }
  return true;
}

std::unique_ptr<PhGpuBuffer> PhWaterStages::newBuffer(PhGpuDevice &device,
                                                      size_t bytes,
                                                      PhGpuBufferType type) {
  auto made = device.newBuffer();
  made->setType(type);
  if (type == PhGpuBufferType::Vertex)
    made->setComputeWritable(true);
  made->setSize(static_cast<uint32_t>(bytes));
  return made->create() ? std::move(made) : nullptr;
}

std::unique_ptr<PhGpuTexture> PhWaterStages::newTexture(PhGpuDevice &device,
                                                        uint32_t width,
                                                        uint32_t height) {
  auto made = device.newTexture();
  made->setFormat(PhGpuTextureFormat::RGBA16F);
  made->setSize(width, height);
  made->setMipLevels(
      static_cast<uint32_t>(std::bit_width(std::max(width, height))));
  made->setUsage(PhGpuTextureUsage::Sampler | PhGpuTextureUsage::ColorTarget |
                 PhGpuTextureUsage::ComputeStorageWrite);
  return made->create() ? std::move(made) : nullptr;
}
