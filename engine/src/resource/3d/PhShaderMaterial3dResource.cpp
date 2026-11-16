#include "resource/3d/PhShaderMaterial3dResource.hpp"

#include "PhEngine.hpp"
#include "core/PhByteArray.hpp"
#include "gpu/PhGpuCommandBuffer.hpp"
#include "gpu/PhGpuDevice.hpp"
#include "gpu/PhGpuPipeline.hpp"
#include "gpu/PhGpuSampler.hpp"
#include "gpu/PhGpuServer.hpp"
#include "gpu/PhGpuShader.hpp"
#include "gpu/PhGpuTexture.hpp"
#include "reflection/PhReflection.hpp"
#include "render/PhPostProcessChain.hpp"
#include "resource/3d/PhMesh3dResource.hpp"
#include "resource/texture/PhTextureResource.hpp"

#include <unordered_map>
#include <vector>

struct PhShaderMaterial3dResource::Impl {
  std::unique_ptr<PhGpuShader> gpuShader;
  // One per sample count of the pass drawn in, indexed by PhGpuSampleCount.
  std::shared_ptr<PhGpuPipeline> pipelines[4];

  // Textures stored in insertion order so slot indices are deterministic
  std::vector<std::string> textureOrder;
  std::unordered_map<std::string, std::shared_ptr<PhTextureResource>> textures;

  std::unordered_map<std::string, float> floatParams;
  std::unordered_map<std::string, PhVector4f> vectorParams;
  std::unordered_map<std::string, PhColor> colorParams;
};

PhShaderMaterial3dResource::PhShaderMaterial3dResource()
    : _impl(std::make_unique<Impl>()) {}
PhShaderMaterial3dResource::~PhShaderMaterial3dResource() = default;

bool PhShaderMaterial3dResource::loadShader(const std::string &vertSpvPath,
                                            const std::string &fragSpvPath,
                                            uint32_t fragSamplerCount,
                                            uint32_t fragUniformCount) {
  auto *gs = PhEngine::getInstance().findSubsystem<PhGpuServer>();
  if (!gs || !gs->getDevice())
    return false;
  auto *device = gs->getDevice();

  auto gpuShader = device->newShader();
  if (!gpuShader->loadVertexBytecodeFromFile(vertSpvPath) ||
      !gpuShader->loadFragmentBytecodeFromFile(fragSpvPath)) {
    return false;
  }
  gpuShader->setVertexUniformBufferCount(1);
  gpuShader->setFragmentSamplerCount(fragSamplerCount);
  gpuShader->setFragmentUniformBufferCount(fragUniformCount);
  if (!gpuShader->create() || !gpuShader->isValid()) {
    return false;
  }

  _impl->gpuShader = std::move(gpuShader);
  for (auto &pipeline : _impl->pipelines)
    pipeline.reset();
  // The single-sampled one now, so a shader that cannot make a pipeline is
  // known to fail here.
  return ensurePipeline(PhGpuSampleCount::Count1) != nullptr;
}

PhGpuPipeline *
PhShaderMaterial3dResource::ensurePipeline(PhGpuSampleCount sampleCount) {
  auto &slot = _impl->pipelines[static_cast<size_t>(sampleCount)];
  if (slot)
    return slot.get();
  auto *gs = PhEngine::getInstance().findSubsystem<PhGpuServer>();
  if (!_impl->gpuShader || !gs || !gs->getDevice())
    return nullptr;

  auto pipeline = gs->getDevice()->newPipeline();
  PhGpuGraphicsPipelineDesc desc;
  desc.shader = _impl->gpuShader.get();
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

  desc.colorAttachmentFormats.push_back(PhPostProcessChain::HdrFormat);
  desc.sampleCount = sampleCount;
  desc.depthTestEnable = true;
  desc.depthWriteEnable = true;
  desc.depthAttachmentFormat = PhGpuTextureFormat::D32F;

  pipeline->setDescriptor(desc);
  if (!pipeline->create()) {
    return nullptr;
  }

  slot = std::move(pipeline);
  return slot.get();
}

void PhShaderMaterial3dResource::setTexture(
    const std::string &name, std::shared_ptr<PhTextureResource> tex) {
  if (_impl->textures.find(name) == _impl->textures.end())
    _impl->textureOrder.push_back(name);
  _impl->textures[name] = tex;
}

std::shared_ptr<PhTextureResource>
PhShaderMaterial3dResource::getTexture(const std::string &name) const {
  auto it = _impl->textures.find(name);
  return it != _impl->textures.end() ? it->second : nullptr;
}

const std::unordered_map<std::string, std::shared_ptr<PhTextureResource>> &
PhShaderMaterial3dResource::getTextures() const {
  return _impl->textures;
}
void PhShaderMaterial3dResource::setTextures(
    const std::unordered_map<std::string, std::shared_ptr<PhTextureResource>>
        &textures) {
  _impl->textures = textures;
  // Drop stale slots; appending of any new names is handled by setTextureOrder
  // (restored as its own property) or subsequent setTexture calls.
  std::erase_if(_impl->textureOrder, [&](const std::string &n) {
    return !_impl->textures.contains(n);
  });
}

const std::vector<std::string> &
PhShaderMaterial3dResource::getTextureOrder() const {
  return _impl->textureOrder;
}
void PhShaderMaterial3dResource::setTextureOrder(
    const std::vector<std::string> &order) {
  _impl->textureOrder = order;
}

void PhShaderMaterial3dResource::setFloat(const std::string &name, float v) {
  _impl->floatParams[name] = v;
}
float PhShaderMaterial3dResource::getFloat(const std::string &name) const {
  auto it = _impl->floatParams.find(name);
  return it != _impl->floatParams.end() ? it->second : 0.0f;
}
void PhShaderMaterial3dResource::setVector(const std::string &name,
                                           const PhVector4f &v) {
  _impl->vectorParams[name] = v;
}
PhVector4f
PhShaderMaterial3dResource::getVector(const std::string &name) const {
  auto it = _impl->vectorParams.find(name);
  return it != _impl->vectorParams.end() ? it->second : PhVector4f(0, 0, 0, 0);
}
void PhShaderMaterial3dResource::setColor(const std::string &name,
                                          const PhColor &v) {
  _impl->colorParams[name] = v;
}
PhColor PhShaderMaterial3dResource::getColor(const std::string &name) const {
  auto it = _impl->colorParams.find(name);
  return it != _impl->colorParams.end() ? it->second
                                        : PhColor(0.0f, 0.0f, 0.0f, 1.0f);
}

bool PhShaderMaterial3dResource::bindPipeline(PhGpuCommandBuffer &cb,
                                              PhGpuSampleCount sampleCount) {
  // Nothing loaded is nothing to bind, at any count.
  if (!_impl->pipelines[0])
    return false;
  auto *pipeline = ensurePipeline(sampleCount);
  if (!pipeline)
    return false;
  cb.bindGraphicsPipeline(*pipeline);
  return true;
}

void PhShaderMaterial3dResource::bindTextureSlot(PhGpuCommandBuffer &cb,
                                                 uint32_t slot,
                                                 const std::string &name) {
  auto it = _impl->textures.find(name);
  if (it == _impl->textures.end())
    return;
  auto &tex = it->second;
  if (tex && tex->isGpuReady()) {
    auto *gpuTex = tex->getGpuTexture();
    auto *gpuSmp = tex->getGpuSampler();
    if (gpuTex && gpuSmp)
      cb.bindFragmentSampler(slot, *gpuTex, *gpuSmp);
  }
}

bool PhShaderMaterial3dResource::bind(PhGpuCommandBuffer &cb,
                                      const PhMaterialRenderContext &ctx) {
  if (!bindPipeline(cb, ctx.sampleCount))
    return false;

  PhByteArray mvpData(reinterpret_cast<const uint8_t *>(ctx.mvp.data()),
                      sizeof(float) * 16);
  cb.pushVertexUniformData(0, mvpData);

  for (uint32_t i = 0; i < _impl->textureOrder.size(); ++i)
    bindTextureSlot(cb, i, _impl->textureOrder[i]);
  return true;
}

void PhShaderMaterial3dResource::bindSubmesh(PhGpuCommandBuffer &cb) {
  if (!_impl->textureOrder.empty())
    bindTextureSlot(cb, 0, _impl->textureOrder[0]);
}

bool PhShaderMaterial3dResource::hasLiveTexture() const {
  for (const auto &[name, texture] : _impl->textures)
    if (texture && texture->isLive())
      return true;
  return false;
}

void PhShaderMaterial3dResource::updateTextures() {
  for (const auto &[name, texture] : _impl->textures)
    if (texture)
      texture->update();
}

PH_REGISTRATION {
  PhType<PhShaderMaterial3dResource>("ShaderMaterial3dResource")
      .module("Resource")
      .constructor<>()
      .base_class<PhMaterial3dResource>()
      .property("textures", &PhShaderMaterial3dResource::getTextures,
                &PhShaderMaterial3dResource::setTextures)
      .meta(PhMeta::RefElement, "TextureResource")
      .property("textureOrder", &PhShaderMaterial3dResource::getTextureOrder,
                &PhShaderMaterial3dResource::setTextureOrder);
}
