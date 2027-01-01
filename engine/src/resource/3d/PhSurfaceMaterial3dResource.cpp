#include "resource/3d/PhSurfaceMaterial3dResource.hpp"

#include "PhEngine.hpp"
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
#include <compare>
#include <cstddef>
#include <cstring>
#include <map>
#include <mutex>
#include <string>
#include <string_view>

// What draws every surface in PhShadingMode::Solid.
constexpr const char *kSolidShader = "surface_solid";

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

// What of a pipeline a draw says, beside the shaders. The shading mode is
// folded in as the shader's name plus the fill mode, which is all of it that
// reaches the pipeline.
struct SurfacePipelineState {
  PhGpuCullMode culls = PhGpuCullMode::None;
  bool isTransparent = false;
  // How it is laid over what is behind (PhSurfaceMaterial3dResource::Laying).
  int laying = 0;
  bool replaces = false; // transparent, but it blends nothing
  bool writesDepth = true;
  bool isNearest = false; // only what wrote the depth that is there is drawn
  bool wireframe = false;
  bool secondTexCoords = false;
  PhMesh3d::Topology topology = PhMesh3d::Topology::Triangles;
  PhGpuSampleCount sampleCount = PhGpuSampleCount::Count1;
  PhMeshVertexLayout vertexLayout = PhMeshVertexLayout::Full;

  auto operator<=>(const SurfacePipelineState &) const = default;
};

struct SurfacePipelineKey {
  std::string fragment;
  std::string vertex;
  int placing = 0;
  SurfacePipelineState state;

  auto operator<=>(const SurfacePipelineKey &) const = default;
};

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

int samplesOf(PhGpuSampleCount count) {
  switch (count) {
  case PhGpuSampleCount::Count1:
    return 1;
  case PhGpuSampleCount::Count2:
    return 2;
  case PhGpuSampleCount::Count4:
    return 4;
  case PhGpuSampleCount::Count8:
    return 8;
  }
  return 1;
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
  const PhTextureResource *fallbackTex = nullptr;

  // Set on the engine's thread, read by a draw on a scene's.
  std::atomic<bool> doubleSided{true};
  std::atomic<bool> transparent{false};
  std::atomic<bool> additive{false};
  std::atomic<float> alphaCutoff{0.0f};
  std::atomic<bool> smoothCutout{false};
  std::atomic<bool> translucentShadow{false};
  std::atomic<BlendMode> blendMode{BlendMode::Normal};
  std::atomic<bool> opacityAffectsSpecular{true};
  std::atomic<TransparentFaces> transparentFaces{TransparentFaces::All};
  // Non-owning views into the process-wide cache, which owns them and drops
  // them at device teardown. A material must not extend their lifetime past
  // the GPU device, so these are raw and refreshed by ensurePipeline(). With
  // what they were built for. A draw's alone: draws are made one at a time,
  // under the GPU lock.
  struct Made {
    std::array<PhGpuPipeline *, 3> pipelines{}; // [Placing]
    std::string shader;
    SurfacePipelineState state;
    uint64_t generation = 0;
  };
  // By the turn: for a whole draw, for the first and for the second.
  std::array<Made, 3> made;
  Made &madeFor(const PhMaterialRenderContext &ctx) {
    return made[static_cast<size_t>(std::clamp(ctx.turn + 1, 0, 2))];
  }
  const PhGpuPipeline *bound = nullptr; // by the last draw, to compare with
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

// Must match surface_solid.frag.hlsl.
struct SurfaceSolidBlock {
  float color[4];
  float ambient[4]; // w = PhMaterialRenderContext::facing
  float lights[2][4];
};
static_assert(sizeof(SurfaceSolidBlock) == 64,
              "SurfaceSolidBlock must be 64 bytes");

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

bool PhSurfaceMaterial3dResource::smoothCutout() const {
  return _impl->smoothCutout;
}
void PhSurfaceMaterial3dResource::setSmoothCutout(bool v) {
  if (_impl->smoothCutout == v)
    return;
  _impl->smoothCutout = v;
  notifyPropertyChanged("smoothCutout");
}

PhSurfaceMaterial3dResource::BlendMode
PhSurfaceMaterial3dResource::blendMode() const {
  return _impl->blendMode;
}
void PhSurfaceMaterial3dResource::setBlendMode(BlendMode mode) {
  if (_impl->blendMode == mode)
    return;
  _impl->blendMode = mode;
  notifyPropertyChanged("blendMode");
}

bool PhSurfaceMaterial3dResource::opacityAffectsSpecular() const {
  return _impl->opacityAffectsSpecular;
}
void PhSurfaceMaterial3dResource::setOpacityAffectsSpecular(bool v) {
  if (_impl->opacityAffectsSpecular == v)
    return;
  _impl->opacityAffectsSpecular = v;
  notifyPropertyChanged("opacityAffectsSpecular");
}

PhSurfaceMaterial3dResource::TransparentFaces
PhSurfaceMaterial3dResource::transparentFaces() const {
  return _impl->transparentFaces;
}
void PhSurfaceMaterial3dResource::setTransparentFaces(TransparentFaces faces) {
  if (_impl->transparentFaces == faces)
    return;
  _impl->transparentFaces = faces;
  notifyPropertyChanged("transparentFaces");
}

void PhSurfaceMaterial3dResource::takeSurface(
    const PhSurfaceMaterial3dResource &other) {
  setDoubleSided(other.doubleSided());
  setTransparent(other.transparent());
  setAdditive(other.additive());
  setBlendMode(other.blendMode());
  setOpacityAffectsSpecular(other.opacityAffectsSpecular());
  setTransparentFaces(other.transparentFaces());
  setAlphaCutoff(other.alphaCutoff());
  setSmoothCutout(other.smoothCutout());
  setTranslucentShadow(other.translucentShadow());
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
  case PhShadingMode::Solid:
    if (!findsItsShape())
      return kSolidShader;
    break;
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
  out.isWhole = !transparent() && coversWhatIsBehind();
  out.isOneSided = !doubleSided();
  return out;
}

int PhSurfaceMaterial3dResource::turns(
    const PhMaterialRenderContext &ctx) const {
  // Edges are drawn to be seen, all of them, as is what is seen through in
  // grey; and what blends nothing covers its own far side already.
  if (!isTransparent() || replacesWhatIsBehind() ||
      ctx.shadingMode == PhShadingMode::Wireframe ||
      ctx.shadingMode == PhShadingMode::Solid ||
      ctx.topology != PhMesh3d::Topology::Triangles)
    return 1;
  switch (transparentFaces()) {
  case TransparentFaces::All:
    break;
  case TransparentFaces::Nearest:
    return 2;
  case TransparentFaces::BackThenFront:
    // Laid out flat, no part lies over another.
    return doubleSided() && !(ctx.lighting && ctx.lighting->isLaidOut) ? 2 : 1;
  }
  return 1;
}

PhSurfaceMaterial3dResource::Step
PhSurfaceMaterial3dResource::stepOf(const PhMaterialRenderContext &ctx) const {
  if (ctx.turn < 0 || turns(ctx) < 2)
    return Step::Whole;
  if (transparentFaces() == TransparentFaces::Nearest)
    return ctx.turn == 0 ? Step::Depth : Step::Nearest;
  return ctx.turn == 0 ? Step::Back : Step::Front;
}

PhSurfaceMaterial3dResource::Laying PhSurfaceMaterial3dResource::layingOf(
    const PhMaterialRenderContext &ctx) const {
  if (ctx.shadingMode == PhShadingMode::Wireframe)
    return Laying::Over;
  // What is not to blend hides what is behind, however opaque it is: that says
  // no more than what a cutout leaves out. One that has what is behind in its
  // own colour is the same, but where another shader stands in for its own.
  const bool isOwn =
      shaderNameFor(ctx) == std::string_view(fragmentShaderName());
  if (!isTransparent() || (isOwn && replacesWhatIsBehind() &&
                           !PhSurfaceMaterial3dResource::isTransparent()))
    return Laying::Whole;
  if (shaderNameFor(ctx) == kSolidShader)
    return Laying::Over;
  if (stepOf(ctx) == Step::Depth)
    return Laying::Depth;
  // Those that stand in for its own shader do.
  const bool blended = endsBlended() || !isOwn;
  if (blended && blendMode() == BlendMode::Multiply)
    return Laying::Multiply;
  if (blended && blendMode() == BlendMode::Screen)
    return Laying::Screen;
  if (additive())
    return Laying::Added;
  return blended && !opacityAffectsSpecular() ? Laying::Mirrors : Laying::Over;
}

bool PhSurfaceMaterial3dResource::ensurePipeline(
    Placing placing, const PhMaterialRenderContext &ctx) {
  // The cached pointer is only good for the mode, topology and sample count it
  // was built for; a viewport that switches modes rebuilds -- as does a
  // material seen by an MSAA camera and a single-sampled view in turn -- and
  // the process-wide cache means the previous one is still there to switch
  // back to.
  const char *shader = shaderNameFor(ctx);
  const bool takesSecond = takesSecondTexCoords();
  const Step step = stepOf(ctx);

  SurfacePipelineState state;
  // Laid out flat, a part may lie either way round.
  const bool doubleSided =
      _impl->doubleSided || (ctx.lighting && ctx.lighting->isLaidOut);
  const bool ofOneSide = step == Step::Back || step == Step::Front;
  // A mirroring model turns its faces over, and so which side is culled.
  if (!doubleSided || ofOneSide)
    state.culls = ctx.mirrored != (cullsFrontFaces() != (step == Step::Back))
                      ? PhGpuCullMode::Front
                      : PhGpuCullMode::Back;
  // A material drawn as another's pass (an outline) is as transparent as it.
  state.isTransparent = isTransparent();
  if (state.isTransparent)
    state.laying = static_cast<int>(layingOf(ctx));
  // Only its own shader has what is behind.
  state.replaces = state.isTransparent && coversWhatIsBehind() &&
                   shader == std::string_view(fragmentShaderName()) &&
                   replacesWhatIsBehind();
  // Transparent surfaces test depth (so they hide behind opaque geometry) but
  // do not write it, so overlapping alpha layers all composite instead of one
  // occluding the rest. A glow has nothing of its own to hide.
  state.writesDepth = !state.isTransparent || state.replaces ||
                      step == Step::Depth ||
                      (coversWhatIsBehind() && writesDepthWhenTransparent());
  state.isNearest = step == Step::Nearest;
  state.wireframe = ctx.shadingMode == PhShadingMode::Wireframe;
  if (state.wireframe)
    state.writesDepth = false;
  state.secondTexCoords =
      ctx.secondTexCoords &&
      (takesSecond || (readsSecondTexCoords() && shader != kSolidShader &&
                       shader != std::string_view("surface_unlit")));
  state.topology = ctx.topology;
  state.sampleCount = ctx.sampleCount;
  state.vertexLayout = ctx.vertexLayout;

  Impl::Made &made = _impl->madeFor(ctx);
  const bool sameState = made.generation == surfacePipelineCache().generation &&
                         made.shader == shader && made.state == state;
  PhGpuPipeline *&activePipeline = made.pipelines[static_cast<size_t>(placing)];
  if (sameState && activePipeline && activePipeline->isValid())
    return true;
  if (!sameState)
    made.pipelines.fill(nullptr);
  made.shader = shader;
  made.generation = surfacePipelineCache().generation;
  made.state = state;

  auto *gs = PhEngine::instance().findSubsystem<PhGpuServer>();
  if (!gs || !gs->device())
    return false;
  auto *device = gs->device();

  auto &cache = surfacePipelineCache();
  ensureTeardownRegistered(*gs);
  _impl->fallbackTex = whiteTexture().get();

  const SurfacePipelineKey key{shader, vertexShaderName(),
                               static_cast<int>(placing), state};
  auto &entry = cache.pipelines[key];
  if (!entry.pipeline || !entry.pipeline->isValid()) {
    constexpr const char *kPlacings[] = {"", "_instanced", "_placed"};
    const bool secondTexCoords = state.secondTexCoords;
    const std::string form = secondTexCoords && !takesSecond ? "_uv2" : "";
    const std::string vertPath = shaderPath(
        key.vertex + form + kPlacings[static_cast<size_t>(placing)], "vert");
    const std::string fragPath = shaderPath(key.fragment + form, "frag");

    auto gpuShader = device->newShader();
    if (!gpuShader->loadVertexBytecodeFromFile(vertPath) ||
        !gpuShader->loadFragmentBytecodeFromFile(fragPath))
      return false;
    // The substitute shader declares its own slots, not this material's.
    const bool substituted = key.fragment != fragmentShaderName();
    const bool lit =
        substituted ? key.fragment == "surface_lit" : usesLighting();
    const bool solid = key.fragment == kSolidShader;
    const uint32_t samplers = !substituted ? fragmentSamplerCount()
                              : solid      ? 0u
                              : lit        ? kLitSamplers
                                           : 1u;
    gpuShader->setVertexUniformBufferCount(vertexUniformBufferCount());
    gpuShader->setVertexSamplerCount(vertexSamplerCount());
    const uint32_t ownVertices = vertexStorageBufferCount();
    gpuShader->setVertexStorageBufferCount(
        placing == Placing::Placed ? 3 : ownVertices);
    gpuShader->setFragmentSamplerCount(samplers);
    gpuShader->setFragmentStorageBufferCount(lit ? 1 : 0);
    // 0: per-draw material parameters, 1: per-frame scene lighting where it is
    // lit, then the fog.
    const bool fogged = substituted ? !solid : usesFog();
    gpuShader->setFragmentUniformBufferCount(1 + (lit ? 1 : 0) +
                                             (fogged ? 1 : 0));
    if (!gpuShader->create() || !gpuShader->isValid())
      return false;

    auto pipeline = device->newPipeline();
    PhGpuGraphicsPipelineDesc desc;
    desc.shader = gpuShader.get();
    desc.topology = ownVertices > 0 ? PhGpuPrimitiveTopology::TriangleStrip
                    : state.topology == PhMesh3d::Topology::Lines
                        ? PhGpuPrimitiveTopology::LineList
                        : PhGpuPrimitiveTopology::TriangleList;

    if (ownVertices == 0)
      phTakeMeshVertices(desc, state.vertexLayout);
    if (secondTexCoords || takesSecond)
      phTakeSecondTexCoords(desc, secondTexCoords);

    // Lit surfaces render into the scene's HDR target; tone mapping happens
    // later, in the post-process chain.
    desc.colorAttachmentFormats.push_back(PhPostProcessChain::HdrFormat);
    desc.sampleCount = state.sampleCount;
    desc.fillMode = state.wireframe ? PhGpuFillMode::Line : PhGpuFillMode::Fill;
    desc.cullMode = state.culls;
    desc.depthTestEnable = true;
    desc.depthWriteEnable = state.writesDepth;
    if (state.isNearest)
      desc.depthCompareOp = PhGpuCompareOp::LessOrEqual;
    if (state.wireframe) {
      desc.blendEnable = true;
      desc.srcColorBlendFactor = PhGpuBlendFactor::SrcAlpha;
      desc.dstColorBlendFactor = PhGpuBlendFactor::OneMinusSrcAlpha;
      desc.srcAlphaBlendFactor = PhGpuBlendFactor::One;
      desc.dstAlphaBlendFactor = PhGpuBlendFactor::OneMinusSrcAlpha;
    } else if (state.isTransparent && !state.replaces) {
      desc.blendEnable = true;
      // What only changes the light behind covers nothing: that keeps its
      // coverage.
      desc.srcAlphaBlendFactor = PhGpuBlendFactor::Zero;
      desc.dstAlphaBlendFactor = PhGpuBlendFactor::One;
      switch (static_cast<Laying>(state.laying)) {
      case Laying::Depth:
        desc.colorWriteMask = PhGpuColorComponent::None;
        break;
      case Laying::Multiply:
        desc.srcColorBlendFactor = PhGpuBlendFactor::DstColor;
        desc.dstColorBlendFactor = PhGpuBlendFactor::OneMinusSrcAlpha;
        break;
      case Laying::Screen:
        desc.srcColorBlendFactor = PhGpuBlendFactor::One;
        desc.dstColorBlendFactor = PhGpuBlendFactor::OneMinusSrcColor;
        break;
      case Laying::Added:
        desc.srcColorBlendFactor = PhGpuBlendFactor::SrcAlpha;
        desc.dstColorBlendFactor = PhGpuBlendFactor::One;
        break;
      case Laying::Over:
      case Laying::Whole:
      case Laying::Mirrors:
        desc.srcColorBlendFactor =
            static_cast<Laying>(state.laying) == Laying::Mirrors
                ? PhGpuBlendFactor::One
                : PhGpuBlendFactor::SrcAlpha;
        desc.dstColorBlendFactor = PhGpuBlendFactor::OneMinusSrcAlpha;
        desc.srcAlphaBlendFactor = PhGpuBlendFactor::One;
        desc.dstAlphaBlendFactor = PhGpuBlendFactor::OneMinusSrcAlpha;
        break;
      }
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
bool PhSurfaceMaterial3dResource::bindPipeline(
    PhGpuCommandBuffer &cb, Placing placing,
    const PhMaterialRenderContext &ctx) {
  const Impl::Made &made = _impl->madeFor(ctx);
  PhGpuPipeline &pipeline = *made.pipelines[static_cast<size_t>(placing)];
  if (made.state.secondTexCoords)
    cb.bindVertexBuffer(1, *ctx.secondTexCoords, 0);
  _impl->bound = &pipeline;
  // The fog goes by these as well (bindSceneLighting).
  if (const auto *after = ctx.after; after &&
                                     after->_impl->bound == &pipeline &&
                                     after->layingOf(ctx) == layingOf(ctx) &&
                                     after->smoothCutout() == smoothCutout())
    return false;
  cb.bindGraphicsPipeline(pipeline);
  return true;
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
    cb.pushFragmentUniformData(0, bytesOf(mb));
    return;
  }
  switch (ctx.shadingMode) {
  case PhShadingMode::Wireframe: {
    bindTexture(cb, 0, nullptr);
    SurfaceUnlitBlock mb{};
    mb.baseColor[0] = 0.72f;
    mb.baseColor[1] = 0.78f;
    mb.baseColor[2] = 0.85f;
    // Where many are one before the other it is brighter than where there is
    // one.
    mb.baseColor[3] = 0.18f;
    cb.pushFragmentUniformData(0, bytesOf(mb));
    return;
  }
  case PhShadingMode::Solid: {
    if (shaderNameFor(ctx) != kSolidShader)
      break;
    SurfaceSolidBlock mb{};
    std::fill_n(mb.color, 3, 0.3f);
    // What is in a glass case is to be seen.
    mb.color[3] = isTransparent() ? 0.3f : 1.0f;
    mb.ambient[3] = ctx.facing();
    if (ctx.lighting) {
      const PhColor &ambient = ctx.lighting->ambient;
      mb.ambient[0] = ambient.r;
      mb.ambient[1] = ambient.g;
      mb.ambient[2] = ambient.b;
      const auto &lights = ctx.lighting->lights;
      for (size_t i = 0; i < std::min(lights.size(), std::size(mb.lights));
           ++i) {
        mb.lights[i][0] = lights[i].direction.x();
        mb.lights[i][1] = lights[i].direction.y();
        mb.lights[i][2] = lights[i].direction.z();
        mb.lights[i][3] = lights[i].intensity;
      }
    }
    cb.pushFragmentUniformData(0, bytesOf(mb));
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
  const bool isNew = bindPipeline(cb, placing, ctx);
  pushTransform(cb, ctx);
  bindVertexParameters(cb, ctx);
  bindParametersForMode(cb, ctx);
  if (isNew)
    bindSceneLighting(cb, ctx);
  return true;
}

void PhSurfaceMaterial3dResource::bindNext(PhGpuCommandBuffer &cb,
                                           const PhMaterialRenderContext &ctx) {
  if (_impl->madeFor(ctx).state.secondTexCoords)
    cb.bindVertexBuffer(1, *ctx.secondTexCoords, 0);
  pushTransform(cb, ctx);
}

void PhSurfaceMaterial3dResource::pushTransform(
    PhGpuCommandBuffer &cb, const PhMaterialRenderContext &ctx) const {
  SurfaceTransformBlock tb{};
  std::memcpy(tb.mvp, (movesVertices() ? ctx.viewProjection : ctx.mvp).data(),
              sizeof(tb.mvp));
  std::memcpy(tb.model, ctx.modelMatrix.data(), sizeof(tb.model));
  cb.pushVertexUniformData(0, bytesOf(tb));
}

void PhSurfaceMaterial3dResource::pushInstances(
    PhGpuCommandBuffer &cb, const PhMaterialRenderContext &ctx,
    std::span<const PhMatrix4f> modelMatrices) {
  SurfaceInstancedTransformBlock tb{};
  std::memcpy(tb.viewProjection, ctx.viewProjection.data(),
              sizeof(tb.viewProjection));
  for (size_t i = 0; i < modelMatrices.size(); ++i)
    std::memcpy(tb.models[i], modelMatrices[i].data(), sizeof(tb.models[i]));
  cb.pushVertexUniformData(0, bytesOf(tb));
}

bool PhSurfaceMaterial3dResource::bindInstanced(
    PhGpuCommandBuffer &cb, const PhMaterialRenderContext &ctx,
    std::span<const PhMatrix4f> modelMatrices) {
  if (modelMatrices.empty() || modelMatrices.size() > MaxInstancesPerDraw)
    return false;
  beginDraw();
  if (!ensurePipeline(Placing::Instanced, ctx))
    return false;
  const bool isNew = bindPipeline(cb, Placing::Instanced, ctx);
  pushInstances(cb, ctx, modelMatrices);
  bindVertexParameters(cb, ctx);
  bindParametersForMode(cb, ctx);
  if (isNew)
    bindSceneLighting(cb, ctx);
  return true;
}

void PhSurfaceMaterial3dResource::bindNextInstanced(
    PhGpuCommandBuffer &cb, const PhMaterialRenderContext &ctx,
    std::span<const PhMatrix4f> modelMatrices) {
  if (_impl->madeFor(ctx).state.secondTexCoords)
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
  tb.placing[2] = placements.joints;
  tb.placing[3] = placements.jointsAt;
  cb.pushVertexUniformData(0, bytesOf(tb));
  PhGpuBuffer *const buffers[] = {placements.buffer,
                                  placements.order ? placements.order
                                                   : placements.buffer,
                                  placements.boundPoses()};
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
        return entry.first.fragment == name || entry.first.vertex == name;
      }) > 0)
    ++cache.generation;
}

void PhSurfaceMaterial3dResource::bindSceneLighting(
    PhGpuCommandBuffer &cb, const PhMaterialRenderContext &ctx) {
  // What the shader actually in use declares, which in a substituted mode is
  // not what this material declares. Binding this material's slots into the
  // unlit wireframe shader would push past the ones it has.
  const char *shader = shaderNameFor(ctx);
  if (shader == kSolidShader)
    return;
  const bool substituted = shader != fragmentShaderName();
  const bool lit =
      substituted ? shader == std::string("surface_lit") : usesLighting();
  const bool bindsEnvironment = substituted ? false : usesEnvironment();

  PhFogUniform fog = ctx.fog ? *ctx.fog : PhFogUniform();
  const Laying laying = layingOf(ctx);
  // Fog dims what is added; its own light is there already, behind. What
  // multiplies that leaves it as it is, the more there is before it.
  if (laying == Laying::Added || laying == Laying::Screen)
    std::fill_n(fog.light, 3, 0.0f);
  else if (laying == Laying::Multiply)
    std::fill_n(fog.light, 3, 1.0f);
  fog.ahead[3] = laying == Laying::Added
                     ? 0.0f
                     : static_cast<float>(static_cast<int>(laying));
  fog.shape[3] =
      smoothCutout() ? static_cast<float>(samplesOf(ctx.sampleCount)) : 0.0f;
  cb.pushFragmentUniformData(lit ? 2 : 1, bytesOf(fog));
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
  cb.pushFragmentUniformData(1, bytesOf(lb));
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
      .property("smoothCutout", &PhSurfaceMaterial3dResource::smoothCutout,
                &PhSurfaceMaterial3dResource::setSmoothCutout)
      .meta(PhMeta::Description,
            "The edges the alpha cutoff leaves are as smooth as those of a "
            "mesh, in a view with multisampling. Without that it changes "
            "nothing.")
      .beginEnum<PhSurfaceMaterial3dResource::BlendMode>("SurfaceBlendMode")
      .value("Normal", PhSurfaceMaterial3dResource::BlendMode::Normal)
      .value("Multiply", PhSurfaceMaterial3dResource::BlendMode::Multiply)
      .value("Screen", PhSurfaceMaterial3dResource::BlendMode::Screen)
      .endEnum()
      .property("blendMode", &PhSurfaceMaterial3dResource::blendMode,
                &PhSurfaceMaterial3dResource::setBlendMode)
      .meta(PhMeta::Description,
            "How it comes together with what is behind. Normal: as transparent "
            "and additive say. Multiply: white leaves it as it is and black "
            "makes it black, as tinted film does. Screen: black leaves it and "
            "white makes it white, which dims what is brighter than white. "
            "Drawn after everything opaque.")
      .property("opacityAffectsSpecular",
                &PhSurfaceMaterial3dResource::opacityAffectsSpecular,
                &PhSurfaceMaterial3dResource::setOpacityAffectsSpecular)
      .meta(PhMeta::Description,
            "Of one that is transparent, what it mirrors fades with its "
            "opacity, as OpenPBR has it. Off, highlights and reflections stay "
            "whole, as on glass.")
      .beginEnum<PhSurfaceMaterial3dResource::TransparentFaces>(
          "SurfaceTransparentFaces")
      .value("All", PhSurfaceMaterial3dResource::TransparentFaces::All)
      .value("Nearest", PhSurfaceMaterial3dResource::TransparentFaces::Nearest)
      .value("BackThenFront",
             PhSurfaceMaterial3dResource::TransparentFaces::BackThenFront)
      .endEnum()
      .property("transparentFaces",
                &PhSurfaceMaterial3dResource::transparentFaces,
                &PhSurfaceMaterial3dResource::setTransparentFaces)
      .meta(PhMeta::Description,
            "What shows where one that is transparent lies over itself. All: "
            "every layer, in the order of the mesh, which may be wrong. "
            "Nearest: only the one in front, as for a thing that fades out. "
            "BackThenFront: its far side and then its near one, right for what "
            "is round. Both of these draw it twice; of copies and particles "
            "they take all together for one thing.")
      .property("translucentShadow",
                &PhSurfaceMaterial3dResource::translucentShadow,
                &PhSurfaceMaterial3dResource::setTranslucentShadow)
      .meta(PhMeta::Description,
            "When it is transparent or lets light through, its shadow is only "
            "as dark as it is opaque. Off, it is that of something solid.");
}
