#include "PhUnlitMaterial3d.hpp"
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
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>

struct UnlitTransformBlock {
  float mvp[16];
};
static_assert(sizeof(UnlitTransformBlock) == 64,
              "UnlitTransformBlock must be 64 bytes");

struct UnlitMaterialBlock {
  float baseColor[4];
  int32_t flags[4];
};
static_assert(sizeof(UnlitMaterialBlock) == 32,
              "UnlitMaterialBlock must be 32 bytes");

struct PhUnlitMaterial3d::Impl {
  std::unique_ptr<PhGpuShader> gpuShader;
  std::shared_ptr<PhGpuPipeline> pipeline;
  std::shared_ptr<PhTexture> fallbackTex;

  PhColor baseColor = PhColor(1.0f, 1.0f, 1.0f, 1.0f);
  PhResourceRef<PhTexture> colorMap;
  bool active = false;
};

PhUnlitMaterial3d::PhUnlitMaterial3d() : _impl(std::make_unique<Impl>()) {}
PhUnlitMaterial3d::~PhUnlitMaterial3d() = default;

PhColor PhUnlitMaterial3d::getBaseColor() const { return _impl->baseColor; }
void PhUnlitMaterial3d::setBaseColor(const PhColor &color) {
  if (_impl->baseColor == color)
    return;
  _impl->baseColor = color;
  notifyPropertyChanged("baseColor");
}

void PhUnlitMaterial3d::setColorMap(PhSharedRef<PhTexture> tex) {
  if (_impl->colorMap.shared() == tex.shared())
    return;
  _impl->colorMap.set(tex.shared());
  _impl->colorMap.setActive(_impl->active);
  notifyPropertyChanged("colorMap");
}

PhSharedRef<PhTexture> PhUnlitMaterial3d::getColorMap() const {
  return _impl->colorMap.shared();
}

namespace {

void bindUnlitTex(PhGpuCommandBuffer &cb, uint32_t slot,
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

bool PhUnlitMaterial3d::ensurePipeline() {
  if (_impl->pipeline)
    return true;

  auto *gs = PhEngine::getInstance().getSubsystem<PhGpuServer>();
  if (!gs || !gs->getDevice())
    return false;
  auto *device = gs->getDevice();

  const std::string vertPath = "exe://shader/unlit.vert.spv";
  const std::string fragPath = "exe://shader/unlit.frag.spv";

  auto gpuShader = device->newShader();
  if (!gpuShader->loadVertexBytecodeFromFile(vertPath) ||
      !gpuShader->loadFragmentBytecodeFromFile(fragPath)) {
    return false;
  }

  gpuShader->setVertexUniformBufferCount(1);
  gpuShader->setFragmentSamplerCount(1);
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

  auto fallbackImg = std::make_shared<PhImage>(1, 1, PhImage::Format::RGBA8);
  uint8_t white[4] = {255, 255, 255, 255};
  std::memcpy(fallbackImg->data(), white, 4);
  auto fallbackTex = std::make_shared<PhImageTexture>();
  fallbackTex->setImage(fallbackImg);
  fallbackTex->prepareGpuResources();

  _impl->gpuShader = std::move(gpuShader);
  _impl->pipeline = std::move(pipeline);
  _impl->fallbackTex = std::move(fallbackTex);
  return true;
}

bool PhUnlitMaterial3d::bind(PhGpuCommandBuffer &cb,
                             const PhMaterialRenderContext &ctx) {
  if (!ensurePipeline())
    return false;
  cb.bindGraphicsPipeline(*_impl->pipeline);

  UnlitTransformBlock tb{};
  std::memcpy(tb.mvp, ctx.mvp.data(), sizeof(tb.mvp));
  PhByteArray tbData(reinterpret_cast<const uint8_t *>(&tb), sizeof(tb));
  cb.pushVertexUniformData(0, tbData);

  bindUnlitTex(cb, 0, _impl->colorMap.shared(), _impl->fallbackTex);

  UnlitMaterialBlock mb{};
  mb.baseColor[0] = _impl->baseColor.r;
  mb.baseColor[1] = _impl->baseColor.g;
  mb.baseColor[2] = _impl->baseColor.b;
  mb.baseColor[3] = _impl->baseColor.a;
  mb.flags[0] = _impl->colorMap ? 1 : 0;
  mb.flags[1] = mb.flags[2] = mb.flags[3] = 0;

  PhByteArray mbData(reinterpret_cast<const uint8_t *>(&mb), sizeof(mb));
  cb.pushFragmentUniformData(0, mbData);
  return true;
}

void PhUnlitMaterial3d::bindSubmesh(PhGpuCommandBuffer &cb) {
  bindUnlitTex(cb, 0, _impl->colorMap.shared(), _impl->fallbackTex);
}

void PhUnlitMaterial3d::onEnable() {
  _impl->active = true;
  _impl->colorMap.setActive(true);
}

void PhUnlitMaterial3d::onDisable() {
  _impl->active = false;
  _impl->colorMap.setActive(false);
}

PH_REGISTRATION {
  PhType<PhUnlitMaterial3d>("PhUnlitMaterial3d")
      .constructor<>()
      .base_class<PhMaterial3d>()
      .property("baseColor", &PhUnlitMaterial3d::getBaseColor,
                &PhUnlitMaterial3d::setBaseColor)
      .property("colorMap", &PhUnlitMaterial3d::getColorMap,
                &PhUnlitMaterial3d::setColorMap);
}
