#include "PhPbrMaterial3d.hpp"
#include "PhByteArray.hpp"
#include "PhEngine.hpp"
#include "PhGpuCommandBuffer.hpp"
#include "PhGpuDevice.hpp"
#include "PhGpuPipeline.hpp"
#include "PhGpuSampler.hpp"
#include "PhGpuShader.hpp"
#include "PhGpuTexture.hpp"
#include "PhGraphicsServer.hpp"
#include "PhImage.hpp"
#include "PhMesh3d.hpp"
#include "PhReflection.hpp"
#include "PhTexture.hpp"
#include <cstring>
#include <iostream>
#include <string>

// GPU fragment uniform block — must match pbr.frag MaterialBlock (std140, 128 bytes)
struct PbrMaterialBlock {
  float baseColor[4];          // vec4
  float pbrParams[4];          // vec4: x=metallic, y=roughness, z=ao, w=emissiveStrength
  float cameraPos[4];          // vec4: xyz=pos, w=unused
  float lightDirIntensity[4];  // vec4: xyz=dir(normalized), w=intensity
  float lightColor[4];         // vec4: rgb=color, a=unused
  int32_t flags[4];            // ivec4: useAlbedo, useNormal, useMetallicRoughness, useAO
  float emissiveColor[4];      // vec4: rgb=emissive, a=unused
  int32_t flags2[4];           // ivec4: useEmissive, pad, pad, pad
};
static_assert(sizeof(PbrMaterialBlock) == 128, "PbrMaterialBlock must be 128 bytes");

// GPU vertex uniform block — must match pbr.vert TransformBlock (128 bytes)
struct PbrTransformBlock {
  float mvp[16];    // mat4
  float model[16];  // mat4
};
static_assert(sizeof(PbrTransformBlock) == 128, "PbrTransformBlock must be 128 bytes");

struct PhPbrMaterial3d::Impl {
  // Pipeline (lazy-loaded on first bind)
  std::unique_ptr<PhGpuShader>   gpuShader;
  std::shared_ptr<PhGpuPipeline> pipeline;

  // Fallback 1x1 white texture bound to unused sampler slots
  std::shared_ptr<PhTexture> fallbackTex;

  // Scalar properties
  PhColor baseColor        = PhColor(1.0f, 1.0f, 1.0f, 1.0f);
  float   metallic         = 0.0f;
  float   roughness        = 0.5f;
  float   ao               = 1.0f;
  PhColor emissiveColor    = PhColor(0.0f, 0.0f, 0.0f, 1.0f);
  float   emissiveStrength = 0.0f;

  // Texture maps
  std::shared_ptr<PhTexture> albedoMap;
  std::shared_ptr<PhTexture> normalMap;
  std::shared_ptr<PhTexture> metallicRoughnessMap;
  std::shared_ptr<PhTexture> aoMap;
  std::shared_ptr<PhTexture> emissiveMap;
};

PhPbrMaterial3d::PhPbrMaterial3d() : _impl(std::make_unique<Impl>()) {}
PhPbrMaterial3d::~PhPbrMaterial3d() = default;

// ── Scalar getters/setters ────────────────────────────────────────────────────

PhColor PhPbrMaterial3d::getBaseColor() const          { return _impl->baseColor; }
void    PhPbrMaterial3d::setBaseColor(const PhColor &c){ _impl->baseColor = c; }
float   PhPbrMaterial3d::getMetallic() const           { return _impl->metallic; }
void    PhPbrMaterial3d::setMetallic(float v)          { _impl->metallic = v; }
float   PhPbrMaterial3d::getRoughness() const          { return _impl->roughness; }
void    PhPbrMaterial3d::setRoughness(float v)         { _impl->roughness = v; }
float   PhPbrMaterial3d::getAO() const                 { return _impl->ao; }
void    PhPbrMaterial3d::setAO(float v)                { _impl->ao = v; }
PhColor PhPbrMaterial3d::getEmissiveColor() const      { return _impl->emissiveColor; }
void    PhPbrMaterial3d::setEmissiveColor(const PhColor &c){ _impl->emissiveColor = c; }
float   PhPbrMaterial3d::getEmissiveStrength() const   { return _impl->emissiveStrength; }
void    PhPbrMaterial3d::setEmissiveStrength(float v)  { _impl->emissiveStrength = v; }

// ── Texture getters/setters ───────────────────────────────────────────────────

void PhPbrMaterial3d::setAlbedoMap(std::shared_ptr<PhTexture> t)           { _impl->albedoMap = t; }
void PhPbrMaterial3d::setNormalMap(std::shared_ptr<PhTexture> t)           { _impl->normalMap = t; }
void PhPbrMaterial3d::setMetallicRoughnessMap(std::shared_ptr<PhTexture> t){ _impl->metallicRoughnessMap = t; }
void PhPbrMaterial3d::setAOMap(std::shared_ptr<PhTexture> t)               { _impl->aoMap = t; }
void PhPbrMaterial3d::setEmissiveMap(std::shared_ptr<PhTexture> t)         { _impl->emissiveMap = t; }

std::shared_ptr<PhTexture> PhPbrMaterial3d::getAlbedoMap() const           { return _impl->albedoMap; }
std::shared_ptr<PhTexture> PhPbrMaterial3d::getNormalMap() const           { return _impl->normalMap; }
std::shared_ptr<PhTexture> PhPbrMaterial3d::getMetallicRoughnessMap() const{ return _impl->metallicRoughnessMap; }
std::shared_ptr<PhTexture> PhPbrMaterial3d::getAOMap() const               { return _impl->aoMap; }
std::shared_ptr<PhTexture> PhPbrMaterial3d::getEmissiveMap() const         { return _impl->emissiveMap; }

// ── Pipeline lazy-load ────────────────────────────────────────────────────────

bool PhPbrMaterial3d::ensurePipeline() {
  if (_impl->pipeline) return true;

  auto *gs = PhEngine::getInstance().getServer<PhGraphicsServer>();
  if (!gs || !gs->getDevice()) return false;
  auto *device = gs->getDevice();

  const std::string vertPath = "exe://shader/pbr.vert.spv";
  const std::string fragPath = "exe://shader/pbr.frag.spv";

  auto gpuShader = device->newShader();
  if (!gpuShader->loadVertexSpirvFromFile(vertPath) ||
      !gpuShader->loadFragmentSpirvFromFile(fragPath)) {
    std::cerr << "PhPbrMaterial3d: failed to load PBR SPIR-V from "
              << vertPath << "\n";
    return false;
  }
  gpuShader->setVertexUniformBufferCount(1);    // slot 0: TransformBlock
  gpuShader->setFragmentSamplerCount(5);         // albedo, normal, metallicRoughness, ao, emissive
  gpuShader->setFragmentUniformBufferCount(1);   // slot 0: MaterialBlock
  if (!gpuShader->create() || !gpuShader->isValid()) {
    std::cerr << "PhPbrMaterial3d: shader creation failed\n";
    return false;
  }

  auto pipeline = device->newPipeline();
  PhGpuGraphicsPipelineDesc desc;
  desc.shader   = gpuShader.get();
  desc.topology = PhGpuPrimitiveTopology::TriangleList;

  PhGpuVertexBinding vb;
  vb.binding = 0; vb.stride = sizeof(PhMesh3d::Vertex);
  vb.inputRate = PhGpuVertexInputRate::Vertex;
  desc.vertexBindings.push_back(vb);

  auto addAttr = [&](uint32_t loc, PhGpuVertexFormat fmt, uint32_t off) {
    PhGpuVertexAttribute a;
    a.location = loc; a.binding = 0; a.format = fmt; a.offset = off;
    desc.vertexAttributes.push_back(a);
  };
  addAttr(0, PhGpuVertexFormat::Float3, offsetof(PhMesh3d::Vertex, position));
  addAttr(1, PhGpuVertexFormat::Float3, offsetof(PhMesh3d::Vertex, normal));
  addAttr(2, PhGpuVertexFormat::Float4, offsetof(PhMesh3d::Vertex, color));
  addAttr(3, PhGpuVertexFormat::Float2, offsetof(PhMesh3d::Vertex, texCoord));
  desc.colorAttachmentFormats.push_back(PhGpuTextureFormat::RGBA8);
  desc.depthTestEnable = true;
  desc.depthWriteEnable = true;
  desc.depthAttachmentFormat = PhGpuTextureFormat::D32F;

  pipeline->setDescriptor(desc);
  if (!pipeline->create()) {
    std::cerr << "PhPbrMaterial3d: pipeline creation failed\n";
    return false;
  }

  _impl->gpuShader = std::move(gpuShader);
  _impl->pipeline  = std::move(pipeline);

  // Build fallback 1x1 white RGBA texture for unbound sampler slots
  auto fallbackImg = std::make_shared<PhImage>(1, 1, PhImage::Format::RGBA8);
  uint8_t white[4] = {255, 255, 255, 255};
  std::memcpy(fallbackImg->data(), white, 4);
  auto fallbackTex = std::make_shared<PhTexture>();
  fallbackTex->setImage(fallbackImg);
  fallbackTex->prepareGpuResources();
  _impl->fallbackTex = std::move(fallbackTex);

  return true;
}

// ── Bind ──────────────────────────────────────────────────────────────────────

static void bindTex(PhGpuCommandBuffer &cb, uint32_t slot,
                    const std::shared_ptr<PhTexture> &tex,
                    const std::shared_ptr<PhTexture> &fallback) {
  const PhTexture *t = (tex && tex->isGpuReady()) ? tex.get() : fallback.get();
  if (!t || !t->isGpuReady()) return;
  auto *gt = t->getGpuTexture();
  auto *gs = t->getGpuSampler();
  if (gt && gs)
    cb.bindFragmentSampler(slot, *gt, *gs);
}

void PhPbrMaterial3d::bind(PhGpuCommandBuffer &cb,
                          const PhMaterialRenderContext &ctx) {
  if (!ensurePipeline()) return;
  cb.bindGraphicsPipeline(*_impl->pipeline);

  // Vertex uniform slot 0: mvp + model (128 bytes)
  PbrTransformBlock tb{};
  std::memcpy(tb.mvp,   ctx.mvp.data(),         64);
  std::memcpy(tb.model, ctx.modelMatrix.data(),  64);
  PhByteArray tbData(reinterpret_cast<const uint8_t *>(&tb), sizeof(tb));
  cb.pushVertexUniformData(0, tbData);

  // Fragment samplers — all 5 slots must be bound; use fallback for missing maps
  auto &fb = _impl->fallbackTex;
  bindTex(cb, 0, _impl->albedoMap,            fb);
  bindTex(cb, 1, _impl->normalMap,             fb);
  bindTex(cb, 2, _impl->metallicRoughnessMap,  fb);
  bindTex(cb, 3, _impl->aoMap,                 fb);
  bindTex(cb, 4, _impl->emissiveMap,           fb);

  // Fragment uniform slot 0: material params (128 bytes)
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

  mb.flags[0] = 1; // always sample albedo slot; fallback white texture is bound when no map
  mb.flags[1] = _impl->normalMap             ? 1 : 0;
  mb.flags[2] = _impl->metallicRoughnessMap  ? 1 : 0;
  mb.flags[3] = _impl->aoMap                ? 1 : 0;

  mb.emissiveColor[0] = _impl->emissiveColor.r;
  mb.emissiveColor[1] = _impl->emissiveColor.g;
  mb.emissiveColor[2] = _impl->emissiveColor.b;
  mb.emissiveColor[3] = 1.0f;

  mb.flags2[0] = _impl->emissiveMap ? 1 : 0;
  mb.flags2[1] = mb.flags2[2] = mb.flags2[3] = 0;

  PhByteArray mbData(reinterpret_cast<const uint8_t *>(&mb), sizeof(mb));
  cb.pushFragmentUniformData(0, mbData);
}

void PhPbrMaterial3d::bindSubmesh(PhGpuCommandBuffer &cb) {
  bindTex(cb, 0, _impl->albedoMap, _impl->fallbackTex);
}

PH_REGISTRATION {
  PhType<PhPbrMaterial3d>("PhPbrMaterial3d")
      .constructor<>()
      .base_class<PhMaterial3d>()
      .property("metallic",        &PhPbrMaterial3d::getMetallic,  &PhPbrMaterial3d::setMetallic)
      .property("roughness",       &PhPbrMaterial3d::getRoughness, &PhPbrMaterial3d::setRoughness)
      .property("ao",              &PhPbrMaterial3d::getAO,        &PhPbrMaterial3d::setAO)
      .property("emissiveStrength",&PhPbrMaterial3d::getEmissiveStrength, &PhPbrMaterial3d::setEmissiveStrength);
}
