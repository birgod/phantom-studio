#include "PhMaskComponent2d.hpp"
#include "PhByteArray.hpp"
#include "PhEngine.hpp"
#include "PhGpuBuffer.hpp"
#include "PhGpuCommandBuffer.hpp"
#include "PhGpuDevice.hpp"
#include "PhGpuPipeline.hpp"
#include "PhGpuServer.hpp"
#include "PhGpuShader.hpp"
#include "PhNode2d.hpp"
#include "PhReflection.hpp"
#include <cstring>
#include <vector>

namespace {
struct ShapeVertex {
  float x, y, a;
};
static_assert(sizeof(ShapeVertex) == 12);

struct VertUniform {
  float mvp[16];
};
struct FragUniform {
  float tint[4];
};
} // namespace

struct PhMaskComponent2d::Impl {
  PhMask2d mask;
  PhColor fillColor{0.0f, 0.0f, 0.0f, 1.0f};
  bool meshDirty = true;

  std::unique_ptr<PhGpuShader> shader;
  std::unique_ptr<PhGpuBuffer> vertexBuffer;
  std::unique_ptr<PhGpuBuffer> indexBuffer;
  std::shared_ptr<PhGpuPipeline> pipeline;
  uint32_t vertexCapacity = 0;
  uint32_t indexCapacity = 0;
  uint32_t indexCount = 0;
};

PhMaskComponent2d::PhMaskComponent2d() : _impl(std::make_unique<Impl>()) {}
PhMaskComponent2d::~PhMaskComponent2d() = default;

const PhMask2d &PhMaskComponent2d::mask() const { return _impl->mask; }
PhMask2d PhMaskComponent2d::getMask() const { return _impl->mask; }
void PhMaskComponent2d::setMask(PhMask2d m) {
  _impl->mask = std::move(m);
  _impl->meshDirty = true;
  notifyPropertyChanged("mask");
}

PhColor PhMaskComponent2d::getFillColor() const { return _impl->fillColor; }
void PhMaskComponent2d::setFillColor(const PhColor &c) {
  if (_impl->fillColor == c)
    return;
  _impl->fillColor = c;
  notifyPropertyChanged("fillColor");
}

PhSplineInterpolation PhMaskComponent2d::getInterpolation() const {
  return _impl->mask.interpolation();
}
void PhMaskComponent2d::setInterpolation(PhSplineInterpolation i) {
  _impl->mask.setInterpolation(i);
  _impl->meshDirty = true;
  notifyPropertyChanged("mask");
}

float PhMaskComponent2d::getFadeWidth() const {
  return _impl->mask.fadeWidth();
}
void PhMaskComponent2d::setFadeWidth(float w) {
  _impl->mask.setFadeWidth(w);
  _impl->meshDirty = true;
  notifyPropertyChanged("mask");
}

bool PhMaskComponent2d::ensurePipeline() {
  if (_impl->pipeline)
    return true;
  auto *gs = PhEngine::getInstance().getSubsystem<PhGpuServer>();
  if (!gs || !gs->getDevice())
    return false;
  auto *device = gs->getDevice();

  auto shader = device->newShader();
  if (!shader->loadVertexBytecodeFromFile("exe://shader/shape2d.vert.spv") ||
      !shader->loadFragmentBytecodeFromFile("exe://shader/shape2d.frag.spv"))
    return false;
  shader->setVertexUniformBufferCount(1);
  shader->setFragmentSamplerCount(0);
  shader->setFragmentUniformBufferCount(1);
  if (!shader->create() || !shader->isValid())
    return false;

  PhGpuGraphicsPipelineDesc desc;
  desc.shader = shader.get();
  desc.topology = PhGpuPrimitiveTopology::TriangleList;

  PhGpuVertexAttribute posAttr;
  posAttr.location = 0;
  posAttr.binding = 0;
  posAttr.format = PhGpuVertexFormat::Float2;
  posAttr.offset = 0;
  desc.vertexAttributes.push_back(posAttr);
  PhGpuVertexAttribute alphaAttr;
  alphaAttr.location = 1;
  alphaAttr.binding = 0;
  alphaAttr.format = PhGpuVertexFormat::Float;
  alphaAttr.offset = sizeof(float) * 2;
  desc.vertexAttributes.push_back(alphaAttr);

  PhGpuVertexBinding vb;
  vb.binding = 0;
  vb.stride = sizeof(ShapeVertex);
  vb.inputRate = PhGpuVertexInputRate::Vertex;
  desc.vertexBindings.push_back(vb);

  desc.colorAttachmentFormats.push_back(PhGpuTextureFormat::RGBA8);
  desc.sampleCount = gs->getMsaaSampleCount();
  desc.depthTestEnable = false;
  desc.depthWriteEnable = false;
  desc.blendEnable = true;
  desc.srcColorBlendFactor = PhGpuBlendFactor::SrcAlpha;
  desc.dstColorBlendFactor = PhGpuBlendFactor::OneMinusSrcAlpha;
  desc.colorBlendOp = PhGpuBlendOp::Add;
  desc.srcAlphaBlendFactor = PhGpuBlendFactor::One;
  desc.dstAlphaBlendFactor = PhGpuBlendFactor::OneMinusSrcAlpha;
  desc.alphaBlendOp = PhGpuBlendOp::Add;

  auto pipeline = device->newPipeline();
  pipeline->setDescriptor(desc);
  if (!pipeline->create())
    return false;

  _impl->shader = std::move(shader);
  _impl->pipeline = std::move(pipeline);
  _impl->meshDirty = true;
  return true;
}

bool PhMaskComponent2d::ensureMesh() {
  if (!_impl->meshDirty && _impl->vertexBuffer && _impl->indexBuffer)
    return _impl->indexCount > 0;

  auto *gs = PhEngine::getInstance().getSubsystem<PhGpuServer>();
  if (!gs || !gs->getDevice())
    return false;
  auto *device = gs->getDevice();

  PhMaskMesh mesh = _impl->mask.buildMesh();
  if (mesh.empty()) {
    _impl->indexCount = 0;
    _impl->meshDirty = false;
    return false;
  }

  std::vector<ShapeVertex> verts(mesh.positions.size());
  for (size_t i = 0; i < mesh.positions.size(); ++i)
    verts[i] = {mesh.positions[i].x(), mesh.positions[i].y(), mesh.alphas[i]};

  const uint32_t vbBytes =
      static_cast<uint32_t>(verts.size() * sizeof(ShapeVertex));
  const uint32_t ibBytes =
      static_cast<uint32_t>(mesh.indices.size() * sizeof(uint32_t));

  if (!_impl->vertexBuffer || vbBytes > _impl->vertexCapacity) {
    auto buf = device->newBuffer();
    buf->setType(PhGpuBufferType::Vertex);
    buf->setUsage(PhGpuBufferUsage::Dynamic);
    buf->setSize(vbBytes);
    if (!buf->create())
      return false;
    _impl->vertexBuffer = std::move(buf);
    _impl->vertexCapacity = vbBytes;
  }
  if (!_impl->indexBuffer || ibBytes > _impl->indexCapacity) {
    auto buf = device->newBuffer();
    buf->setType(PhGpuBufferType::Index);
    buf->setUsage(PhGpuBufferUsage::Dynamic);
    buf->setSize(ibBytes);
    if (!buf->create())
      return false;
    _impl->indexBuffer = std::move(buf);
    _impl->indexCapacity = ibBytes;
  }

  _impl->vertexBuffer->update(
      PhByteArray(reinterpret_cast<const uint8_t *>(verts.data()), vbBytes));
  _impl->indexBuffer->update(PhByteArray(
      reinterpret_cast<const uint8_t *>(mesh.indices.data()), ibBytes));
  _impl->indexCount = static_cast<uint32_t>(mesh.indices.size());
  _impl->meshDirty = false;
  return true;
}

void PhMaskComponent2d::render2d(PhGpuCommandBuffer &cb,
                                 const PhMatrix4f &ortho) {
  if (!ensurePipeline())
    return;
  auto *node = getNode();
  if (!node)
    return;
  if (!ensureMesh() || _impl->indexCount == 0)
    return;

  const PhMatrix4f mvp = ortho * node->getRenderMatrix();
  cb.bindGraphicsPipeline(*_impl->pipeline);
  cb.bindVertexBuffer(0, *_impl->vertexBuffer, 0);
  cb.bindIndexBuffer(*_impl->indexBuffer, 0, false); // 32-bit indices

  VertUniform vert{};
  std::memcpy(vert.mvp, mvp.data(), sizeof(float) * 16);
  cb.pushVertexUniformData(
      0, PhByteArray(reinterpret_cast<const uint8_t *>(&vert), sizeof(vert)));

  const float opacity = node->opacity();
  FragUniform frag{};
  frag.tint[0] = _impl->fillColor.r;
  frag.tint[1] = _impl->fillColor.g;
  frag.tint[2] = _impl->fillColor.b;
  frag.tint[3] = _impl->fillColor.a * opacity;
  cb.pushFragmentUniformData(
      0, PhByteArray(reinterpret_cast<const uint8_t *>(&frag), sizeof(frag)));

  cb.drawIndexed(_impl->indexCount, 1, 0, 0, 0);
}

void PhMaskComponent2d::onStop() {
  _impl->pipeline.reset();
  _impl->shader.reset();
  _impl->vertexBuffer.reset();
  _impl->indexBuffer.reset();
  _impl->vertexCapacity = 0;
  _impl->indexCapacity = 0;
  _impl->indexCount = 0;
  _impl->meshDirty = true;
}

void PhMaskComponent2d::onUnload() {
  _impl->vertexBuffer.reset();
  _impl->indexBuffer.reset();
  _impl->vertexCapacity = 0;
  _impl->indexCapacity = 0;
  _impl->indexCount = 0;
  _impl->meshDirty = true;
}

PH_REGISTRATION {
  PhType<PhMaskComponent2d>("PhMaskComponent2d")
      .constructor<>()
      .base_class<PhComponent2d>()
      .type_meta("nodePreset", "Mask")
      .type_meta("presetCategory", "2D")
      .property("fillColor", &PhMaskComponent2d::getFillColor,
                &PhMaskComponent2d::setFillColor)
      .property("interpolation", &PhMaskComponent2d::getInterpolation,
                &PhMaskComponent2d::setInterpolation)
      .property_meta("transient", true)
      .property("fadeWidth", &PhMaskComponent2d::getFadeWidth,
                &PhMaskComponent2d::setFadeWidth)
      .property_meta("transient", true)
      .property_meta("min", 0)
      // The mask value carries the outline + fade + persistence; edited via the
      // viewport handles, not a raw inspector row.
      .property("mask", &PhMaskComponent2d::getMask, &PhMaskComponent2d::setMask)
      .property_meta("editorVisible", false);
}
