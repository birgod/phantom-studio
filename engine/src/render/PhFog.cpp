#include "render/PhFog.hpp"

#include "PhEngine.hpp"
#include "core/PhByteArray.hpp"
#include "core/PhLog.hpp"
#include "gpu/PhGpuCommandBuffer.hpp"
#include "gpu/PhGpuDevice.hpp"
#include "gpu/PhGpuPipeline.hpp"
#include "gpu/PhGpuServer.hpp"
#include "gpu/PhGpuShader.hpp"
#include "render/PhLightBuffer.hpp"
#include "render/PhLighting3d.hpp"
#include "render/PhPostProcessChain.hpp"
#include "render/PhSceneDepth.hpp"

#include <algorithm>
#include <cmath>
#include <map>
#include <mutex>
#include <string>
#include <utility>

namespace {

// Must match fog_rays.hlsli's RayBlock.
struct RayUniform {
  float from[3][4]; // the middle, and on to the right and the top edge
  float way[3][4];
  float view[4];
  float fog[4];
};
static_assert(sizeof(RayUniform) == 128);

enum class Pass { Fog, March, Smooth, Apply };

struct PassDesc {
  const char *shader;
  uint32_t samplers;
  uint32_t uniforms;
  uint32_t buffers = 0;
};
constexpr PassDesc kPasses[] = {{"fog", 1, 2},
                                {"fog_shafts_march", 3, 3, 1},
                                {"fog_shafts_smooth", 2, 2},
                                {"fog_shafts", 2, 2}};

// For the whole process. Dropped at device teardown, which it outlives.
struct FogCache {
  std::mutex mutex;
  std::unique_ptr<PhGpuShader> shaders[std::size(kPasses)];
  std::map<std::pair<Pass, PhGpuSampleCount>, std::unique_ptr<PhGpuPipeline>>
      pipelines;
  PhGpuServer *teardownServer = nullptr;
};

FogCache &fogCache() {
  static FogCache cache;
  return cache;
}

PhGpuPipeline *pipelineFor(Pass pass, PhGpuSampleCount samples) {
  FogCache &cache = fogCache();
  std::lock_guard lock(cache.mutex);
  auto &slot = cache.pipelines[{pass, samples}];
  if (slot)
    return slot.get();
  auto *server = PhEngine::instance().findSubsystem<PhGpuServer>();
  if (!server || !server->device())
    return nullptr;
  PhGpuDevice &device = *server->device();
  if (cache.teardownServer != server) {
    cache.teardownServer = server;
    server->addDeviceTeardownHandler([] {
      auto &dropped = fogCache();
      std::lock_guard dropping(dropped.mutex);
      dropped.pipelines.clear();
      for (auto &shader : dropped.shaders)
        shader.reset();
      dropped.teardownServer = nullptr;
    });
  }

  const PassDesc &described = kPasses[static_cast<size_t>(pass)];
  auto &shader = cache.shaders[static_cast<size_t>(pass)];
  if (!shader) {
    auto made = device.newShader();
    if (!made->loadVertexBytecodeFromFile("exe://shader/fullscreen.vert.spv") ||
        !made->loadFragmentBytecodeFromFile(std::string("exe://shader/") +
                                            described.shader + ".frag.spv")) {
      PH_LOG_ERROR("PhFog: failed to load {}", described.shader);
      return nullptr;
    }
    made->setVertexUniformBufferCount(0);
    made->setFragmentSamplerCount(described.samplers);
    made->setFragmentUniformBufferCount(described.uniforms);
    made->setFragmentStorageBufferCount(described.buffers);
    if (!made->create() || !made->isValid())
      return nullptr;
    shader = std::move(made);
  }

  PhGpuGraphicsPipelineDesc desc;
  desc.shader = shader.get();
  desc.topology = PhGpuPrimitiveTopology::TriangleList;
  desc.colorAttachmentFormats = {PhPostProcessChain::HdrFormat};
  if (pass == Pass::Fog || pass == Pass::Apply) {
    desc.sampleCount = samples;
    desc.depthTestEnable = false;
    desc.depthWriteEnable = false;
    desc.depthAttachmentFormat = PhGpuTextureFormat::D32F;
    desc.blendEnable = true;
    desc.srcColorBlendFactor = PhGpuBlendFactor::One;
    desc.dstColorBlendFactor = pass == Pass::Fog
                                   ? PhGpuBlendFactor::OneMinusSrcAlpha
                                   : PhGpuBlendFactor::One;
    desc.srcAlphaBlendFactor = PhGpuBlendFactor::One;
    desc.dstAlphaBlendFactor = PhGpuBlendFactor::OneMinusSrcAlpha;
  }
  auto pipeline = device.newPipeline();
  pipeline->setDescriptor(desc);
  if (!pipeline->create()) {
    PH_LOG_ERROR("PhFog: pipeline create failed");
    return nullptr;
  }
  slot = std::move(pipeline);
  return slot.get();
}

// Only ever larger: views of several sizes take turns.
bool ensure(std::unique_ptr<PhGpuTexture> &texture, uint32_t width,
            uint32_t height) {
  if (texture && texture->width() >= width && texture->height() >= height)
    return true;
  if (texture) {
    width = std::max(width, texture->width());
    height = std::max(height, texture->height());
  }
  texture.reset();
  auto *server = PhEngine::instance().findSubsystem<PhGpuServer>();
  if (!server || !server->device())
    return false;
  auto made = server->device()->newTexture();
  made->setFormat(PhPostProcessChain::HdrFormat);
  made->setUsage(PhGpuTextureUsage::ColorTarget | PhGpuTextureUsage::Sampler);
  made->setSize(width, height);
  if (!made->create())
    return false;
  texture = std::move(made);
  return true;
}

// The way a view looks, and whether all of its lines go that way. From the
// matrix alone, whatever its projection and handedness.
struct Sight {
  Eigen::Vector3d ahead;
  bool flat = false;
};
Sight sightOf(const Eigen::Matrix4d &viewProjection) {
  const Eigen::Vector3d along = viewProjection.row(3).head<3>();
  if (along.norm() > 1e-6)
    return {along.normalized(), false};
  return {viewProjection.row(2).head<3>().normalized(), true};
}

RayUniform raysOf(const PhFogSettings &fog, const PhFogRenderer::View &view) {
  // Relative to the eye: far from the origin the difference would drown.
  Eigen::Matrix4d vp = view.viewProjection.toEigen().cast<double>();
  const Eigen::Vector3d eye = view.eye.toEigen().cast<double>();
  vp.col(3) += vp.leftCols<3>() * eye;
  const Eigen::Vector3d ahead = sightOf(vp).ahead;
  const Eigen::Matrix4d inverse = vp.inverse();
  const auto unproject = [&](double x, double y, double z) {
    const Eigen::Vector4d p = inverse * Eigen::Vector4d(x, y, z, 1.0);
    return Eigen::Vector3d(p.head<3>() / p.w());
  };
  struct Line {
    Eigen::Vector3d from, way;
  };
  const auto lineAt = [&](double x, double y) {
    const Eigen::Vector3d near3 = unproject(x, y, 0.0);
    Eigen::Vector3d way = unproject(x, y, 0.5) - near3;
    way /= way.dot(ahead);
    return Line{near3 - way * near3.dot(ahead), way};
  };
  const Line middle = lineAt(0.0, 0.0);
  const Line right = lineAt(1.0, 0.0);
  const Line up = lineAt(0.0, 1.0);

  RayUniform u{};
  const auto put = [](float (&to)[4], const Eigen::Vector3d &v) {
    for (int i = 0; i < 3; ++i)
      to[i] = static_cast<float>(v[i]);
  };
  put(u.from[0], middle.from);
  put(u.from[1], right.from - middle.from);
  put(u.from[2], up.from - middle.from);
  put(u.way[0], middle.way);
  put(u.way[1], right.way - middle.way);
  put(u.way[2], up.way - middle.way);
  u.view[0] = static_cast<float>(view.x);
  u.view[1] = static_cast<float>(view.y);
  u.view[2] = static_cast<float>(view.width);
  u.view[3] = static_cast<float>(view.height);
  u.fog[0] = std::clamp(fog.sky, 0.0f, 1.0f);
  u.fog[1] = std::max(fog.shafts, 0.0f);
  u.fog[2] = std::clamp(fog.shaftFocus, 0.0f, 0.95f);
  u.fog[3] = std::max(fog.shaftDistance, 0.0f);
  return u;
}

template <typename T> PhByteArray bytesOf(const T &value) {
  return PhByteArray(reinterpret_cast<const uint8_t *>(&value), sizeof(T));
}

} // namespace

PhFogUniform phPackFog(const PhFogSettings &fog,
                       const PhMatrix4f &viewProjection,
                       const PhVector3f &eye) {
  PhFogUniform u;
  const float share = std::clamp(fog.environment, 0.0f, 1.0f);
  const float bright = std::max(fog.brightness, 0.0f);
  const auto light = [&](float signal) {
    return std::pow(std::max(signal, 0.0f), 2.2f) * bright * (1.0f - share);
  };
  u.light[0] = light(fog.color.r);
  u.light[1] = light(fog.color.g);
  u.light[2] = light(fog.color.b);
  u.light[3] = std::max(fog.density, 0.0f);
  u.shape[0] = fog.height;
  u.shape[1] = std::max(fog.falloff, 0.0f);
  u.shape[2] = std::max(fog.start, 0.0f);
  // Further than anything there is.
  constexpr float kNoEnd = 1e9f;
  u.limits[0] = std::clamp(fog.most, 0.0f, 1.0f);
  u.limits[1] = fog.end > 0.0f ? fog.end : kNoEnd;
  for (int channel = 0; channel < 3; ++channel)
    for (int i = 0; i < 4; ++i)
      u.around[channel][i] = fog.around.channels[channel][i] * share * bright;
  const Sight sight = sightOf(viewProjection.toEigen().cast<double>());
  for (int i = 0; i < 3; ++i) {
    u.eye[i] = eye[i];
    u.ahead[i] = static_cast<float>(sight.ahead[i]);
  }
  u.eye[3] = sight.flat ? 1.0f : 0.0f;
  return u;
}

PhFogRenderer::PhFogRenderer() = default;
PhFogRenderer::~PhFogRenderer() = default;

void PhFogRenderer::prepare(PhGpuCommandBuffer &commands,
                            const PhFogSettings &fog, const View &view) {
  _hasShafts = false;
  if (fog.shafts <= 0.0f || fog.density <= 0.0f || !view.sceneDepth ||
      !view.lighting || !view.lighting->shadowAtlas ||
      !view.lighting->shadowSampler || !view.lighting->lightBuffer ||
      std::ranges::none_of(view.lighting->lights,
                           &PhLightRenderData::castsShadows))
    return;
  const int width = (view.width + 1) / 2, height = (view.height + 1) / 2;
  PhGpuSampler *const nearest = PhSceneDepth::sampler();
  if (width <= 0 || height <= 0 || !nearest ||
      !ensure(_marched, uint32_t(width), uint32_t(height)) ||
      !ensure(_smooth, uint32_t(width), uint32_t(height)))
    return;

  const RayUniform rays = raysOf(fog, view);
  const PhFogUniform air = phPackFog(fog, view.viewProjection, view.eye);
  const auto begin = [&](PhGpuTexture &target, Pass pass) {
    PhGpuPipeline *pipeline = pipelineFor(pass, PhGpuSampleCount::Count1);
    PhGpuColorTargetInfo into;
    into.texture = &target;
    if (!pipeline || !commands.beginRenderPass(&into, 1))
      return false;
    PhGpuViewport viewport;
    viewport.w = static_cast<float>(width);
    viewport.h = static_cast<float>(height);
    commands.setViewport(viewport);
    commands.setScissor(PhGpuScissor{0, 0, width, height});
    commands.bindGraphicsPipeline(*pipeline);
    commands.bindFragmentSampler(0, *view.sceneDepth, *nearest);
    commands.pushFragmentUniformData(0, bytesOf(rays));
    return true;
  };

  if (!begin(*_marched, Pass::March))
    return;
  // Of those whose shadows it goes by: a line passes many places, so it does
  // not ask the grid.
  PhFrameLighting lit = *view.lighting;
  lit.grid = {};
  for (size_t i = 0; i < lit.lights.size(); ++i)
    if (i < PhFrameLighting::MaxLights && !lit.lights[i].castsShadows)
      lit.reaching[i / 32] &= ~(1u << (i % 32));
  commands.bindFragmentSampler(1, *lit.shadowAtlas, *lit.shadowSampler);
  // Without a picture among the lamps nothing reads the second.
  const bool pictures = lit.cookieAtlas && lit.cookieSampler;
  commands.bindFragmentSampler(
      2, pictures ? *lit.cookieAtlas : *lit.shadowAtlas,
      pictures ? *lit.cookieSampler : *lit.shadowSampler);
  commands.bindFragmentStorageBuffers(0, {&lit.lightBuffer, 1});
  PhLightUniformBlock lights{};
  phPackLighting(&lit, lights);
  commands.pushFragmentUniformData(1, bytesOf(lights));
  commands.pushFragmentUniformData(2, bytesOf(air));
  commands.draw(3);
  commands.endRenderPass();

  if (!begin(*_smooth, Pass::Smooth))
    return;
  commands.bindFragmentSampler(1, *_marched, *nearest);
  commands.pushFragmentUniformData(1, bytesOf(air));
  commands.draw(3);
  commands.endRenderPass();
  _hasShafts = true;
}

void PhFogRenderer::draw(PhGpuCommandBuffer &commands, const PhFogSettings &fog,
                         const View &view) {
  PhGpuSampler *const nearest = PhSceneDepth::sampler();
  if (fog.density <= 0.0f || !view.sceneDepth || !nearest)
    return;
  const RayUniform rays = raysOf(fog, view);
  const PhFogUniform air = phPackFog(fog, view.viewProjection, view.eye);
  const auto over = [&](Pass pass, PhGpuTexture *second) {
    PhGpuPipeline *pipeline = pipelineFor(pass, view.sampleCount);
    if (!pipeline)
      return;
    commands.bindGraphicsPipeline(*pipeline);
    commands.bindFragmentSampler(0, *view.sceneDepth, *nearest);
    if (second)
      commands.bindFragmentSampler(1, *second, *nearest);
    commands.pushFragmentUniformData(0, bytesOf(rays));
    commands.pushFragmentUniformData(1, bytesOf(air));
    commands.draw(3);
  };
  over(Pass::Fog, nullptr);
  if (_hasShafts)
    over(Pass::Apply, _smooth.get());
}
