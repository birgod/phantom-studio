#include "render/PhVolumeDraw.hpp"

#include "PhEngine.hpp"
#include "core/PhByteArray.hpp"
#include "core/PhLog.hpp"
#include "gpu/PhGpuCommandBuffer.hpp"
#include "gpu/PhGpuDevice.hpp"
#include "gpu/PhGpuPipeline.hpp"
#include "gpu/PhGpuSampler.hpp"
#include "gpu/PhGpuServer.hpp"
#include "gpu/PhGpuShader.hpp"
#include "gpu/PhGpuTexture.hpp"
#include "render/PhEnvironmentMap.hpp"
#include "render/PhFog.hpp"
#include "render/PhLighting3d.hpp"
#include "render/PhPostProcessChain.hpp"
#include "render/PhSceneDepth.hpp"
#include "render/PhSight.hpp"
#include "resource/3d/PhSurfaceMaterial3dResource.hpp"
#include "resource/texture/PhTextureResource.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <map>
#include <memory>
#include <utility>

#include <Eigen/Dense>

namespace {

// Must match volume.vert.hlsl's BoxBlock.
struct BoxUniform {
  float toWorld[16];
  float toClip[16];
};

// Must match volume.frag.hlsl's VolumeBlock.
struct VolumeUniform {
  float toBox[16];
  float eye[4];
  float ahead[4];
  float box[4];
  float look[4];
  float march[4];
};
static_assert(sizeof(VolumeUniform) == 144);

struct Cache {
  std::unique_ptr<PhGpuShader> shader;
  // By the samples of a pixel, and whether the cube is seen turned over.
  std::map<std::pair<PhGpuSampleCount, bool>, std::unique_ptr<PhGpuPipeline>>
      pipelines;
  std::unique_ptr<PhGpuSampler> between;
  // The server whose teardown this is hooked into; null once torn down.
  PhGpuServer *teardownServer = nullptr;
};

Cache &cache() {
  static Cache cache;
  return cache;
}

bool ensure(PhGpuDevice &device) {
  Cache &made = cache();
  if (!made.between) {
    auto sampler = device.newSampler();
    sampler->setMinFilter(PhGpuSamplerFilter::Linear);
    sampler->setMagFilter(PhGpuSamplerFilter::Linear);
    sampler->setAddressModeU(PhGpuSamplerAddressMode::ClampToEdge);
    sampler->setAddressModeV(PhGpuSamplerAddressMode::ClampToEdge);
    sampler->setAddressModeW(PhGpuSamplerAddressMode::ClampToEdge);
    if (!sampler->create())
      return false;
    made.between = std::move(sampler);
  }
  if (made.shader)
    return true;
  auto shader = device.newShader();
  if (!shader->loadVertexBytecodeFromFile("exe://shader/volume.vert.spv") ||
      !shader->loadFragmentBytecodeFromFile("exe://shader/volume.frag.spv")) {
    PH_LOG_ERROR("PhVolumeDraw: failed to load the shaders");
    return false;
  }
  shader->setVertexUniformBufferCount(1);
  shader->setFragmentSamplerCount(5);
  shader->setFragmentUniformBufferCount(3);
  if (!shader->create() || !shader->isValid())
    return false;
  made.shader = std::move(shader);
  return true;
}

PhGpuPipeline *pipelineFor(PhGpuSampleCount samples, bool turned) {
  auto *server = PhEngine::instance().findSubsystem<PhGpuServer>();
  if (!server || !server->device())
    return nullptr;
  Cache &made = cache();
  // It outlives the server, whose device all of it belongs to.
  if (made.teardownServer != server) {
    made.teardownServer = server;
    server->addDeviceTeardownHandler([] {
      cache().pipelines.clear();
      cache().shader.reset();
      cache().between.reset();
      cache().teardownServer = nullptr;
    });
  }
  auto &slot = made.pipelines[{samples, turned}];
  if (slot)
    return slot.get();
  if (!ensure(*server->device()))
    return nullptr;

  PhGpuGraphicsPipelineDesc desc;
  desc.shader = made.shader.get();
  desc.topology = PhGpuPrimitiveTopology::TriangleList;
  desc.colorAttachmentFormats = {PhPostProcessChain::HdrFormat};
  desc.sampleCount = samples;
  // The far faces, once each pixel. What is before them does not hide the
  // smoke before that: the shader goes by the depth itself.
  desc.cullMode = turned ? PhGpuCullMode::Back : PhGpuCullMode::Front;
  desc.depthTestEnable = false;
  desc.depthWriteEnable = false;
  desc.depthAttachmentFormat = PhGpuTextureFormat::D32F;
  desc.blendEnable = true;
  desc.srcColorBlendFactor = PhGpuBlendFactor::One;
  desc.dstColorBlendFactor = PhGpuBlendFactor::OneMinusSrcAlpha;
  desc.srcAlphaBlendFactor = PhGpuBlendFactor::One;
  desc.dstAlphaBlendFactor = PhGpuBlendFactor::OneMinusSrcAlpha;
  auto pipeline = server->device()->newPipeline();
  pipeline->setDescriptor(desc);
  if (!pipeline->create()) {
    PH_LOG_ERROR("PhVolumeDraw: pipeline create failed");
    return nullptr;
  }
  slot = std::move(pipeline);
  return slot.get();
}

template <typename T> PhByteArray bytesOf(const T &value) {
  return PhByteArray(reinterpret_cast<const uint8_t *>(&value), sizeof(T));
}

void put(float (&to)[16], const PhMatrix4f &matrix) {
  std::memcpy(to, matrix.data(), sizeof(to));
}

} // namespace

bool phDrawVolume(PhGpuCommandBuffer &commands, PhGpuTexture &smoke,
                  const PhVolumeDraw &draw) {
  Eigen::Matrix4f cube = draw.world.toEigen();
  for (int axis = 0; axis < 3; ++axis)
    cube.col(axis) *= draw.size[axis];
  const PhMatrix4f toClip = draw.viewProjection * PhMatrix4f(cube);
  const float inside = toClip.determinant();
  const PhMatrix4f toBox = draw.world.inverse();
  // Flat, there is nothing to look through.
  if (!std::isfinite(inside) || inside == 0.0f || !toBox.toEigen().allFinite())
    return false;
  PhGpuPipeline *const pipeline = pipelineFor(draw.sampleCount, inside < 0.0f);
  const auto white = PhSurfaceMaterial3dResource::whiteTexture();
  if (!pipeline || !white || !white->gpuTexture() || !white->gpuSampler())
    return false;

  BoxUniform box;
  put(box.toWorld, PhMatrix4f(cube));
  put(box.toClip, toClip);

  VolumeUniform volume{};
  put(volume.toBox, toBox);
  const PhSight sight(draw.viewProjection);
  for (int i = 0; i < 3; ++i) {
    volume.eye[i] = draw.cameraPosition[i];
    volume.ahead[i] = sight.forward[i];
    volume.box[i] = draw.size[i] * 0.5f;
  }
  volume.eye[3] = sight.flat ? 1.0f : 0.0f;
  PhGpuSampler *const nearest = PhSceneDepth::sampler();
  const bool isHidden = draw.sceneDepth && nearest;
  volume.ahead[3] = isHidden ? 1.0f : 0.0f;
  volume.box[3] = std::max(draw.cellSize, 1e-5f);
  volume.look[0] = draw.tint.r;
  volume.look[1] = draw.tint.g;
  volume.look[2] = draw.tint.b;
  volume.look[3] = std::max(draw.opacity, 0.0f);
  volume.march[0] = static_cast<float>(std::max(draw.steps, 1));
  volume.march[1] = draw.lighting ? 1.0f : 0.0f;

  const PhFrameLighting *const lit = draw.lighting;
  PhLightUniformBlock lights{};
  phPackLighting(lit, lights);
  const auto *around = lit ? lit->environment : nullptr;
  // Not one that is still being worked out.
  const bool isAround = around && around->irradiance && around->mapSampler;
  if (!isAround)
    lights.environment[3] = 0.0f;

  commands.bindGraphicsPipeline(*pipeline);
  // All are declared, so all are bound, whether or not they are read.
  const auto bind = [&](uint32_t slot, PhGpuTexture *texture,
                        PhGpuSampler *sampler) {
    const bool there = texture && sampler;
    commands.bindFragmentSampler(slot, there ? *texture : *white->gpuTexture(),
                                 there ? *sampler : *white->gpuSampler());
  };
  bind(0, &smoke, cache().between.get());
  bind(1, isHidden ? draw.sceneDepth : nullptr, nearest);
  bind(2, lit ? lit->shadowAtlas : nullptr, lit ? lit->shadowSampler : nullptr);
  bind(3, lit ? lit->cookieAtlas : nullptr, lit ? lit->cookieSampler : nullptr);
  bind(4, isAround ? around->irradiance : nullptr,
       isAround ? around->mapSampler : nullptr);
  commands.pushVertexUniformData(0, bytesOf(box));
  commands.pushFragmentUniformData(0, bytesOf(volume));
  commands.pushFragmentUniformData(1, bytesOf(lights));
  commands.pushFragmentUniformData(
      2, bytesOf(draw.fog ? *draw.fog : PhFogUniform()));
  commands.draw(36);
  return true;
}
