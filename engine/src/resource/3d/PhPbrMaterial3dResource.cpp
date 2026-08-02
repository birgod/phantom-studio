#include "PhPbrMaterial3dResource.hpp"
#include "PhByteArray.hpp"
#include "PhEngine.hpp"
#include "PhGpuCommandBuffer.hpp"
#include "PhGpuDevice.hpp"
#include "PhGpuPipeline.hpp"
#include "PhGpuSampler.hpp"
#include "PhGpuServer.hpp"
#include "PhGpuShader.hpp"
#include "PhGpuTexture.hpp"
#include "PhImage.hpp"
#include "PhImageTextureResource.hpp"
#include "PhMesh3dResource.hpp"
#include "PhReflection.hpp"
#include "PhResourceRef.hpp"
#include "PhTextureResource.hpp"
#include <cstring>
#include <map>
#include <string>
#include <tuple>
#include <utility>

// GPU fragment uniform block — must match pbr.frag MaterialBlock (std140, 144
// bytes)
struct PbrMaterialBlock {
  float baseColor[4]; // vec4
  float pbrParams[4]; // vec4: x=metallic, y=roughness, z=ao, w=emissiveStrength
  float cameraPos[4]; // vec4: xyz=pos, w=unused
  float lightDirIntensity[4]; // vec4: xyz=dir(normalized), w=intensity
  float lightColor[4];        // vec4: rgb=color, a=unused
  int32_t flags[4]; // ivec4: useAlbedo, useNormal, useMetallicRoughness, useAO
  float emissiveColor[4]; // vec4: rgb=emissive, a=unused
  int32_t flags2[4];      // ivec4: useEmissive, pad, pad, pad
  float uvScaleOffset[4]; // vec4: xy=scale, zw=offset
};
static_assert(sizeof(PbrMaterialBlock) == 144,
              "PbrMaterialBlock must be 144 bytes");

// GPU vertex uniform block — must match pbr.vert TransformBlock (128 bytes)
struct PbrTransformBlock {
  float mvp[16];   // mat4
  float model[16]; // mat4
};
static_assert(sizeof(PbrTransformBlock) == 128,
              "PbrTransformBlock must be 128 bytes");

struct PbrInstancedTransformBlock {
  float viewProjection[16];
  float models[PhPbrMaterial3dResource::MaxInstancesPerDraw][16];
};
static_assert(sizeof(PbrInstancedTransformBlock) == 2112,
              "PbrInstancedTransformBlock must stay below SDL's 4 KiB UBO "
              "section");

struct PhPbrMaterial3dResource::Impl {
  // Non-owning views into the process-wide PBR cache (which owns them and drops
  // them at device teardown). Materials must not extend their lifetime past the
  // GPU device, so these are raw, refreshed by ensurePipeline().
  PhGpuPipeline *pipeline = nullptr;
  PhGpuPipeline *instancedPipeline = nullptr;
  const PhTextureResource *fallbackTex = nullptr;

  PhColor baseColor = PhColor(1.0f, 1.0f, 1.0f, 1.0f);
  float metallic = 0.0f;
  float roughness = 0.5f;
  float ao = 1.0f;
  PhVector2f uvScale = PhVector2f::Ones();
  PhColor emissiveColor = PhColor(0.0f, 0.0f, 0.0f, 1.0f);
  float emissiveStrength = 0.0f;
  // Render both faces by default so existing content (and open meshes with no
  // fixed winding) is unaffected; a closed/thin mesh can opt into back-face
  // culling to avoid its far side showing through.
  bool doubleSided = true;
  bool transparent = false;

  PhResourceRef<PhTextureResource> albedoMap;
  PhResourceRef<PhTextureResource> normalMap;
  PhResourceRef<PhTextureResource> metallicRoughnessMap;
  PhResourceRef<PhTextureResource> aoMap;
  PhResourceRef<PhTextureResource> emissiveMap;
  bool active = false;
};

PhPbrMaterial3dResource::PhPbrMaterial3dResource()
    : _impl(std::make_unique<Impl>()) {}
PhPbrMaterial3dResource::~PhPbrMaterial3dResource() = default;

PhColor PhPbrMaterial3dResource::getBaseColor() const {
  return _impl->baseColor;
}
void PhPbrMaterial3dResource::setBaseColor(const PhColor &c) {
  if (_impl->baseColor == c)
    return;
  _impl->baseColor = c;
  notifyPropertyChanged("baseColor");
}
float PhPbrMaterial3dResource::getMetallic() const { return _impl->metallic; }
void PhPbrMaterial3dResource::setMetallic(float v) {
  if (_impl->metallic == v)
    return;
  _impl->metallic = v;
  notifyPropertyChanged("metallic");
}
float PhPbrMaterial3dResource::getRoughness() const { return _impl->roughness; }
void PhPbrMaterial3dResource::setRoughness(float v) {
  if (_impl->roughness == v)
    return;
  _impl->roughness = v;
  notifyPropertyChanged("roughness");
}
float PhPbrMaterial3dResource::getAO() const { return _impl->ao; }
void PhPbrMaterial3dResource::setAO(float v) {
  if (_impl->ao == v)
    return;
  _impl->ao = v;
  notifyPropertyChanged("ao");
}
PhVector2f PhPbrMaterial3dResource::getUvScale() const {
  return _impl->uvScale;
}
void PhPbrMaterial3dResource::setUvScale(const PhVector2f &scale) {
  if (_impl->uvScale == scale)
    return;
  _impl->uvScale = scale;
  notifyPropertyChanged("uvScale");
}
PhColor PhPbrMaterial3dResource::getEmissiveColor() const {
  return _impl->emissiveColor;
}
void PhPbrMaterial3dResource::setEmissiveColor(const PhColor &c) {
  if (_impl->emissiveColor == c)
    return;
  _impl->emissiveColor = c;
  notifyPropertyChanged("emissiveColor");
}
float PhPbrMaterial3dResource::getEmissiveStrength() const {
  return _impl->emissiveStrength;
}
void PhPbrMaterial3dResource::setEmissiveStrength(float v) {
  if (_impl->emissiveStrength == v)
    return;
  _impl->emissiveStrength = v;
  notifyPropertyChanged("emissiveStrength");
}

bool PhPbrMaterial3dResource::getDoubleSided() const {
  return _impl->doubleSided;
}
void PhPbrMaterial3dResource::setDoubleSided(bool v) {
  if (_impl->doubleSided == v)
    return;
  _impl->doubleSided = v;
  // Cull state selects a different cached pipeline variant; drop the view so
  // the next bind re-resolves it.
  _impl->pipeline = nullptr;
  _impl->instancedPipeline = nullptr;
  notifyPropertyChanged("doubleSided");
}

bool PhPbrMaterial3dResource::getTransparent() const {
  return _impl->transparent;
}
void PhPbrMaterial3dResource::setTransparent(bool v) {
  if (_impl->transparent == v)
    return;
  _impl->transparent = v;
  // Blend/depth state selects a different cached pipeline variant.
  _impl->pipeline = nullptr;
  _impl->instancedPipeline = nullptr;
  notifyPropertyChanged("transparent");
}

// Swap a texture slot. The slot holds the enable claim only while the material
// itself is active (onEnable/onDisable), so a freshly assigned texture goes
// online iff the material is currently online.
void PhPbrMaterial3dResource::setAlbedoMap(PhSharedRef<PhTextureResource> t) {
  if (_impl->albedoMap.shared() == t.shared())
    return;
  _impl->albedoMap.set(t.shared());
  _impl->albedoMap.setActive(_impl->active);
  notifyPropertyChanged("albedoMap");
}
void PhPbrMaterial3dResource::setNormalMap(PhSharedRef<PhTextureResource> t) {
  if (_impl->normalMap.shared() == t.shared())
    return;
  _impl->normalMap.set(t.shared());
  _impl->normalMap.setActive(_impl->active);
  notifyPropertyChanged("normalMap");
}
void PhPbrMaterial3dResource::setMetallicRoughnessMap(
    PhSharedRef<PhTextureResource> t) {
  if (_impl->metallicRoughnessMap.shared() == t.shared())
    return;
  _impl->metallicRoughnessMap.set(t.shared());
  _impl->metallicRoughnessMap.setActive(_impl->active);
  notifyPropertyChanged("metallicRoughnessMap");
}
void PhPbrMaterial3dResource::setAOMap(PhSharedRef<PhTextureResource> t) {
  if (_impl->aoMap.shared() == t.shared())
    return;
  _impl->aoMap.set(t.shared());
  _impl->aoMap.setActive(_impl->active);
  notifyPropertyChanged("aoMap");
}
void PhPbrMaterial3dResource::setEmissiveMap(PhSharedRef<PhTextureResource> t) {
  if (_impl->emissiveMap.shared() == t.shared())
    return;
  _impl->emissiveMap.set(t.shared());
  _impl->emissiveMap.setActive(_impl->active);
  notifyPropertyChanged("emissiveMap");
}

PhSharedRef<PhTextureResource> PhPbrMaterial3dResource::getAlbedoMap() const {
  return _impl->albedoMap.shared();
}
PhSharedRef<PhTextureResource> PhPbrMaterial3dResource::getNormalMap() const {
  return _impl->normalMap.shared();
}
PhSharedRef<PhTextureResource>
PhPbrMaterial3dResource::getMetallicRoughnessMap() const {
  return _impl->metallicRoughnessMap.shared();
}
PhSharedRef<PhTextureResource> PhPbrMaterial3dResource::getAOMap() const {
  return _impl->aoMap.shared();
}
PhSharedRef<PhTextureResource> PhPbrMaterial3dResource::getEmissiveMap() const {
  return _impl->emissiveMap.shared();
}

namespace {

// The PBR pipeline is identical for every material of the same variant (only
// its uniforms/textures differ), so one pipeline is shared by all of them
// instead of built per material -- a scene of 52 textured cards then binds one
// pipeline object, not 52. Keyed by the only things that change the pipeline:
// back-face culling and MSAA. The white fallback texture is shared the same
// way.
struct PbrPipelineEntry {
  std::unique_ptr<PhGpuShader> shader;
  std::shared_ptr<PhGpuPipeline> pipeline;
};

struct PbrPipelineCache {
  // Key: (doubleSided, transparent, sampleCount, instanced).
  std::map<std::tuple<bool, bool, PhGpuSampleCount, bool>, PbrPipelineEntry>
      pipelines;
  std::shared_ptr<PhTextureResource> fallbackTex;
  // The server whose teardown this cache is hooked into; null once torn down.
  PhGpuServer *teardownServer = nullptr;
};

PbrPipelineCache &pbrPipelineCache() {
  static PbrPipelineCache cache;
  return cache;
}

// The cache outlives the GPU server, so its GPU objects must be dropped before
// the device they belong to is destroyed.
void ensurePbrTeardownRegistered(PhGpuServer &server) {
  auto &cache = pbrPipelineCache();
  if (cache.teardownServer == &server)
    return;
  cache.teardownServer = &server;
  server.addDeviceTeardownHandler([] {
    auto &cache = pbrPipelineCache();
    cache.pipelines.clear();
    cache.fallbackTex.reset();
    cache.teardownServer = nullptr;
  });
}

} // namespace

bool PhPbrMaterial3dResource::ensurePipeline(bool instanced) {
  PhGpuPipeline *&activePipeline =
      instanced ? _impl->instancedPipeline : _impl->pipeline;
  if (activePipeline && activePipeline->isValid())
    return true;

  auto *gs = PhEngine::getInstance().getSubsystem<PhGpuServer>();
  if (!gs || !gs->getDevice())
    return false;
  auto *device = gs->getDevice();

  auto &cache = pbrPipelineCache();
  ensurePbrTeardownRegistered(*gs);

  // Shared white fallback, bound wherever a map is absent.
  if (!cache.fallbackTex) {
    auto fallbackImg = std::make_shared<PhImage>(1, 1, PhImage::Format::RGBA8);
    uint8_t white[4] = {255, 255, 255, 255};
    std::memcpy(fallbackImg->data(), white, 4);
    auto fallbackTex = std::make_shared<PhImageTextureResource>();
    fallbackTex->setImage(fallbackImg);
    fallbackTex->prepareGpuResources();
    cache.fallbackTex = std::move(fallbackTex);
  }
  _impl->fallbackTex = cache.fallbackTex.get();

  const std::tuple<bool, bool, PhGpuSampleCount, bool> key{
      _impl->doubleSided, _impl->transparent, gs->getMsaaSampleCount(),
      instanced};
  auto &entry = cache.pipelines[key];
  if (!entry.pipeline || !entry.pipeline->isValid()) {
    const std::string vertPath = instanced
                                     ? "exe://shader/pbr_instanced.vert.spv"
                                     : "exe://shader/pbr.vert.spv";
    const std::string fragPath = "exe://shader/pbr.frag.spv";

    auto gpuShader = device->newShader();
    if (!gpuShader->loadVertexBytecodeFromFile(vertPath) ||
        !gpuShader->loadFragmentBytecodeFromFile(fragPath))
      return false;
    gpuShader->setVertexUniformBufferCount(1);
    gpuShader->setFragmentSamplerCount(5);
    gpuShader->setFragmentUniformBufferCount(1);
    if (!gpuShader->create() || !gpuShader->isValid())
      return false;

    auto pipeline = device->newPipeline();
    PhGpuGraphicsPipelineDesc desc;
    desc.shader = gpuShader.get();
    desc.topology = PhGpuPrimitiveTopology::TriangleList;

    PhGpuVertexBinding vb;
    vb.binding = 0;
    vb.stride = sizeof(PhMesh3dResource::Vertex);
    vb.inputRate = PhGpuVertexInputRate::Vertex;
    desc.vertexBindings.push_back(vb);

    auto addAttr = [&](uint32_t loc, PhGpuVertexFormat fmt, uint32_t off) {
      PhGpuVertexAttribute a;
      a.location = loc;
      a.binding = 0;
      a.format = fmt;
      a.offset = off;
      desc.vertexAttributes.push_back(a);
    };
    addAttr(0, PhGpuVertexFormat::Float3,
            offsetof(PhMesh3dResource::Vertex, position));
    addAttr(1, PhGpuVertexFormat::Float3,
            offsetof(PhMesh3dResource::Vertex, normal));
    addAttr(2, PhGpuVertexFormat::Float4,
            offsetof(PhMesh3dResource::Vertex, color));
    addAttr(3, PhGpuVertexFormat::Float2,
            offsetof(PhMesh3dResource::Vertex, texCoord));
    desc.colorAttachmentFormats.push_back(PhGpuTextureFormat::RGBA8);
    desc.sampleCount = std::get<2>(key);
    desc.cullMode = !std::get<0>(key); // cull back faces when single-sided
    desc.depthTestEnable = true;
    // Transparent surfaces test depth (hidden behind opaque geometry) but do
    // not write it, so overlapping alpha layers all composite instead of one
    // occluding the rest, and blend over what is already in the target.
    const bool transparent = std::get<1>(key);
    desc.depthWriteEnable = !transparent;
    if (transparent) {
      desc.blendEnable = true;
      desc.srcColorBlendFactor = PhGpuBlendFactor::SrcAlpha;
      desc.dstColorBlendFactor = PhGpuBlendFactor::OneMinusSrcAlpha;
      desc.colorBlendOp = PhGpuBlendOp::Add;
      desc.srcAlphaBlendFactor = PhGpuBlendFactor::One;
      desc.dstAlphaBlendFactor = PhGpuBlendFactor::OneMinusSrcAlpha;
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

namespace {

void bindTex(PhGpuCommandBuffer &cb, uint32_t slot,
             const std::shared_ptr<PhTextureResource> &tex,
             const PhTextureResource *fallback) {
  const PhTextureResource *t =
      (tex && tex->isGpuReady()) ? tex.get() : fallback;
  if (!t || !t->isGpuReady())
    return;
  auto *gt = t->getGpuTexture();
  auto *gs = t->getGpuSampler();
  if (gt && gs)
    cb.bindFragmentSampler(slot, *gt, *gs);
}

} // namespace

bool PhPbrMaterial3dResource::bind(PhGpuCommandBuffer &cb,
                                   const PhMaterialRenderContext &ctx) {
  if (!ensurePipeline(false))
    return false;
  cb.bindGraphicsPipeline(*_impl->pipeline);

  PbrTransformBlock tb{};
  std::memcpy(tb.mvp, ctx.mvp.data(), 64);
  std::memcpy(tb.model, ctx.modelMatrix.data(), 64);
  PhByteArray tbData(reinterpret_cast<const uint8_t *>(&tb), sizeof(tb));
  cb.pushVertexUniformData(0, tbData);

  bindParameters(cb, ctx);
  return true;
}

bool PhPbrMaterial3dResource::bindInstanced(
    PhGpuCommandBuffer &cb, const PhMaterialRenderContext &ctx,
    std::span<const PhMatrix4f> modelMatrices) {
  if (modelMatrices.empty() || modelMatrices.size() > MaxInstancesPerDraw ||
      !ensurePipeline(true))
    return false;
  cb.bindGraphicsPipeline(*_impl->instancedPipeline);

  PbrInstancedTransformBlock tb{};
  std::memcpy(tb.viewProjection, ctx.viewProjection.data(),
              sizeof(tb.viewProjection));
  for (size_t i = 0; i < modelMatrices.size(); ++i)
    std::memcpy(tb.models[i], modelMatrices[i].data(), sizeof(tb.models[i]));
  PhByteArray tbData(reinterpret_cast<const uint8_t *>(&tb), sizeof(tb));
  cb.pushVertexUniformData(0, tbData);

  bindParameters(cb, ctx);
  return true;
}

void PhPbrMaterial3dResource::bindParameters(
    PhGpuCommandBuffer &cb, const PhMaterialRenderContext &ctx) {

  auto &fb = _impl->fallbackTex;
  bindTex(cb, 0, _impl->albedoMap.shared(), fb);
  bindTex(cb, 1, _impl->normalMap.shared(), fb);
  bindTex(cb, 2, _impl->metallicRoughnessMap.shared(), fb);
  bindTex(cb, 3, _impl->aoMap.shared(), fb);
  bindTex(cb, 4, _impl->emissiveMap.shared(), fb);

  PbrMaterialBlock mb{};
  mb.baseColor[0] = _impl->baseColor.r;
  mb.baseColor[1] = _impl->baseColor.g;
  mb.baseColor[2] = _impl->baseColor.b;
  mb.baseColor[3] = _impl->baseColor.a;

  mb.pbrParams[0] = _impl->metallic;
  mb.pbrParams[1] = _impl->roughness;
  mb.pbrParams[2] = _impl->ao;
  mb.pbrParams[3] = _impl->emissiveStrength;

  mb.cameraPos[0] = ctx.cameraPosition.x();
  mb.cameraPos[1] = ctx.cameraPosition.y();
  mb.cameraPos[2] = ctx.cameraPosition.z();
  mb.cameraPos[3] = 0.0f;

  mb.lightDirIntensity[0] = ctx.lightDirection.x();
  mb.lightDirIntensity[1] = ctx.lightDirection.y();
  mb.lightDirIntensity[2] = ctx.lightDirection.z();
  mb.lightDirIntensity[3] = ctx.lightIntensity;

  mb.lightColor[0] = ctx.lightColor.r;
  mb.lightColor[1] = ctx.lightColor.g;
  mb.lightColor[2] = ctx.lightColor.b;
  mb.lightColor[3] = 1.0f;

  mb.flags[0] = 1; // always sample albedo slot; fallback white texture is bound
                   // when no map
  mb.flags[1] = _impl->normalMap ? 1 : 0;
  mb.flags[2] = _impl->metallicRoughnessMap ? 1 : 0;
  mb.flags[3] = _impl->aoMap ? 1 : 0;

  mb.emissiveColor[0] = _impl->emissiveColor.r;
  mb.emissiveColor[1] = _impl->emissiveColor.g;
  mb.emissiveColor[2] = _impl->emissiveColor.b;
  mb.emissiveColor[3] = 1.0f;

  mb.flags2[0] = _impl->emissiveMap ? 1 : 0;
  mb.flags2[1] = mb.flags2[2] = mb.flags2[3] = 0;
  mb.uvScaleOffset[0] = _impl->uvScale.x();
  mb.uvScaleOffset[1] = _impl->uvScale.y();
  mb.uvScaleOffset[2] = 0.0f;
  mb.uvScaleOffset[3] = 0.0f;

  PhByteArray mbData(reinterpret_cast<const uint8_t *>(&mb), sizeof(mb));
  cb.pushFragmentUniformData(0, mbData);
}

void PhPbrMaterial3dResource::bindSubmesh(PhGpuCommandBuffer &cb) {
  bindTex(cb, 0, _impl->albedoMap.shared(), _impl->fallbackTex);
}

void PhPbrMaterial3dResource::onEnable() {
  _impl->active = true;
  _impl->albedoMap.setActive(true);
  _impl->normalMap.setActive(true);
  _impl->metallicRoughnessMap.setActive(true);
  _impl->aoMap.setActive(true);
  _impl->emissiveMap.setActive(true);
}

void PhPbrMaterial3dResource::onDisable() {
  _impl->active = false;
  _impl->albedoMap.setActive(false);
  _impl->normalMap.setActive(false);
  _impl->metallicRoughnessMap.setActive(false);
  _impl->aoMap.setActive(false);
  _impl->emissiveMap.setActive(false);
}

PH_REGISTRATION {
  PhType<PhPbrMaterial3dResource>("PbrMaterial3dResource")
      .module("Resource")
      .constructor<>()
      .base_class<PhMaterial3dResource>()
      .property("baseColor", &PhPbrMaterial3dResource::getBaseColor,
                &PhPbrMaterial3dResource::setBaseColor)
      .property("metallic", &PhPbrMaterial3dResource::getMetallic,
                &PhPbrMaterial3dResource::setMetallic)
      .property("roughness", &PhPbrMaterial3dResource::getRoughness,
                &PhPbrMaterial3dResource::setRoughness)
      .property("ao", &PhPbrMaterial3dResource::getAO,
                &PhPbrMaterial3dResource::setAO)
      .property("uvScale", &PhPbrMaterial3dResource::getUvScale,
                &PhPbrMaterial3dResource::setUvScale)
      .property("emissiveColor", &PhPbrMaterial3dResource::getEmissiveColor,
                &PhPbrMaterial3dResource::setEmissiveColor)
      .property("emissiveStrength",
                &PhPbrMaterial3dResource::getEmissiveStrength,
                &PhPbrMaterial3dResource::setEmissiveStrength)
      .property("doubleSided", &PhPbrMaterial3dResource::getDoubleSided,
                &PhPbrMaterial3dResource::setDoubleSided)
      .property("transparent", &PhPbrMaterial3dResource::getTransparent,
                &PhPbrMaterial3dResource::setTransparent)
      .property("albedoMap", &PhPbrMaterial3dResource::getAlbedoMap,
                &PhPbrMaterial3dResource::setAlbedoMap)
      .property("normalMap", &PhPbrMaterial3dResource::getNormalMap,
                &PhPbrMaterial3dResource::setNormalMap)
      .property("metallicRoughnessMap",
                &PhPbrMaterial3dResource::getMetallicRoughnessMap,
                &PhPbrMaterial3dResource::setMetallicRoughnessMap)
      .property("aoMap", &PhPbrMaterial3dResource::getAOMap,
                &PhPbrMaterial3dResource::setAOMap)
      .property("emissiveMap", &PhPbrMaterial3dResource::getEmissiveMap,
                &PhPbrMaterial3dResource::setEmissiveMap);
}
