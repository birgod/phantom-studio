#include "resource/3d/PhShaderMaterial3dResource.hpp"

#include "PhEngine.hpp"
#include "core/PhByteArray.hpp"
#include "core/PhSnapshot.hpp"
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

// What a draw reads, written by the setters on the engine's thread. ⚠️ A
// setter that writes here calls publish(), or the change is never drawn.
struct ShaderMaterialParams {
  // Textures stored in insertion order so slot indices are deterministic
  std::vector<std::string> textureOrder;
  std::unordered_map<std::string, std::shared_ptr<PhTextureResource>> textures;

  std::unordered_map<std::string, float> floatParams;
  std::unordered_map<std::string, PhVector4f> vectorParams;
  std::unordered_map<std::string, PhColor> colorParams;
};

struct PhShaderMaterial3dResource::Impl : ShaderMaterialParams {
  // Swapped by loadShader under the GPU lock, which every draw holds.
  std::unique_ptr<PhGpuShader> gpuShader;
  // One per sample count of the pass drawn in (indexed by PhGpuSampleCount)
  // and per mirroring model (which turns its faces over).
  std::shared_ptr<PhGpuPipeline> pipelines[4][2];

  // The pipeline's state, changed under the same lock.
  BlendMode blendMode = BlendMode::Opaque;
  CullMode cullMode = CullMode::None;
  bool depthWrite = true;
  bool depthTest = true;

  // The values as of the last setter, replaced whole: a draw on a scene's
  // thread reads one version from start to end. ⚠️ A map added to while a
  // draw walks it crashes the draw.
  PhSnapshot<ShaderMaterialParams> drawn{
      std::make_shared<const ShaderMaterialParams>()};
  void publish() {
    drawn.set(std::make_shared<const ShaderMaterialParams>(
        static_cast<const ShaderMaterialParams &>(*this)));
  }
};

namespace {
void bindTextureFrom(const ShaderMaterialParams &params, PhGpuCommandBuffer &cb,
                     uint32_t slot, const std::string &name) {
  auto it = params.textures.find(name);
  if (it == params.textures.end())
    return;
  auto &tex = it->second;
  if (tex && tex->isGpuReady()) {
    auto *gpuTex = tex->getGpuTexture();
    auto *gpuSmp = tex->getGpuSampler();
    if (gpuTex && gpuSmp)
      cb.bindFragmentSampler(slot, *gpuTex, *gpuSmp);
  }
}
} // namespace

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

  // A draw may be binding the pipelines being dropped.
  const std::lock_guard render(PhGpuServer::renderMutex());
  _impl->gpuShader = std::move(gpuShader);
  for (auto &perCount : _impl->pipelines)
    for (auto &pipeline : perCount)
      pipeline.reset();
  // The single-sampled one now, so a shader that cannot make a pipeline is
  // known to fail here.
  return ensurePipeline(PhGpuSampleCount::Count1, false) != nullptr;
}

void PhShaderMaterial3dResource::dropPipelines() {
  for (auto &perCount : _impl->pipelines)
    for (auto &pipeline : perCount)
      pipeline.reset();
}

PhGpuPipeline *
PhShaderMaterial3dResource::ensurePipeline(PhGpuSampleCount sampleCount,
                                           bool mirrored) {
  auto &slot = _impl->pipelines[static_cast<size_t>(sampleCount)][mirrored];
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
  desc.depthTestEnable = _impl->depthTest;
  desc.depthWriteEnable = _impl->depthWrite;
  desc.depthAttachmentFormat = PhGpuTextureFormat::D32F;
  // A mirroring model turns its faces over, and so which side is culled.
  switch (_impl->cullMode) {
  case CullMode::Back:
    desc.cullMode = mirrored ? PhGpuCullMode::Front : PhGpuCullMode::Back;
    break;
  case CullMode::Front:
    desc.cullMode = mirrored ? PhGpuCullMode::Back : PhGpuCullMode::Front;
    break;
  case CullMode::None:
    desc.cullMode = PhGpuCullMode::None;
    break;
  }
  if (_impl->blendMode != BlendMode::Opaque) {
    const bool add = _impl->blendMode == BlendMode::Additive;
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
  _impl->publish();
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
  _impl->publish();
}

const std::vector<std::string> &
PhShaderMaterial3dResource::getTextureOrder() const {
  return _impl->textureOrder;
}
void PhShaderMaterial3dResource::setTextureOrder(
    const std::vector<std::string> &order) {
  _impl->textureOrder = order;
  _impl->publish();
}

void PhShaderMaterial3dResource::setFloat(const std::string &name, float v) {
  _impl->floatParams[name] = v;
  _impl->publish();
}
float PhShaderMaterial3dResource::getFloat(const std::string &name) const {
  auto it = _impl->floatParams.find(name);
  return it != _impl->floatParams.end() ? it->second : 0.0f;
}
void PhShaderMaterial3dResource::setVector(const std::string &name,
                                           const PhVector4f &v) {
  _impl->vectorParams[name] = v;
  _impl->publish();
}
PhVector4f
PhShaderMaterial3dResource::getVector(const std::string &name) const {
  auto it = _impl->vectorParams.find(name);
  return it != _impl->vectorParams.end() ? it->second : PhVector4f(0, 0, 0, 0);
}
void PhShaderMaterial3dResource::setColor(const std::string &name,
                                          const PhColor &v) {
  _impl->colorParams[name] = v;
  _impl->publish();
}
PhColor PhShaderMaterial3dResource::getColor(const std::string &name) const {
  auto it = _impl->colorParams.find(name);
  return it != _impl->colorParams.end() ? it->second
                                        : PhColor(0.0f, 0.0f, 0.0f, 1.0f);
}

PhShaderMaterial3dResource::BlendMode
PhShaderMaterial3dResource::getBlendMode() const {
  return _impl->blendMode;
}

void PhShaderMaterial3dResource::setBlendMode(BlendMode mode) {
  if (_impl->blendMode == mode)
    return;
  {
    const std::lock_guard render(PhGpuServer::renderMutex());
    _impl->blendMode = mode;
    dropPipelines();
  }
  notifyPropertyChanged("blendMode");
}

PhShaderMaterial3dResource::CullMode
PhShaderMaterial3dResource::getCullMode() const {
  return _impl->cullMode;
}

void PhShaderMaterial3dResource::setCullMode(CullMode mode) {
  if (_impl->cullMode == mode)
    return;
  {
    const std::lock_guard render(PhGpuServer::renderMutex());
    _impl->cullMode = mode;
    dropPipelines();
  }
  notifyPropertyChanged("cullMode");
}

bool PhShaderMaterial3dResource::getDepthWrite() const {
  return _impl->depthWrite;
}

void PhShaderMaterial3dResource::setDepthWrite(bool write) {
  if (_impl->depthWrite == write)
    return;
  {
    const std::lock_guard render(PhGpuServer::renderMutex());
    _impl->depthWrite = write;
    dropPipelines();
  }
  notifyPropertyChanged("depthWrite");
}

bool PhShaderMaterial3dResource::getDepthTest() const {
  return _impl->depthTest;
}

void PhShaderMaterial3dResource::setDepthTest(bool test) {
  if (_impl->depthTest == test)
    return;
  {
    const std::lock_guard render(PhGpuServer::renderMutex());
    _impl->depthTest = test;
    dropPipelines();
  }
  notifyPropertyChanged("depthTest");
}

bool PhShaderMaterial3dResource::isTransparent() const {
  return _impl->blendMode != BlendMode::Opaque;
}

bool PhShaderMaterial3dResource::bindPipeline(
    PhGpuCommandBuffer &cb, const PhMaterialRenderContext &ctx) {
  // Nothing loaded is nothing to bind, at any count.
  if (!_impl->gpuShader)
    return false;
  auto *pipeline = ensurePipeline(ctx.sampleCount, ctx.mirrored);
  if (!pipeline)
    return false;
  cb.bindGraphicsPipeline(*pipeline);
  return true;
}

void PhShaderMaterial3dResource::bindTextureSlot(PhGpuCommandBuffer &cb,
                                                 uint32_t slot,
                                                 const std::string &name) {
  bindTextureFrom(*_impl->drawn.get(), cb, slot, name);
}

bool PhShaderMaterial3dResource::bind(PhGpuCommandBuffer &cb,
                                      const PhMaterialRenderContext &ctx) {
  if (!bindPipeline(cb, ctx))
    return false;

  PhByteArray mvpData(reinterpret_cast<const uint8_t *>(ctx.mvp.data()),
                      sizeof(float) * 16);
  cb.pushVertexUniformData(0, mvpData);

  const auto p = _impl->drawn.get();
  for (uint32_t i = 0; i < p->textureOrder.size(); ++i)
    bindTextureFrom(*p, cb, i, p->textureOrder[i]);
  return true;
}

void PhShaderMaterial3dResource::bindSubmesh(PhGpuCommandBuffer &cb) {
  const auto p = _impl->drawn.get();
  if (!p->textureOrder.empty())
    bindTextureFrom(*p, cb, 0, p->textureOrder[0]);
}

bool PhShaderMaterial3dResource::hasLiveTexture() const {
  // Held: the temporary of a range-for initializer is not kept alive.
  const auto p = _impl->drawn.get();
  for (const auto &[name, texture] : p->textures)
    if (texture && texture->isLive())
      return true;
  return false;
}

void PhShaderMaterial3dResource::updateTextures() {
  // Held: the temporary of a range-for initializer is not kept alive.
  const auto p = _impl->drawn.get();
  for (const auto &[name, texture] : p->textures)
    if (texture)
      texture->update();
}

PH_REGISTRATION {
  PhType<PhShaderMaterial3dResource>("ShaderMaterial3dResource")
      .module("Resource")
      .constructor<>()
      .base_class<PhMaterial3dResource>()
      .begin_enum<PhShaderMaterial3dResource::BlendMode>(
          "ShaderMaterialBlendMode")
      .value("Opaque", PhShaderMaterial3dResource::BlendMode::Opaque)
      .value("Transparent", PhShaderMaterial3dResource::BlendMode::Transparent)
      .value("Additive", PhShaderMaterial3dResource::BlendMode::Additive)
      .end_enum()
      .begin_enum<PhShaderMaterial3dResource::CullMode>(
          "ShaderMaterialCullMode")
      .value("Back", PhShaderMaterial3dResource::CullMode::Back)
      .value("Front", PhShaderMaterial3dResource::CullMode::Front)
      .value("None", PhShaderMaterial3dResource::CullMode::None)
      .end_enum()
      .property("blendMode", &PhShaderMaterial3dResource::getBlendMode,
                &PhShaderMaterial3dResource::setBlendMode)
      .meta(PhMeta::Description,
            "How it meets what is behind: opaque, over it by its alpha, or "
            "added to it (a glow). The last two draw after everything opaque.")
      .property("cullMode", &PhShaderMaterial3dResource::getCullMode,
                &PhShaderMaterial3dResource::setCullMode)
      .meta(PhMeta::Description,
            "Which faces are not drawn: the back, the front, or none (both "
            "sides drawn).")
      .property("depthWrite", &PhShaderMaterial3dResource::getDepthWrite,
                &PhShaderMaterial3dResource::setDepthWrite)
      .meta(PhMeta::Description,
            "Hides what is drawn after it behind it (only while depthTest is "
            "on: the GPU writes no depth untested). Off for a glow that "
            "should not cut into what comes later.")
      .property("depthTest", &PhShaderMaterial3dResource::getDepthTest,
                &PhShaderMaterial3dResource::setDepthTest)
      .meta(PhMeta::Description,
            "Hidden behind what is in front of it. Off draws it over "
            "everything.")
      .property("textures", &PhShaderMaterial3dResource::getTextures,
                &PhShaderMaterial3dResource::setTextures)
      .meta(PhMeta::RefElement, "TextureResource")
      .property("textureOrder", &PhShaderMaterial3dResource::getTextureOrder,
                &PhShaderMaterial3dResource::setTextureOrder);
}
