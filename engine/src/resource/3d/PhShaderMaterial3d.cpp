#include "PhShaderMaterial3d.hpp"
#include "PhByteArray.hpp"
#include "PhEngine.hpp"
#include "PhGpuCommandBuffer.hpp"
#include "PhGpuDevice.hpp"
#include "PhGpuPipeline.hpp"
#include "PhGpuSampler.hpp"
#include "PhGpuServer.hpp"
#include "PhGpuShader.hpp"
#include "PhGpuTexture.hpp"
#include "PhMesh3d.hpp"
#include "PhReflection.hpp"
#include "PhTexture.hpp"
#include <unordered_map>
#include <vector>

struct PhShaderMaterial3d::Impl {
  std::unique_ptr<PhGpuShader> gpuShader;
  std::shared_ptr<PhGpuPipeline> pipeline;

  // Textures stored in insertion order so slot indices are deterministic
  std::vector<std::string> textureOrder;
  std::unordered_map<std::string, std::shared_ptr<PhTexture>> textures;

  std::unordered_map<std::string, float> floatParams;
  std::unordered_map<std::string, PhVector4f> vectorParams;
  std::unordered_map<std::string, PhColor> colorParams;
};

PhShaderMaterial3d::PhShaderMaterial3d() : _impl(std::make_unique<Impl>()) {}
PhShaderMaterial3d::~PhShaderMaterial3d() = default;

bool PhShaderMaterial3d::loadShader(const std::string &vertSpvPath,
                                    const std::string &fragSpvPath,
                                    uint32_t fragSamplerCount,
                                    uint32_t fragUniformCount) {
  auto *gs = PhEngine::getInstance().getSubsystem<PhGpuServer>();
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
  return true;
}

void PhShaderMaterial3d::setTexture(const std::string &name,
                                    std::shared_ptr<PhTexture> tex) {
  if (_impl->textures.find(name) == _impl->textures.end())
    _impl->textureOrder.push_back(name);
  _impl->textures[name] = tex;
}

std::shared_ptr<PhTexture>
PhShaderMaterial3d::getTexture(const std::string &name) const {
  auto it = _impl->textures.find(name);
  return it != _impl->textures.end() ? it->second : nullptr;
}

const std::unordered_map<std::string, std::shared_ptr<PhTexture>> &
PhShaderMaterial3d::getTextures() const {
  return _impl->textures;
}
void PhShaderMaterial3d::setTextures(
    const std::unordered_map<std::string, std::shared_ptr<PhTexture>>
        &textures) {
  _impl->textures = textures;
  // Drop stale slots; appending of any new names is handled by setTextureOrder
  // (restored as its own property) or subsequent setTexture calls.
  std::erase_if(_impl->textureOrder, [&](const std::string &n) {
    return !_impl->textures.contains(n);
  });
}

const std::vector<std::string> &PhShaderMaterial3d::getTextureOrder() const {
  return _impl->textureOrder;
}
void PhShaderMaterial3d::setTextureOrder(
    const std::vector<std::string> &order) {
  _impl->textureOrder = order;
}

void PhShaderMaterial3d::setFloat(const std::string &name, float v) {
  _impl->floatParams[name] = v;
}
float PhShaderMaterial3d::getFloat(const std::string &name) const {
  auto it = _impl->floatParams.find(name);
  return it != _impl->floatParams.end() ? it->second : 0.0f;
}
void PhShaderMaterial3d::setVector(const std::string &name,
                                   const PhVector4f &v) {
  _impl->vectorParams[name] = v;
}
PhVector4f PhShaderMaterial3d::getVector(const std::string &name) const {
  auto it = _impl->vectorParams.find(name);
  return it != _impl->vectorParams.end() ? it->second : PhVector4f(0, 0, 0, 0);
}
void PhShaderMaterial3d::setColor(const std::string &name, const PhColor &v) {
  _impl->colorParams[name] = v;
}
PhColor PhShaderMaterial3d::getColor(const std::string &name) const {
  auto it = _impl->colorParams.find(name);
  return it != _impl->colorParams.end() ? it->second
                                        : PhColor(0.0f, 0.0f, 0.0f, 1.0f);
}

bool PhShaderMaterial3d::bindPipeline(PhGpuCommandBuffer &cb) {
  if (!_impl->pipeline)
    return false;
  cb.bindGraphicsPipeline(*_impl->pipeline);
  return true;
}

void PhShaderMaterial3d::bindTextureSlot(PhGpuCommandBuffer &cb, uint32_t slot,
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

bool PhShaderMaterial3d::bind(PhGpuCommandBuffer &cb,
                              const PhMaterialRenderContext &ctx) {
  if (!bindPipeline(cb))
    return false;

  PhByteArray mvpData(reinterpret_cast<const uint8_t *>(ctx.mvp.data()),
                      sizeof(float) * 16);
  cb.pushVertexUniformData(0, mvpData);

  for (uint32_t i = 0; i < _impl->textureOrder.size(); ++i)
    bindTextureSlot(cb, i, _impl->textureOrder[i]);
  return true;
}

void PhShaderMaterial3d::bindSubmesh(PhGpuCommandBuffer &cb) {
  if (!_impl->textureOrder.empty())
    bindTextureSlot(cb, 0, _impl->textureOrder[0]);
}

PH_REGISTRATION {
  PhType<PhShaderMaterial3d>("PhShaderMaterial3d")
      .constructor<>()
      .base_class<PhMaterial3d>()
      .property("textures", &PhShaderMaterial3d::getTextures,
                &PhShaderMaterial3d::setTextures)
      .property_meta("refElement", "PhTexture")
      .property("textureOrder", &PhShaderMaterial3d::getTextureOrder,
                &PhShaderMaterial3d::setTextureOrder);
}
