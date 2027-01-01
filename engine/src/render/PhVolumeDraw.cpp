#include "render/PhVolumeDraw.hpp"

#include "PhEngine.hpp"
#include "core/PhByteArray.hpp"
#include "core/PhLog.hpp"
#include "gpu/PhGpuCommandBuffer.hpp"
#include "gpu/PhGpuComputePipeline.hpp"
#include "gpu/PhGpuDevice.hpp"
#include "gpu/PhGpuPipeline.hpp"
#include "gpu/PhGpuSampler.hpp"
#include "gpu/PhGpuServer.hpp"
#include "gpu/PhGpuShader.hpp"
#include "gpu/PhGpuTexture.hpp"
#include "render/PhEnvironmentMap.hpp"
#include "render/PhFog.hpp"
#include "render/PhLightBuffer.hpp"
#include "render/PhLighting3d.hpp"
#include "render/PhMeshDepth.hpp"
#include "render/PhPostProcessChain.hpp"
#include "render/PhSceneDepth.hpp"
#include "render/PhSight.hpp"
#include "render/PhSmokeShadows.hpp"
#include "resource/3d/PhSurfaceMaterial3dResource.hpp"
#include "resource/texture/PhTextureResource.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <map>
#include <memory>
#include <tuple>
#include <utility>
#include <vector>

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
  float shape[4];
  float drift[4];
  float flame[4];
  float flowPart[4];
  float glows[16][4];
  float clipDepth[4];
  float clipScale[4];
  float gaps[4];
};
static_assert(sizeof(VolumeUniform) == 512);

// Must match volume_light.comp.hlsl's Volume.
struct LightUniform {
  float toWorld[16];
  float toBox[16];
  float box[4];
  float look[4];
  struct Other {
    float toBox[16];
    float box[4];
    float look[4];
    uint32_t lights[8];
  } others[PhVolumeLight::MaxOthers];
};
static_assert(sizeof(LightUniform) == 672);

constexpr uint32_t kThreads = 4;

struct Cache {
  std::array<std::unique_ptr<PhGpuShader>, 2> shaders; // [for marks]
  // By the samples of a pixel, whether the cube is seen turned over, and
  // whether it is for marks.
  std::map<std::tuple<PhGpuSampleCount, bool, bool>,
           std::unique_ptr<PhGpuPipeline>>
      pipelines;
  std::unique_ptr<PhGpuSampler> between;
  std::unique_ptr<PhGpuComputePipeline> light;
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
  if (!made.light) {
    PhGpuComputePipeline::Desc desc;
    desc.path = "exe://shader/volume_light.comp.spv";
    desc.samplers = 4 + PhVolumeLight::MaxOthers;
    desc.readOnlyStorageBuffers = 1;
    desc.readWriteStorageTextures = 1;
    desc.uniformBuffers = 2;
    desc.threadsX = desc.threadsY = desc.threadsZ = kThreads;
    auto light = device.newComputePipeline();
    if (!light->create(desc))
      return false;
    made.light = std::move(light);
  }
  return true;
}

PhGpuShader *shaderFor(PhGpuDevice &device, bool marks) {
  auto &slot = cache().shaders[marks];
  if (slot)
    return slot.get();
  auto shader = device.newShader();
  if (!shader->loadVertexBytecodeFromFile("exe://shader/volume.vert.spv") ||
      !shader->loadFragmentBytecodeFromFile(
          marks ? "exe://shader/volume_mark.frag.spv"
                : "exe://shader/volume.frag.spv")) {
    PH_LOG_ERROR("PhVolumeDraw: failed to load the shaders");
    return nullptr;
  }
  shader->setVertexUniformBufferCount(1);
  shader->setFragmentSamplerCount(marks ? 2 : 6);
  shader->setFragmentUniformBufferCount(marks ? 1 : 3);
  if (!shader->create() || !shader->isValid())
    return nullptr;
  slot = std::move(shader);
  return slot.get();
}

PhGpuDevice *ready() {
  auto *server = PhEngine::instance().findSubsystem<PhGpuServer>();
  if (!server || !server->device())
    return nullptr;
  Cache &made = cache();
  // It outlives the server, whose device all of it belongs to.
  if (made.teardownServer != server) {
    made.teardownServer = server;
    server->addDeviceTeardownHandler([] {
      cache().pipelines.clear();
      cache().shaders = {};
      cache().light.reset();
      cache().between.reset();
      cache().teardownServer = nullptr;
    });
  }
  return ensure(*server->device()) ? server->device() : nullptr;
}

PhGpuPipeline *pipelineFor(PhGpuSampleCount samples, bool turned, bool marks) {
  PhGpuDevice *const device = ready();
  if (!device)
    return nullptr;
  Cache &made = cache();
  auto &slot = made.pipelines[{samples, turned, marks}];
  if (slot)
    return slot.get();

  PhGpuGraphicsPipelineDesc desc;
  desc.shader = shaderFor(*device, marks);
  if (!desc.shader)
    return nullptr;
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
  if (marks) {
    // Its shader says how deep it is.
    desc.depthTestEnable = desc.depthWriteEnable = true;
    desc.depthCompareOp = PhGpuCompareOp::Less;
    phLeaveMark(desc);
  }
  auto pipeline = device->newPipeline();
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

// About the middle of a box.
float radiusOf(const PhVolumeDraw &draw) {
  float radius = 0.0f;
  for (int corner = 0; corner < 4; ++corner) {
    Eigen::Vector3f half = draw.size.toEigen() * 0.5f;
    half.y() *= corner & 1 ? 1.0f : -1.0f;
    half.z() *= corner & 2 ? 1.0f : -1.0f;
    radius = std::max(
        radius, (draw.world.toEigen().topLeftCorner<3, 3>() * half).norm());
  }
  return radius;
}

// Of the smoke that is in the way of lights, what is nearest to the box of
// `draw`, whose own is `smoke`.
std::vector<const PhSmokeCaster *> othersNear(const PhVolumeDraw &draw,
                                              const PhGpuTexture &smoke) {
  std::vector<std::pair<float, const PhSmokeCaster *>> found;
  if (draw.lighting->smokes)
    for (const PhSmokeCaster &other : *draw.lighting->smokes)
      if (other.smoke && other.smoke != &smoke &&
          other.draw.look.opacity > 0.0f &&
          other.draw.world.inverse().toEigen().allFinite())
        found.emplace_back((other.draw.world.toEigen().topRightCorner<3, 1>() -
                            draw.world.toEigen().topRightCorner<3, 1>())
                                   .norm() -
                               radiusOf(other.draw),
                           &other);
  // Of those as far off the first, for it not to change from view to view.
  std::ranges::stable_sort(found, {},
                           [](const auto &each) { return each.first; });
  std::vector<const PhSmokeCaster *> others;
  for (const auto &[distance, other] : found)
    if (others.size() < PhVolumeLight::MaxOthers)
      others.push_back(other);
  return others;
}

float linearOf(float signal) { return std::pow(std::max(signal, 0.0f), 2.2f); }

} // namespace

PhVolumeLight::PhVolumeLight() = default;
PhVolumeLight::~PhVolumeLight() = default;

void PhVolumeLight::release() {
  _isReady = false;
  _texture.reset();
}

bool PhVolumeLight::prepare(PhGpuCommandBuffer &commands, PhGpuTexture &smoke,
                            const PhVolumeDraw &draw) {
  _isReady = false;
  const PhFrameLighting *const lit = draw.lighting;
  if (!lit || lit->lights.empty() || !lit->lightBuffer)
    return false;
  const PhMatrix4f toBox = draw.world.inverse();
  PhGpuDevice *const device = ready();
  const auto white = PhSurfaceMaterial3dResource::whiteTexture();
  if (!device || !toBox.toEigen().allFinite() || !white ||
      !white->gpuTexture() || !white->gpuSampler())
    return false;

  std::array<uint32_t, 3> cells = {smoke.width(), smoke.height(),
                                   smoke.depthOrLayers()};
  const uint32_t longest = std::max({cells[0], cells[1], cells[2]});
  if (longest > MaxCells)
    for (uint32_t &count : cells)
      count = std::max(count * MaxCells / longest, 1u);
  if (!_texture || _texture->width() != cells[0] ||
      _texture->height() != cells[1] || _texture->depthOrLayers() != cells[2]) {
    auto texture = device->newTexture();
    texture->setType(PhGpuTextureType::Texture3D);
    texture->setFormat(PhGpuTextureFormat::RGBA16F);
    texture->setSize(cells[0], cells[1], cells[2]);
    texture->setUsage(PhGpuTextureUsage::Sampler |
                      PhGpuTextureUsage::ComputeStorageWrite);
    if (!texture->create())
      return false;
    _texture = std::move(texture);
  }

  LightUniform volume{};
  put(volume.toWorld, draw.world);
  put(volume.toBox, toBox);
  for (int i = 0; i < 3; ++i)
    volume.box[i] = draw.size[i] * 0.5f;
  volume.box[3] = std::max(draw.edgeSoftness, 0.0f);
  volume.look[0] = std::max(draw.look.opacity, 0.0f);
  volume.look[1] = std::clamp(draw.look.scattering, 0.0f, 1.0f);
  const std::vector<const PhSmokeCaster *> others = othersNear(draw, smoke);
  volume.look[2] = static_cast<float>(others.size());
  volume.look[3] = draw.gaps ? static_cast<float>(draw.gapBlock) : 0.0f;
  for (size_t k = 0; k < others.size(); ++k) {
    const PhVolumeDraw &other = others[k]->draw;
    LightUniform::Other &out = volume.others[k];
    put(out.toBox, other.world.inverse());
    for (int i = 0; i < 3; ++i)
      out.box[i] = other.size[i] * 0.5f;
    out.box[3] = std::max(other.edgeSoftness, 0.0f);
    out.look[0] = other.look.opacity;
    // As on things (PhLightMapBaker): of those that cast shadows.
    for (size_t i = 0;
         i < std::min(lit->lights.size(), PhFrameLighting::MaxLights); ++i)
      if (lit->lights[i].castsShadows &&
          (lit->lights[i].affects & others[k]->layers) != 0)
        out.lights[i / 32] |= 1u << (i % 32);
  }
  // Of those that reach the box: its cells are not places in the picture, so
  // they do not ask the grid.
  PhFrameLighting near = *lit;
  near.grid = {};
  const Eigen::Matrix4f &place = draw.world.toEigen();
  const float across = radiusOf(draw);
  for (size_t i = 0;
       i < std::min(lit->lights.size(), PhFrameLighting::MaxLights); ++i) {
    const PhLightReach reach = phLightReach(lit->lights[i]);
    if (reach.radius >= 0.0f &&
        (reach.middle.toEigen() - place.topRightCorner<3, 1>()).norm() >
            reach.radius + across)
      near.reaching[i / 32] &= ~(1u << (i % 32));
  }
  PhLightUniformBlock lights{};
  phPackLighting(&near, lights);

  // Not in place: a view drawn before this one may still read its own.
  const PhGpuStorageTextureTarget target{_texture.get()};
  if (!commands.beginComputePass({&target, 1}, {}))
    return false;
  commands.bindComputePipeline(*cache().light);
  const auto bind = [&](uint32_t slot, PhGpuTexture *texture,
                        PhGpuSampler *sampler) {
    const bool there = texture && sampler;
    commands.bindComputeSampler(slot, there ? *texture : *white->gpuTexture(),
                                there ? *sampler : *white->gpuSampler());
  };
  bind(0, &smoke, cache().between.get());
  bind(1, lit->shadowAtlas, lit->shadowSampler);
  bind(2, lit->cookieAtlas, lit->cookieSampler);
  // One that is not there is not read, but has to be of three dimensions.
  for (size_t k = 0; k < MaxOthers; ++k)
    bind(static_cast<uint32_t>(3 + k),
         k < others.size() ? others[k]->smoke : &smoke, cache().between.get());
  bind(3 + MaxOthers, draw.gaps ? draw.gaps : &smoke, cache().between.get());
  commands.bindComputeStorageBuffers(0, {&near.lightBuffer, 1});
  commands.pushComputeUniformData(0, bytesOf(volume));
  commands.pushComputeUniformData(1, bytesOf(lights));
  const auto groups = [](uint32_t count) {
    return (count + kThreads - 1) / kThreads;
  };
  commands.dispatch(groups(cells[0]), groups(cells[1]), groups(cells[2]));
  commands.endComputePass();
  _isReady = true;
  return true;
}

bool phDrawVolume(PhGpuCommandBuffer &commands, PhGpuTexture &smoke,
                  PhGpuTexture *light, const PhVolumeDraw &draw) {
  Eigen::Matrix4f cube = draw.world.toEigen();
  for (int axis = 0; axis < 3; ++axis)
    cube.col(axis) *= draw.size[axis];
  const PhMatrix4f toClip = draw.viewProjection * PhMatrix4f(cube);
  const float inside = toClip.determinant();
  const PhMatrix4f toBox = draw.world.inverse();
  // Flat, there is nothing to look through.
  if (!std::isfinite(inside) || inside == 0.0f || !toBox.toEigen().allFinite())
    return false;
  PhGpuPipeline *const pipeline =
      pipelineFor(draw.sampleCount, inside < 0.0f, draw.mark.has_value());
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
  const PhVolumeLook &look = draw.look;
  volume.look[0] = linearOf(look.tint.r);
  volume.look[1] = linearOf(look.tint.g);
  volume.look[2] = linearOf(look.tint.b);
  volume.look[3] = std::max(look.opacity, 0.0f);
  volume.march[0] = static_cast<float>(std::max(draw.steps, 1));
  volume.march[1] = !draw.lighting ? 0.0f : light ? 2.0f : 1.0f;
  if (draw.mark) {
    volume.march[2] = static_cast<float>(draw.mark->picture);
    volume.march[3] = static_cast<float>(draw.mark->thing);
    const Eigen::Matrix4f &clip = draw.viewProjection.toEigen();
    for (int i = 0; i < 4; ++i) {
      volume.clipDepth[i] = clip(2, i);
      volume.clipScale[i] = clip(3, i);
    }
  }
  const float lump = std::max(look.detailSize, 1e-4f);
  volume.shape[0] = std::max(draw.edgeSoftness, 0.0f);
  volume.shape[1] = std::clamp(look.detail, 0.0f, 1.0f);
  volume.shape[2] = 1.0f / lump;
  volume.shape[3] = lump;
  for (int i = 0; i < 3; ++i) {
    volume.drift[i] = draw.drift[i] / lump;
    // It has the far faces of the last cells too.
    volume.flowPart[i] =
        float(draw.flowCells[i]) / float(draw.flowCells[i] + 1);
  }
  volume.flame[0] = draw.flow ? std::max(look.flame, 0.0f) : 0.0f;
  volume.flame[1] = look.flameHeat[0];
  volume.flame[2] =
      1.0f / std::max(look.flameHeat[1] - look.flameHeat[0], 1e-4f);
  if (volume.flame[0] > 0.0f)
    for (int i = 0; i < 16; ++i) {
      const PhColor color = look.flameColors.color(float(i) / 15.0f);
      volume.glows[i][0] = linearOf(color.r) * color.a;
      volume.glows[i][1] = linearOf(color.g) * color.a;
      volume.glows[i][2] = linearOf(color.b) * color.a;
    }

  volume.gaps[0] = static_cast<float>(smoke.width());
  volume.gaps[1] = static_cast<float>(smoke.height());
  volume.gaps[2] = static_cast<float>(smoke.depthOrLayers());
  volume.gaps[3] = draw.gaps ? static_cast<float>(draw.gapBlock) : 0.0f;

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
  if (draw.mark) {
    bind(1, draw.flow ? draw.flow : &smoke, cache().between.get());
    commands.pushVertexUniformData(0, bytesOf(box));
    commands.pushFragmentUniformData(0, bytesOf(volume));
    commands.draw(36);
    return true;
  }
  bind(1, isHidden ? draw.sceneDepth : nullptr, nearest);
  bind(2, light ? light : &smoke, cache().between.get());
  bind(3, isAround ? around->irradiance : nullptr,
       isAround ? around->mapSampler : nullptr);
  bind(4, draw.flow ? draw.flow : &smoke, cache().between.get());
  bind(5, draw.gaps ? draw.gaps : &smoke, cache().between.get());
  commands.pushVertexUniformData(0, bytesOf(box));
  commands.pushFragmentUniformData(0, bytesOf(volume));
  commands.pushFragmentUniformData(1, bytesOf(lights));
  commands.pushFragmentUniformData(
      2, bytesOf(draw.fog ? *draw.fog : PhFogUniform()));
  commands.draw(36);
  return true;
}
