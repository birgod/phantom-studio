#include "PhPbrMaterial3d.hpp"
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
#include "PhImageTexture.hpp"
#include "PhMesh3d.hpp"
#include "PhReflection.hpp"
#include "PhResourceRef.hpp"
#include "PhTexture.hpp"
#include <cstring>
#include <string>

// GPU fragment uniform block — must match pbr.frag MaterialBlock (std140, 128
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
};
static_assert(sizeof(PbrMaterialBlock) == 128,
              "PbrMaterialBlock must be 128 bytes");

// GPU vertex uniform block — must match pbr.vert TransformBlock (128 bytes)
struct PbrTransformBlock {
  float mvp[16];   // mat4
  float model[16]; // mat4
};
static_assert(sizeof(PbrTransformBlock) == 128,
              "PbrTransformBlock must be 128 bytes");

struct PhPbrMaterial3d::Impl {
  std::unique_ptr<PhGpuShader> gpuShader;
  std::shared_ptr<PhGpuPipeline> pipeline;
  std::shared_ptr<PhTexture> fallbackTex;

  PhColor baseColor = PhColor(1.0f, 1.0f, 1.0f, 1.0f);
  float metallic = 0.0f;
  float roughness = 0.5f;
  float ao = 1.0f;
  PhColor emissiveColor = PhColor(0.0f, 0.0f, 0.0f, 1.0f);
  float emissiveStrength = 0.0f;

  PhResourceRef<PhTexture> albedoMap;
  PhResourceRef<PhTexture> normalMap;
  PhResourceRef<PhTexture> metallicRoughnessMap;
  PhResourceRef<PhTexture> aoMap;
  PhResourceRef<PhTexture> emissiveMap;
  bool active = false;
};

PhPbrMaterial3d::PhPbrMaterial3d() : _impl(std::make_unique<Impl>()) {}
PhPbrMaterial3d::~PhPbrMaterial3d() = default;

PhColor PhPbrMaterial3d::getBaseColor() const { return _impl->baseColor; }
void PhPbrMaterial3d::setBaseColor(const PhColor &c) {
  if (_impl->baseColor == c)
    return;
  _impl->baseColor = c;
  notifyPropertyChanged("baseColor");
}
float PhPbrMaterial3d::getMetallic() const { return _impl->metallic; }
void PhPbrMaterial3d::setMetallic(float v) {
  if (_impl->metallic == v)
    return;
  _impl->metallic = v;
  notifyPropertyChanged("metallic");
}
float PhPbrMaterial3d::getRoughness() const { return _impl->roughness; }
void PhPbrMaterial3d::setRoughness(float v) {
  if (_impl->roughness == v)
    return;
  _impl->roughness = v;
  notifyPropertyChanged("roughness");
}
float PhPbrMaterial3d::getAO() const { return _impl->ao; }
void PhPbrMaterial3d::setAO(float v) {
  if (_impl->ao == v)
    return;
  _impl->ao = v;
  notifyPropertyChanged("ao");
}
PhColor PhPbrMaterial3d::getEmissiveColor() const {
  return _impl->emissiveColor;
}
void PhPbrMaterial3d::setEmissiveColor(const PhColor &c) {
  if (_impl->emissiveColor == c)
    return;
  _impl->emissiveColor = c;
  notifyPropertyChanged("emissiveColor");
}
float PhPbrMaterial3d::getEmissiveStrength() const {
  return _impl->emissiveStrength;
}
void PhPbrMaterial3d::setEmissiveStrength(float v) {
  if (_impl->emissiveStrength == v)
    return;
  _impl->emissiveStrength = v;
  notifyPropertyChanged("emissiveStrength");
}

// Swap a texture slot. The slot holds the enable claim only while the material
// itself is active (onEnable/onDisable), so a freshly assigned texture goes
// online iff the material is currently online.
void PhPbrMaterial3d::setAlbedoMap(PhSharedRef<PhTexture> t) {
  if (_impl->albedoMap.shared() == t.shared())
    return;
  _impl->albedoMap.set(t.shared());
  _impl->albedoMap.setActive(_impl->active);
  notifyPropertyChanged("albedoMap");
}
void PhPbrMaterial3d::setNormalMap(PhSharedRef<PhTexture> t) {
  if (_impl->normalMap.shared() == t.shared())
    return;
  _impl->normalMap.set(t.shared());
  _impl->normalMap.setActive(_impl->active);
  notifyPropertyChanged("normalMap");
}
void PhPbrMaterial3d::setMetallicRoughnessMap(PhSharedRef<PhTexture> t) {
  if (_impl->metallicRoughnessMap.shared() == t.shared())
    return;
  _impl->metallicRoughnessMap.set(t.shared());
  _impl->metallicRoughnessMap.setActive(_impl->active);
  notifyPropertyChanged("metallicRoughnessMap");
}
void PhPbrMaterial3d::setAOMap(PhSharedRef<PhTexture> t) {
  if (_impl->aoMap.shared() == t.shared())
    return;
  _impl->aoMap.set(t.shared());
  _impl->aoMap.setActive(_impl->active);
  notifyPropertyChanged("aoMap");
}
void PhPbrMaterial3d::setEmissiveMap(PhSharedRef<PhTexture> t) {
  if (_impl->emissiveMap.shared() == t.shared())
    return;
  _impl->emissiveMap.set(t.shared());
  _impl->emissiveMap.setActive(_impl->active);
  notifyPropertyChanged("emissiveMap");
}

PhSharedRef<PhTexture> PhPbrMaterial3d::getAlbedoMap() const {
  return _impl->albedoMap.shared();
}
PhSharedRef<PhTexture> PhPbrMaterial3d::getNormalMap() const {
  return _impl->normalMap.shared();
}
PhSharedRef<PhTexture> PhPbrMaterial3d::getMetallicRoughnessMap() const {
  return _impl->metallicRoughnessMap.shared();
}
PhSharedRef<PhTexture> PhPbrMaterial3d::getAOMap() const {
  return _impl->aoMap.shared();
}
PhSharedRef<PhTexture> PhPbrMaterial3d::getEmissiveMap() const {
  return _impl->emissiveMap.shared();
}

bool PhPbrMaterial3d::ensurePipeline() {
  if (_impl->pipeline)
    return true;

  auto *gs = PhEngine::getInstance().getSubsystem<PhGpuServer>();
  if (!gs || !gs->getDevice())
    return false;
  auto *device = gs->getDevice();

  const std::string vertPath = "exe://shader/pbr.vert.spv";
  const std::string fragPath = "exe://shader/pbr.frag.spv";

  auto gpuShader = device->newShader();
  if (!gpuShader->loadVertexBytecodeFromFile(vertPath) ||
      !gpuShader->loadFragmentBytecodeFromFile(fragPath)) {
    return false;
  }
  gpuShader->setVertexUniformBufferCount(1);
  gpuShader->setFragmentSamplerCount(5);
  gpuShader->setFragmentUniformBufferCount(1);
  if (!gpuShader->create() || !gpuShader->isValid()) {
    return false;
  }

  auto pipeline = device->newPipeline();
  PhGpuGraphicsPipelineDesc desc;
  desc.shader = gpuShader.get();
  desc.topology = PhGpuPrimitiveTopology::TriangleList;

  PhGpuVertexBinding vb;
  vb.binding = 0;
  vb.stride = sizeof(PhMesh3d::Vertex);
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
  addAttr(0, PhGpuVertexFormat::Float3, offsetof(PhMesh3d::Vertex, position));
  addAttr(1, PhGpuVertexFormat::Float3, offsetof(PhMesh3d::Vertex, normal));
  addAttr(2, PhGpuVertexFormat::Float4, offsetof(PhMesh3d::Vertex, color));
  addAttr(3, PhGpuVertexFormat::Float2, offsetof(PhMesh3d::Vertex, texCoord));
  desc.colorAttachmentFormats.push_back(PhGpuTextureFormat::RGBA8);
  desc.sampleCount = gs->getMsaaSampleCount();
  desc.depthTestEnable = true;
  desc.depthWriteEnable = true;
  desc.depthAttachmentFormat = PhGpuTextureFormat::D32F;

  pipeline->setDescriptor(desc);
  if (!pipeline->create()) {
    return false;
  }

  _impl->gpuShader = std::move(gpuShader);
  _impl->pipeline = std::move(pipeline);

  auto fallbackImg = std::make_shared<PhImage>(1, 1, PhImage::Format::RGBA8);
  uint8_t white[4] = {255, 255, 255, 255};
  std::memcpy(fallbackImg->data(), white, 4);
  auto fallbackTex = std::make_shared<PhImageTexture>();
  fallbackTex->setImage(fallbackImg);
  fallbackTex->prepareGpuResources();
  _impl->fallbackTex = std::move(fallbackTex);

  return true;
}

namespace {

void bindTex(PhGpuCommandBuffer &cb, uint32_t slot,
             const std::shared_ptr<PhTexture> &tex,
             const std::shared_ptr<PhTexture> &fallback) {
  const PhTexture *t = (tex && tex->isGpuReady()) ? tex.get() : fallback.get();
  if (!t || !t->isGpuReady())
    return;
  auto *gt = t->getGpuTexture();
  auto *gs = t->getGpuSampler();
  if (gt && gs)
    cb.bindFragmentSampler(slot, *gt, *gs);
}

} // namespace

bool PhPbrMaterial3d::bind(PhGpuCommandBuffer &cb,
                           const PhMaterialRenderContext &ctx) {
  if (!ensurePipeline())
    return false;
  cb.bindGraphicsPipeline(*_impl->pipeline);

  PbrTransformBlock tb{};
  std::memcpy(tb.mvp, ctx.mvp.data(), 64);
  std::memcpy(tb.model, ctx.modelMatrix.data(), 64);
  PhByteArray tbData(reinterpret_cast<const uint8_t *>(&tb), sizeof(tb));
  cb.pushVertexUniformData(0, tbData);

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

  PhByteArray mbData(reinterpret_cast<const uint8_t *>(&mb), sizeof(mb));
  cb.pushFragmentUniformData(0, mbData);
  return true;
}

void PhPbrMaterial3d::bindSubmesh(PhGpuCommandBuffer &cb) {
  bindTex(cb, 0, _impl->albedoMap.shared(), _impl->fallbackTex);
}

void PhPbrMaterial3d::onEnable() {
  _impl->active = true;
  _impl->albedoMap.setActive(true);
  _impl->normalMap.setActive(true);
  _impl->metallicRoughnessMap.setActive(true);
  _impl->aoMap.setActive(true);
  _impl->emissiveMap.setActive(true);
}

void PhPbrMaterial3d::onDisable() {
  _impl->active = false;
  _impl->albedoMap.setActive(false);
  _impl->normalMap.setActive(false);
  _impl->metallicRoughnessMap.setActive(false);
  _impl->aoMap.setActive(false);
  _impl->emissiveMap.setActive(false);
}

PH_REGISTRATION {
  PhType<PhPbrMaterial3d>("PhPbrMaterial3d")
      .constructor<>()
      .base_class<PhMaterial3d>()
      .property("baseColor", &PhPbrMaterial3d::getBaseColor,
                &PhPbrMaterial3d::setBaseColor)
      .property("metallic", &PhPbrMaterial3d::getMetallic,
                &PhPbrMaterial3d::setMetallic)
      .property("roughness", &PhPbrMaterial3d::getRoughness,
                &PhPbrMaterial3d::setRoughness)
      .property("ao", &PhPbrMaterial3d::getAO, &PhPbrMaterial3d::setAO)
      .property("emissiveColor", &PhPbrMaterial3d::getEmissiveColor,
                &PhPbrMaterial3d::setEmissiveColor)
      .property("emissiveStrength", &PhPbrMaterial3d::getEmissiveStrength,
                &PhPbrMaterial3d::setEmissiveStrength)
      .property("albedoMap", &PhPbrMaterial3d::getAlbedoMap,
                &PhPbrMaterial3d::setAlbedoMap)
      .property("normalMap", &PhPbrMaterial3d::getNormalMap,
                &PhPbrMaterial3d::setNormalMap)
      .property("metallicRoughnessMap",
                &PhPbrMaterial3d::getMetallicRoughnessMap,
                &PhPbrMaterial3d::setMetallicRoughnessMap)
      .property("aoMap", &PhPbrMaterial3d::getAOMap, &PhPbrMaterial3d::setAOMap)
      .property("emissiveMap", &PhPbrMaterial3d::getEmissiveMap,
                &PhPbrMaterial3d::setEmissiveMap);
}
