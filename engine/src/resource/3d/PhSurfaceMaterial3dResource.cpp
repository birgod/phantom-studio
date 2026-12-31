#include "resource/3d/PhSurfaceMaterial3dResource.hpp"

#include "PhEngine.hpp"
#include "core/PhByteArray.hpp"
#include "core/PhImage.hpp"
#include "gpu/PhGpuCommandBuffer.hpp"
#include "gpu/PhGpuDevice.hpp"
#include "gpu/PhGpuPipeline.hpp"
#include "gpu/PhGpuSampler.hpp"
#include "gpu/PhGpuServer.hpp"
#include "gpu/PhGpuShader.hpp"
#include "gpu/PhGpuTexture.hpp"
#include "reflection/PhReflection.hpp"
#include "render/PhFog.hpp"
#include "render/PhLightBuffer.hpp"
#include "render/PhLighting3d.hpp"
#include "render/PhMeshPlacements.hpp"
#include "render/PhMeshVertices.hpp"
#include "render/PhPostProcessChain.hpp"
#include "render/PhVertexOffset.hpp"
#include "resource/3d/PhMesh3dResource.hpp"
#include "resource/texture/PhImageTextureResource.hpp"
#include "resource/texture/PhTextureResource.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <cstddef>
#include <cstring>
#include <map>
#include <mutex>
#include <string>
#include <string_view>
#include <tuple>

// What surface_lit declares, for a material that stands in for its own shader
// with it (PhLitMaterial3dResource::fragmentSamplerCount).
constexpr uint32_t kLitSamplers = 6;

// Vertex uniform block, matching surface.vert.hlsl TransformBlock.
struct SurfaceTransformBlock {
  float mvp[16];
  float model[16];
};
static_assert(sizeof(SurfaceTransformBlock) == 128,
              "SurfaceTransformBlock must be 128 bytes");

struct SurfaceInstancedTransformBlock {
  float viewProjection[16];
  float models[PhSurfaceMaterial3dResource::MaxInstancesPerDraw][16];
};
static_assert(sizeof(SurfaceInstancedTransformBlock) == 2112,
              "SurfaceInstancedTransformBlock must stay below SDL's 4 KiB UBO "
              "section");

struct SurfacePlacedTransformBlock {
  float viewProjection[16];
  uint32_t placing[4];
};
static_assert(sizeof(SurfacePlacedTransformBlock) == 80,
              "SurfacePlacedTransformBlock must match surface.vert.hlsl");

namespace {

// One pipeline per distinct GPU state, shared by every material that lands on
// the same key. The white fallback texture is shared the same way.
struct SurfacePipelineEntry {
  std::unique_ptr<PhGpuShader> shader;
  std::shared_ptr<PhGpuPipeline> pipeline;
};

// Key: (fragment shader, doubleSided, transparent, sampleCount, instanced,
// wireframe, topology, mirrored, vertex shader, front faces culled, depth
// written though transparent, additive, second texture coordinates, nothing
// blended though transparent, how the vertices lie). The shading mode is folded
// in as the shader name plus the fill mode, which is all of it that reaches the
// pipeline.
using SurfacePipelineKey =
    std::tuple<std::string, bool, bool, PhGpuSampleCount, int, bool,
               PhMesh3d::Topology, bool, std::string, bool, bool, bool, bool,
               bool, PhMeshVertexLayout>;

// A shader by name: the engine's, or one at a path of its own.
std::string shaderPath(std::string_view name, std::string_view stage) {
  std::string path = name.find("://") == std::string_view::npos
                         ? "exe://shader/" + std::string(name)
                         : std::string(name);
  return path + "." + std::string(stage) + ".spv";
}

struct SurfacePipelineCache {
  std::map<SurfacePipelineKey, SurfacePipelineEntry> pipelines;
  std::shared_ptr<PhTextureResource> fallbackTex;
  // The server whose teardown this cache is hooked into; null once torn down.
  PhGpuServer *teardownServer = nullptr;
  // Goes up whenever pipelines are let go: the materials' pointers to them
  // are good for one generation.
  uint64_t generation = 0;
};

SurfacePipelineCache &surfacePipelineCache() {
  static SurfacePipelineCache cache;
  return cache;
}

// The cache outlives the GPU server, so its GPU objects must be dropped before
// the device they belong to is destroyed.
void ensureTeardownRegistered(PhGpuServer &server) {
  auto &cache = surfacePipelineCache();
  if (cache.teardownServer == &server)
    return;
  cache.teardownServer = &server;
  server.addDeviceTeardownHandler([] {
    auto &cache = surfacePipelineCache();
    cache.pipelines.clear();
    ++cache.generation;
    cache.fallbackTex.reset();
    cache.teardownServer = nullptr;
  });
}

} // namespace

struct PhSurfaceMaterial3dResource::Impl {
  // Non-owning views into the process-wide cache, which owns them and drops
  // them at device teardown. A material must not extend their lifetime past
  // the GPU device, so these are raw and refreshed by ensurePipeline().
  std::array<PhGpuPipeline *, 3> pipelines{}; // [Placing]
  const PhTextureResource *fallbackTex = nullptr;

  // Set on the engine's thread, read by a draw on a scene's.
  std::atomic<bool> doubleSided{true};
  std::atomic<bool> transparent{false};
  std::atomic<bool> additive{false};
  std::atomic<float> alphaCutoff{0.0f};
  std::atomic<bool> translucentShadow{false};
  // What the cached pipeline pointers were built for. A draw's alone: draws
  // are made one at a time, under the GPU lock.
  bool pipelineDoubleSided = true;
  bool pipelineTransparent = false;
  bool pipelineTransparentDepth = false;
  bool pipelineAdditive = false;
  std::string pipelineShader;
  uint64_t pipelineGeneration = 0;
  PhShadingMode pipelineMode = PhShadingMode::Full;
  PhMesh3d::Topology pipelineTopology = PhMesh3d::Topology::Triangles;
  PhGpuSampleCount pipelineSampleCount = PhGpuSampleCount::Count1;
  bool pipelineMirrored = false;
  bool pipelineSecondTexCoords = false;
  PhMeshVertexLayout pipelineVertexLayout = PhMeshVertexLayout::Full;
  bool pipelineReplaces = false;
};

// Fragment uniform block for the unlit shader, which is what wireframe draws
// with. Must match surface.frag.hlsl under PH_SURFACE_UNLIT.
struct SurfaceUnlitBlock {
  float baseColor[4];
  int32_t flags[4];
  float unlitParams[4];
};
static_assert(sizeof(SurfaceUnlitBlock) == 48,
              "SurfaceUnlitBlock must be 48 bytes");

PhSurfaceMaterial3dResource::PhSurfaceMaterial3dResource()
    : _impl(std::make_unique<Impl>()) {}
PhSurfaceMaterial3dResource::~PhSurfaceMaterial3dResource() = default;

bool PhSurfaceMaterial3dResource::doubleSided() const {
  return _impl->doubleSided;
}
void PhSurfaceMaterial3dResource::setDoubleSided(bool v) {
  if (_impl->doubleSided == v)
    return;
  _impl->doubleSided = v;
  notifyPropertyChanged("doubleSided");
}

bool PhSurfaceMaterial3dResource::transparent() const {
  return _impl->transparent;
}
void PhSurfaceMaterial3dResource::setTransparent(bool v) {
  if (_impl->transparent == v)
    return;
  _impl->transparent = v;
  notifyPropertyChanged("transparent");
}

bool PhSurfaceMaterial3dResource::additive() const { return _impl->additive; }
void PhSurfaceMaterial3dResource::setAdditive(bool v) {
  if (_impl->additive == v)
    return;
  _impl->additive = v;
  notifyPropertyChanged("additive");
}

float PhSurfaceMaterial3dResource::alphaCutoff() const {
  return _impl->alphaCutoff;
}
void PhSurfaceMaterial3dResource::setAlphaCutoff(float cutoff) {
  cutoff = std::clamp(cutoff, 0.0f, 1.0f);
  if (_impl->alphaCutoff == cutoff)
    return;
  _impl->alphaCutoff = cutoff;
  notifyPropertyChanged("alphaCutoff");
}

bool PhSurfaceMaterial3dResource::translucentShadow() const {
  return _impl->translucentShadow;
}
void PhSurfaceMaterial3dResource::setTranslucentShadow(bool v) {
  if (_impl->translucentShadow == v)
    return;
  _impl->translucentShadow = v;
  notifyPropertyChanged("translucentShadow");
}

void PhSurfaceMaterial3dResource::bindVertexTexture(
    PhGpuCommandBuffer &cb, uint32_t slot,
    const std::shared_ptr<PhTextureResource> &texture) const {
  const PhTextureResource *t =
      (texture && texture->isGpuReady()) ? texture.get() : _impl->fallbackTex;
  if (!t || !t->isGpuReady())
    return;
  auto *gpuTexture = t->gpuTexture();
  auto *sampler = t->gpuSampler();
  if (gpuTexture && sampler)
    cb.bindVertexSampler(slot, *gpuTexture, *sampler);
}

void PhSurfaceMaterial3dResource::bindTexture(
    PhGpuCommandBuffer &cb, uint32_t slot,
    const std::shared_ptr<PhTextureResource> &texture) const {
  const PhTextureResource *t =
      (texture && texture->isGpuReady()) ? texture.get() : _impl->fallbackTex;
  if (!t || !t->isGpuReady())
    return;
  auto *gpuTexture = t->gpuTexture();
  auto *sampler = t->gpuSampler();
  if (gpuTexture && sampler)
    cb.bindFragmentSampler(slot, *gpuTexture, *sampler);
}

bool PhSurfaceMaterial3dResource::bindsLinearLight(
    const std::shared_ptr<PhTextureResource> &texture) const {
  // What bindTexture binds: the fallback, an RGBA8 white, when the texture is
  // not ready.
  if (!texture || !texture->isGpuReady())
    return false;
  const PhGpuTexture *gpuTexture = texture->gpuTexture();
  return gpuTexture && phHoldsLinearLight(gpuTexture->format());
}

int PhSurfaceMaterial3dResource::emissionMapFlag(
    const std::shared_ptr<PhTextureResource> &texture) const {
  return !texture ? 0 : bindsLinearLight(texture) ? 2 : 1;
}

std::shared_ptr<PhTextureResource> PhSurfaceMaterial3dResource::whiteTexture() {
  auto *server = PhEngine::instance().findSubsystem<PhGpuServer>();
  if (!server || !server->device())
    return nullptr;
  ensureTeardownRegistered(*server);
  auto &white = surfacePipelineCache().fallbackTex;
  if (!white) {
    auto image = std::make_shared<PhImage>(1, 1, PhImage::Format::RGBA8);
    std::memset(image->data(), 255, 4);
    auto texture = std::make_shared<PhImageTextureResource>();
    texture->setImage(image);
    texture->prepareGpuResources();
    white = std::move(texture);
  }
  return white;
}

// Which shader draws this material for a draw. Wireframe wants edges in a flat
// colour, which is exactly the unlit shader with a line fill. Lines have no
// normals to light, so they take the unlit shader in every mode.
const char *PhSurfaceMaterial3dResource::shaderNameFor(
    const PhMaterialRenderContext &ctx) const {
  if (ctx.topology == PhMesh3d::Topology::Lines)
    return "surface_unlit";
  switch (ctx.shadingMode) {
  case PhShadingMode::Wireframe:
    return "surface_unlit";
  case PhShadingMode::Simple:
    return simpleFragmentShaderName();
  case PhShadingMode::Full:
    break;
  }
  return fragmentShaderName();
}

std::optional<PhMaterial3dResource::ShadowCutout>
PhSurfaceMaterial3dResource::shadowCutout() const {
  // A blended surface casts as before: solid.
  const float cutoff = alphaCutoff();
  if (cutoff <= 0.0f || isTransparent())
    return std::nullopt;
  auto source = alphaSource();
  if (source)
    source->cutoff = cutoff;
  return source;
}

bool PhSurfaceMaterial3dResource::staysOnMesh() const {
  const std::string_view vertices = vertexShaderName();
  return vertices == PhSurfaceMaterial3dResource::vertexShaderName() ||
         vertices == kObjectVertexShader;
}

bool PhSurfaceMaterial3dResource::isSolid() const {
  // One of a plugin may leave out what it likes.
  return !isTransparent() && alphaCutoff() <= 0.0f && staysOnMesh() &&
         !cullsFrontFaces() &&
         std::string_view(fragmentShaderName()).find("://") ==
             std::string_view::npos;
}

std::optional<PhMaterial3dResource::Share>
PhSurfaceMaterial3dResource::share() const {
  auto source = alphaSource();
  if (!source || !isTransparent())
    return std::nullopt;
  Share out{std::move(*source)};
  out.cutoff = alphaCutoff();
  // Its opacity counts for nothing until it is told to blend.
  out.isWhole = !transparent() && !additive();
  out.isOneSided = !doubleSided();
  return out;
}

bool PhSurfaceMaterial3dResource::ensurePipeline(
    Placing placing, const PhMaterialRenderContext &ctx) {
  // The cached pointer is only good for the mode, topology and sample count it
  // was built for; a viewport that switches modes rebuilds -- as does a
  // material seen by an MSAA camera and a single-sampled view in turn -- and
  // the process-wide cache means the previous one is still there to switch
  // back to.
  const PhShadingMode mode = ctx.shadingMode;
  // Laid out flat, a part may lie either way round.
  const bool doubleSided =
      _impl->doubleSided || (ctx.lighting && ctx.lighting->isLaidOut);
  // A material drawn as another's pass (an outline) is as transparent as it.
  const bool transparent = isTransparent();
  const bool additive = _impl->additive;
  // A glow has nothing of its own to hide.
  const bool transparentDepth =
      transparent && !additive && writesDepthWhenTransparent();
  const char *shader = shaderNameFor(ctx);
  const bool takesSecond = takesSecondTexCoords();
  const bool secondTexCoords =
      ctx.secondTexCoords &&
      (takesSecond ||
       (readsSecondTexCoords() && shader != std::string_view("surface_unlit")));
  // Only its own shader has what is behind.
  const bool replaces = transparent && !additive &&
                        shader == std::string_view(fragmentShaderName()) &&
                        replacesWhatIsBehind();
  const bool sameState =
      _impl->pipelineGeneration == surfacePipelineCache().generation &&
      _impl->pipelineShader == shader &&
      _impl->pipelineDoubleSided == doubleSided &&
      _impl->pipelineTransparent == transparent &&
      _impl->pipelineTransparentDepth == transparentDepth &&
      _impl->pipelineAdditive == additive && _impl->pipelineMode == mode &&
      _impl->pipelineTopology == ctx.topology &&
      _impl->pipelineSampleCount == ctx.sampleCount &&
      _impl->pipelineMirrored == ctx.mirrored &&
      _impl->pipelineSecondTexCoords == secondTexCoords &&
      _impl->pipelineVertexLayout == ctx.vertexLayout &&
      _impl->pipelineReplaces == replaces;
  PhGpuPipeline *&activePipeline =
      _impl->pipelines[static_cast<size_t>(placing)];
  if (sameState && activePipeline && activePipeline->isValid())
    return true;
  if (!sameState)
    _impl->pipelines.fill(nullptr);
  _impl->pipelineShader = shader;
  _impl->pipelineGeneration = surfacePipelineCache().generation;
  _impl->pipelineDoubleSided = doubleSided;
  _impl->pipelineTransparent = transparent;
  _impl->pipelineTransparentDepth = transparentDepth;
  _impl->pipelineAdditive = additive;
  _impl->pipelineMode = mode;
  _impl->pipelineTopology = ctx.topology;
  _impl->pipelineSampleCount = ctx.sampleCount;
  _impl->pipelineMirrored = ctx.mirrored;
  _impl->pipelineSecondTexCoords = secondTexCoords;
  _impl->pipelineVertexLayout = ctx.vertexLayout;
  _impl->pipelineReplaces = replaces;

  auto *gs = PhEngine::instance().findSubsystem<PhGpuServer>();
  if (!gs || !gs->device())
    return false;
  auto *device = gs->device();

  auto &cache = surfacePipelineCache();
  ensureTeardownRegistered(*gs);
  _impl->fallbackTex = whiteTexture().get();

  const bool wireframe = mode == PhShadingMode::Wireframe;
  const SurfacePipelineKey key{shader,
                               doubleSided,
                               transparent,
                               ctx.sampleCount,
                               static_cast<int>(placing),
                               wireframe,
                               ctx.topology,
                               ctx.mirrored,
                               vertexShaderName(),
                               cullsFrontFaces(),
                               transparentDepth,
                               additive,
                               secondTexCoords,
                               replaces,
                               ctx.vertexLayout};
  auto &entry = cache.pipelines[key];
  if (!entry.pipeline || !entry.pipeline->isValid()) {
    constexpr const char *kPlacings[] = {"", "_instanced", "_placed"};
    const std::string form = secondTexCoords && !takesSecond ? "_uv2" : "";
    const std::string vertPath = shaderPath(
        std::get<8>(key) + form + kPlacings[static_cast<size_t>(placing)],
        "vert");
    const std::string fragPath = shaderPath(std::get<0>(key) + form, "frag");

    auto gpuShader = device->newShader();
    if (!gpuShader->loadVertexBytecodeFromFile(vertPath) ||
        !gpuShader->loadFragmentBytecodeFromFile(fragPath))
      return false;
    // The substitute shader declares its own slots, not this material's.
    const bool substituted = std::get<0>(key) != fragmentShaderName();
    const bool lit = substituted
                         ? std::get<0>(key) == std::string("surface_lit")
                         : usesLighting();
    const uint32_t samplers =
        substituted ? (lit ? kLitSamplers : 1u) : fragmentSamplerCount();
    gpuShader->setVertexUniformBufferCount(vertexUniformBufferCount());
    gpuShader->setVertexSamplerCount(vertexSamplerCount());
    gpuShader->setVertexStorageBufferCount(placing == Placing::Placed ? 2 : 0);
    gpuShader->setFragmentSamplerCount(samplers);
    gpuShader->setFragmentStorageBufferCount(lit ? 1 : 0);
    // 0: per-draw material parameters, 1: per-frame scene lighting where it is
    // lit, then the fog.
    const bool fogged = substituted || usesFog();
    gpuShader->setFragmentUniformBufferCount(1 + (lit ? 1 : 0) +
                                             (fogged ? 1 : 0));
    if (!gpuShader->create() || !gpuShader->isValid())
      return false;

    auto pipeline = device->newPipeline();
    PhGpuGraphicsPipelineDesc desc;
    desc.shader = gpuShader.get();
    desc.topology = std::get<6>(key) == PhMesh3d::Topology::Lines
                        ? PhGpuPrimitiveTopology::LineList
                        : PhGpuPrimitiveTopology::TriangleList;

    phTakeMeshVertices(desc, std::get<14>(key));
    if (secondTexCoords || takesSecond)
      phTakeSecondTexCoords(desc, secondTexCoords);

    // Lit surfaces render into the scene's HDR target; tone mapping happens
    // later, in the post-process chain.
    desc.colorAttachmentFormats.push_back(PhPostProcessChain::HdrFormat);
    desc.sampleCount = std::get<3>(key);
    desc.fillMode =
        std::get<5>(key) ? PhGpuFillMode::Line : PhGpuFillMode::Fill;
    // A mirroring model turns its faces over, and so which side is culled.
    desc.cullMode = std::get<1>(key) ? PhGpuCullMode::None
                    : std::get<7>(key) != std::get<9>(key)
                        ? PhGpuCullMode::Front
                        : PhGpuCullMode::Back;
    desc.depthTestEnable = true;
    // Transparent surfaces test depth (so they hide behind opaque geometry) but
    // do not write it, so overlapping alpha layers all composite instead of one
    // occluding the rest.
    const bool transparent = std::get<2>(key);
    const bool replaces = std::get<13>(key);
    desc.depthWriteEnable = !transparent || std::get<10>(key) || replaces;
    if (transparent && !replaces) {
      const bool add = std::get<11>(key);
      desc.blendEnable = true;
      desc.srcColorBlendFactor = PhGpuBlendFactor::SrcAlpha;
      desc.dstColorBlendFactor =
          add ? PhGpuBlendFactor::One : PhGpuBlendFactor::OneMinusSrcAlpha;
      desc.colorBlendOp = PhGpuBlendOp::Add;
      // Added light covers nothing: what is behind keeps its coverage.
      desc.srcAlphaBlendFactor =
          add ? PhGpuBlendFactor::Zero : PhGpuBlendFactor::One;
      desc.dstAlphaBlendFactor =
          add ? PhGpuBlendFactor::One : PhGpuBlendFactor::OneMinusSrcAlpha;
      desc.alphaBlendOp = PhGpuBlendOp::Add;
    }
    desc.depthAttachmentFormat = PhGpuTextureFormat::D32F;

    pipeline->setDescriptor(desc);
    if (!pipeline->create())
      return false;

    entry.shader = std::move(gpuShader);
    entry.pipeline = std::move(pipeline);
  }

  activePipeline = entry.pipeline.get();
  return true;
}

// What ensurePipeline made ready.
void PhSurfaceMaterial3dResource::bindPipeline(
    PhGpuCommandBuffer &cb, Placing placing,
    const PhMaterialRenderContext &ctx) {
  cb.bindGraphicsPipeline(*_impl->pipelines[static_cast<size_t>(placing)]);
  if (_impl->pipelineSecondTexCoords)
    cb.bindVertexBuffer(1, *ctx.secondTexCoords, 0);
}

// Wireframe draws every material the same flat colour. The point of the view is
// to read topology, and a wireframe tinted by each surface's own colour buries
// the edges it exists to show.
void PhSurfaceMaterial3dResource::bindParametersForMode(
    PhGpuCommandBuffer &cb, const PhMaterialRenderContext &ctx) {
  // Lines of a material that is not unlit itself: white, so the vertex colours
  // are the colour. The material's own parameters belong to a shader it is not
  // drawing with.
  if (ctx.topology == PhMesh3d::Topology::Lines &&
      ctx.shadingMode != PhShadingMode::Wireframe &&
      fragmentShaderName() != std::string_view("surface_unlit")) {
    bindTexture(cb, 0, nullptr);
    SurfaceUnlitBlock mb{};
    std::ranges::fill(mb.baseColor, 1.0f);
    PhByteArray data(reinterpret_cast<const uint8_t *>(&mb), sizeof(mb));
    cb.pushFragmentUniformData(0, data);
    return;
  }
  switch (ctx.shadingMode) {
  case PhShadingMode::Wireframe: {
    bindTexture(cb, 0, nullptr);
    SurfaceUnlitBlock mb{};
    mb.baseColor[0] = 0.72f;
    mb.baseColor[1] = 0.78f;
    mb.baseColor[2] = 0.85f;
    mb.baseColor[3] = 1.0f;
    PhByteArray data(reinterpret_cast<const uint8_t *>(&mb), sizeof(mb));
    cb.pushFragmentUniformData(0, data);
    return;
  }
  case PhShadingMode::Simple:
    if (simpleFragmentShaderName() != fragmentShaderName()) {
      bindSimpleParameters(cb, ctx);
      return;
    }
    break;
  case PhShadingMode::Full:
    break;
  }
  bindParameters(cb, ctx);
}

bool PhSurfaceMaterial3dResource::bind(PhGpuCommandBuffer &cb,
                                       const PhMaterialRenderContext &ctx) {
  beginDraw();
  // The start of the instanced block is one instance.
  const bool moves = movesVertices();
  const Placing placing = moves ? Placing::Instanced : Placing::One;
  if (!ensurePipeline(placing, ctx))
    return false;
  bindPipeline(cb, placing, ctx);
  pushTransform(cb, ctx);
  bindVertexParameters(cb, ctx);
  bindParametersForMode(cb, ctx);
  bindSceneLighting(cb, ctx);
  return true;
}

void PhSurfaceMaterial3dResource::bindNext(PhGpuCommandBuffer &cb,
                                           const PhMaterialRenderContext &ctx) {
  if (_impl->pipelineSecondTexCoords)
    cb.bindVertexBuffer(1, *ctx.secondTexCoords, 0);
  pushTransform(cb, ctx);
}

void PhSurfaceMaterial3dResource::pushTransform(
    PhGpuCommandBuffer &cb, const PhMaterialRenderContext &ctx) const {
  SurfaceTransformBlock tb{};
  std::memcpy(tb.mvp, (movesVertices() ? ctx.viewProjection : ctx.mvp).data(),
              sizeof(tb.mvp));
  std::memcpy(tb.model, ctx.modelMatrix.data(), sizeof(tb.model));
  PhByteArray tbData(reinterpret_cast<const uint8_t *>(&tb), sizeof(tb));
  cb.pushVertexUniformData(0, tbData);
}

void PhSurfaceMaterial3dResource::pushInstances(
    PhGpuCommandBuffer &cb, const PhMaterialRenderContext &ctx,
    std::span<const PhMatrix4f> modelMatrices) {
  SurfaceInstancedTransformBlock tb{};
  std::memcpy(tb.viewProjection, ctx.viewProjection.data(),
              sizeof(tb.viewProjection));
  for (size_t i = 0; i < modelMatrices.size(); ++i)
    std::memcpy(tb.models[i], modelMatrices[i].data(), sizeof(tb.models[i]));
  cb.pushVertexUniformData(
      0, PhByteArray(reinterpret_cast<const uint8_t *>(&tb), sizeof(tb)));
}

bool PhSurfaceMaterial3dResource::bindInstanced(
    PhGpuCommandBuffer &cb, const PhMaterialRenderContext &ctx,
    std::span<const PhMatrix4f> modelMatrices) {
  if (modelMatrices.empty() || modelMatrices.size() > MaxInstancesPerDraw)
    return false;
  beginDraw();
  if (!ensurePipeline(Placing::Instanced, ctx))
    return false;
  bindPipeline(cb, Placing::Instanced, ctx);
  pushInstances(cb, ctx, modelMatrices);
  bindVertexParameters(cb, ctx);
  bindParametersForMode(cb, ctx);
  bindSceneLighting(cb, ctx);
  return true;
}

void PhSurfaceMaterial3dResource::bindNextInstanced(
    PhGpuCommandBuffer &cb, const PhMaterialRenderContext &ctx,
    std::span<const PhMatrix4f> modelMatrices) {
  if (_impl->pipelineSecondTexCoords)
    cb.bindVertexBuffer(1, *ctx.secondTexCoords, 0);
  pushInstances(cb, ctx, modelMatrices);
}

bool PhSurfaceMaterial3dResource::bindPlaced(
    PhGpuCommandBuffer &cb, const PhMaterialRenderContext &ctx,
    const PhMeshPlacements &placements) {
  if (!placements)
    return false;
  beginDraw();
  // The others have no form that is placed.
  const std::string_view vertices = vertexShaderName();
  if ((vertices != "surface" && vertices != kObjectVertexShader &&
       !movesVertices() && !takesSecondTexCoords()) ||
      !ensurePipeline(Placing::Placed, ctx))
    return false;
  bindPipeline(cb, Placing::Placed, ctx);

  SurfacePlacedTransformBlock tb{};
  std::memcpy(tb.viewProjection, ctx.viewProjection.data(),
              sizeof(tb.viewProjection));
  tb.placing[0] = placements.order ? 1 : 0;
  // The one shader whose colours are what the display is to show.
  tb.placing[1] = shaderNameFor(ctx) == std::string_view("surface_unlit");
  PhByteArray tbData(reinterpret_cast<const uint8_t *>(&tb), sizeof(tb));
  cb.pushVertexUniformData(0, tbData);
  PhGpuBuffer *const buffers[] = {placements.buffer, placements.order
                                                         ? placements.order
                                                         : placements.buffer};
  cb.bindVertexStorageBuffers(0, buffers);

  bindVertexParameters(cb, ctx);
  bindParametersForMode(cb, ctx);
  bindSceneLighting(cb, ctx);
  return true;
}

void PhSurfaceMaterial3dResource::dropShader(const std::string &name) {
  PhVertexOffset::drop(name);
  const std::lock_guard render(PhGpuServer::renderMutex());
  auto &cache = surfacePipelineCache();
  if (std::erase_if(cache.pipelines, [&](const auto &entry) {
        return std::get<0>(entry.first) == name ||
               std::get<8>(entry.first) == name;
      }) > 0)
    ++cache.generation;
}

void PhSurfaceMaterial3dResource::bindSceneLighting(
    PhGpuCommandBuffer &cb, const PhMaterialRenderContext &ctx) {
  // What the shader actually in use declares, which in a substituted mode is
  // not what this material declares. Binding this material's slots into the
  // unlit wireframe shader would push past the ones it has.
  const char *shader = shaderNameFor(ctx);
  const bool substituted = shader != fragmentShaderName();
  const bool lit =
      substituted ? shader == std::string("surface_lit") : usesLighting();
  const bool bindsEnvironment = substituted ? false : usesEnvironment();

  PhFogUniform fog = ctx.fog ? *ctx.fog : PhFogUniform();
  // Fog dims what is added; its own light is there already, behind.
  if (additive())
    std::fill_n(fog.light, 3, 0.0f);
  cb.pushFragmentUniformData(
      lit ? 2 : 1,
      PhByteArray(reinterpret_cast<const uint8_t *>(&fog), sizeof(fog)));
  if (!lit)
    return;

  const PhEnvironmentRenderData *environment =
      ctx.lighting ? ctx.lighting->environment : nullptr;

  if (bindsEnvironment) {
    const uint32_t slot = environmentSamplerSlot();
    if (environment && environment->irradiance && environment->reflection &&
        environment->mapSampler) {
      cb.bindFragmentSampler(slot, *environment->irradiance,
                             *environment->mapSampler);
      cb.bindFragmentSampler(slot + 1, *environment->reflection,
                             *environment->mapSampler);
    } else {
      // Every declared sampler has to be bound whether or not the shader reads
      // it, so the white fallback stands in. The block's environment flag is
      // what actually keeps it out of the shading.
      bindTexture(cb, slot, nullptr);
      bindTexture(cb, slot + 1, nullptr);
    }
  }

  // The two atlases and the view's occlusion sit at the last slots the shader
  // in use declares: shadow, cookie, occlusion. A substituted shader declares
  // its own count, not this material's. Only the shaded variants declare them
  // at all -- an unlit surface never asks what reaches it.
  if (lit) {
    const uint32_t count = substituted ? kLitSamplers : fragmentSamplerCount();
    const PhFrameLighting *lighting = ctx.lighting;
    // All are declared and must be filled whether or not the frame has anything
    // to put in them; what the block says is what keeps an unwritten one out of
    // the shading.
    if (lighting && lighting->shadowAtlas && lighting->shadowSampler) {
      cb.bindFragmentSampler(count - 3u, *lighting->shadowAtlas,
                             *lighting->shadowSampler);
    } else {
      bindTexture(cb, count - 3u, nullptr);
    }
    if (lighting && lighting->cookieAtlas && lighting->cookieSampler) {
      cb.bindFragmentSampler(count - 2u, *lighting->cookieAtlas,
                             *lighting->cookieSampler);
    } else {
      bindTexture(cb, count - 2u, nullptr);
    }
    if (const auto *occlusion = lighting ? lighting->occlusion : nullptr;
        occlusion && occlusion->texture && occlusion->sampler) {
      cb.bindFragmentSampler(count - 1u, *occlusion->texture,
                             *occlusion->sampler);
    } else {
      bindTexture(cb, count - 1u, nullptr);
    }
  }

  PhGpuBuffer *const lights[] = {ctx.lighting && ctx.lighting->lightBuffer
                                     ? ctx.lighting->lightBuffer
                                     : PhLightBuffer::none()};
  cb.bindFragmentStorageBuffers(0, lights);

  PhLightUniformBlock lb{};
  phPackLighting(ctx.lighting, lb);
  // An environment that has not finished convolving yet must not be read.
  if (!environment || !environment->irradiance || !environment->reflection)
    lb.environment[3] = 0.0f;
  PhByteArray lbData(reinterpret_cast<const uint8_t *>(&lb), sizeof(lb));
  cb.pushFragmentUniformData(1, lbData);
}

PH_REGISTRATION {
  PhType<PhSurfaceMaterial3dResource>("SurfaceMaterial3dResource")
      .module("Resource")
      .base<PhMaterial3dResource>()
      .property("doubleSided", &PhSurfaceMaterial3dResource::doubleSided,
                &PhSurfaceMaterial3dResource::setDoubleSided)
      .meta(PhMeta::Description,
            "Seen from behind too, and lit there by the light that falls on "
            "that side.")
      .property("transparent", &PhSurfaceMaterial3dResource::transparent,
                &PhSurfaceMaterial3dResource::setTransparent)
      .property("additive", &PhSurfaceMaterial3dResource::additive,
                &PhSurfaceMaterial3dResource::setAdditive)
      .meta(PhMeta::Description,
            "Adds its light to what is behind, by its opacity: a glow, a "
            "hologram, a beam. Black adds nothing. Drawn after everything "
            "opaque, as a transparent one is.")
      .property("alphaCutoff", &PhSurfaceMaterial3dResource::alphaCutoff,
                &PhSurfaceMaterial3dResource::setAlphaCutoff)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Max, 1.0)
      .meta(PhMeta::Description,
            "Below this opacity nothing is drawn: a cutout, drawn opaque and "
            "writing depth. 0 cuts nothing.")
      .property("translucentShadow",
                &PhSurfaceMaterial3dResource::translucentShadow,
                &PhSurfaceMaterial3dResource::setTranslucentShadow)
      .meta(PhMeta::Description,
            "When it is transparent or lets light through, its shadow is only "
            "as dark as it is opaque. Off, it is that of something solid.");
}
