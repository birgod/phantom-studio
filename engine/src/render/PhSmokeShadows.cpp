#include "render/PhSmokeShadows.hpp"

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

#include <algorithm>
#include <cstring>
#include <limits>
#include <memory>
#include <mutex>

#include <Eigen/Dense>

namespace {

// Must match smoke_shadow.frag.hlsl's SmokeShadow.
struct SmokeShadowUniform {
  float toWorld[16];
  float toBox[16];
  float origin[4];
  float heading[4];
  float box[4];
  float look[4];
  float shape[4];
  float drift[4];
  float reach[4];
};
static_assert(sizeof(SmokeShadowUniform) == 240);

// What is finer is lost in a tile anyway.
constexpr int kMaxSteps = 96;

// For the whole process. Dropped at device teardown, which it outlives.
struct Cache {
  std::mutex mutex;
  std::unique_ptr<PhGpuShader> shader;
  std::unique_ptr<PhGpuPipeline> pipeline;
  std::unique_ptr<PhGpuSampler> sampler;
  PhGpuServer *teardownServer = nullptr;
};

Cache &cache() {
  static Cache cache;
  return cache;
}

// Call with the cache's mutex held.
bool ensure(Cache &made) {
  if (made.pipeline)
    return true;
  auto *server = PhEngine::instance().findSubsystem<PhGpuServer>();
  if (!server || !server->device())
    return false;
  if (made.teardownServer != server) {
    made.teardownServer = server;
    server->addDeviceTeardownHandler([] {
      Cache &made = cache();
      std::lock_guard lock(made.mutex);
      made.pipeline.reset();
      made.shader.reset();
      made.sampler.reset();
      made.teardownServer = nullptr;
    });
  }
  PhGpuDevice &device = *server->device();

  auto sampler = device.newSampler();
  sampler->setMinFilter(PhGpuSamplerFilter::Linear);
  sampler->setMagFilter(PhGpuSamplerFilter::Linear);
  sampler->setAddressModeU(PhGpuSamplerAddressMode::ClampToEdge);
  sampler->setAddressModeV(PhGpuSamplerAddressMode::ClampToEdge);
  sampler->setAddressModeW(PhGpuSamplerAddressMode::ClampToEdge);
  if (!sampler->create())
    return false;

  auto shader = device.newShader();
  if (!shader->loadVertexBytecodeFromFile("exe://shader/fullscreen.vert.spv") ||
      !shader->loadFragmentBytecodeFromFile(
          "exe://shader/smoke_shadow.frag.spv")) {
    PH_LOG_ERROR("PhSmokeShadows: failed to load the shaders");
    return false;
  }
  shader->setVertexUniformBufferCount(0);
  shader->setFragmentSamplerCount(1);
  shader->setFragmentUniformBufferCount(1);
  if (!shader->create() || !shader->isValid())
    return false;

  PhGpuGraphicsPipelineDesc desc;
  desc.shader = shader.get();
  desc.colorAttachmentFormats = {PhGpuTextureFormat::RGBA16F};
  desc.blendEnable = true;
  desc.srcColorBlendFactor = desc.dstColorBlendFactor = PhGpuBlendFactor::One;
  desc.srcAlphaBlendFactor = desc.dstAlphaBlendFactor = PhGpuBlendFactor::One;
  auto pipeline = device.newPipeline();
  pipeline->setDescriptor(desc);
  if (!pipeline->create()) {
    PH_LOG_ERROR("PhSmokeShadows: pipeline create failed");
    return false;
  }
  made.sampler = std::move(sampler);
  made.shader = std::move(shader);
  made.pipeline = std::move(pipeline);
  return true;
}

void put(float (&to)[4], const PhVector3f &xyz, float w) {
  to[0] = xyz.x();
  to[1] = xyz.y();
  to[2] = xyz.z();
  to[3] = w;
}

} // namespace

std::optional<PhVector2f> phSmokeReach(const PhSmokeLight &light,
                                       const PhSmokeCaster &smoke) {
  const PhVolumeDraw &draw = smoke.draw;
  const PhMatrix4f toBox = draw.world.inverse();
  if (!smoke.smoke || draw.look.opacity <= 0.0f || !toBox.toEigen().allFinite())
    return std::nullopt;
  const Eigen::Vector3f half = draw.size.toEigen() * 0.5f;
  const auto inWorld = [&](const Eigen::Vector3f &at) -> Eigen::Vector3f {
    return (draw.world.toEigen() * at.homogeneous()).head<3>();
  };
  const Eigen::Vector3f position = light.position.toEigen();
  float nearest = std::numeric_limits<float>::max();
  float furthest = std::numeric_limits<float>::lowest();
  for (int corner = 0; corner < 8; ++corner) {
    const Eigen::Vector3f at = inWorld({corner & 1 ? half.x() : -half.x(),
                                        corner & 2 ? half.y() : -half.y(),
                                        corner & 4 ? half.z() : -half.z()});
    const float metres = light.isDirectional ? at.dot(light.direction.toEigen())
                                             : (at - position).norm();
    nearest = std::min(nearest, metres);
    furthest = std::max(furthest, metres);
  }
  if (!light.isDirectional) {
    // Of all of the box, which may be all round it.
    const Eigen::Vector3f inside =
        (toBox.toEigen() * position.homogeneous()).head<3>();
    nearest =
        (inWorld(inside.cwiseMax(-half).cwiseMin(half)) - position).norm();
    if (nearest >= light.range)
      return std::nullopt;
    furthest = std::min(furthest, light.range);
  }
  if (!(furthest > nearest))
    return std::nullopt;
  return PhVector2f(nearest, furthest);
}

bool phDrawSmokeShadow(PhGpuCommandBuffer &commands, const PhSmokeCaster &smoke,
                       const PhSmokeLight &light,
                       const PhMatrix4f &viewProjection,
                       const PhVector2f &reach) {
  const PhVolumeDraw &draw = smoke.draw;
  const PhMatrix4f toWorld = viewProjection.inverse();
  const PhMatrix4f toBox = draw.world.inverse();
  if (!smoke.smoke || !toWorld.toEigen().allFinite() ||
      !toBox.toEigen().allFinite())
    return false;
  Cache &made = cache();
  std::lock_guard lock(made.mutex);
  if (!ensure(made))
    return false;

  SmokeShadowUniform uniform{};
  std::memcpy(uniform.toWorld, toWorld.data(), sizeof(uniform.toWorld));
  std::memcpy(uniform.toBox, toBox.data(), sizeof(uniform.toBox));
  put(uniform.origin, light.position, light.isDirectional ? 1.0f : 0.0f);
  put(uniform.heading, light.direction, 0.0f);
  put(uniform.box, draw.size * 0.5f, std::max(draw.cellSize, 1e-5f));
  const PhVolumeLook &look = draw.look;
  uniform.look[0] = std::max(look.opacity, 0.0f);
  uniform.look[1] = static_cast<float>(std::clamp(draw.steps, 1, kMaxSteps));
  const float lump = std::max(look.detailSize, 1e-4f);
  uniform.shape[0] = std::max(draw.edgeSoftness, 0.0f);
  uniform.shape[1] = std::clamp(look.detail, 0.0f, 1.0f);
  uniform.shape[2] = 1.0f / lump;
  uniform.shape[3] = lump;
  put(uniform.drift, draw.drift * (1.0f / lump), 0.0f);
  uniform.reach[0] = reach.x();
  uniform.reach[1] = reach.y();

  commands.bindGraphicsPipeline(*made.pipeline);
  commands.bindFragmentSampler(0, *smoke.smoke, *made.sampler);
  commands.pushFragmentUniformData(
      0, PhByteArray(reinterpret_cast<const uint8_t *>(&uniform),
                     sizeof(uniform)));
  commands.draw(3);
  return true;
}
