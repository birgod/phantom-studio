#include "PhWarpComponent2d.hpp"
#include "PhByteArray.hpp"
#include "PhEngine.hpp"
#include "PhGpuBuffer.hpp"
#include "PhGpuCommandBuffer.hpp"
#include "PhGpuDevice.hpp"
#include "PhGpuPipeline.hpp"
#include "PhGpuSampler.hpp"
#include "PhGpuServer.hpp"
#include "PhGpuShader.hpp"
#include "PhGpuTexture.hpp"
#include "PhImage.hpp"
#include "PhNode2d.hpp"
#include "PhReflection.hpp"
#include "PhResourceRef.hpp"
#include "PhTexture.hpp"
#include <cstring>

namespace {
struct WarpVertex {
  float x, y;
  float u, v;
};
static_assert(sizeof(WarpVertex) == 16);

struct WarpVertUniform {
  float mvp[16];
};
static_assert(sizeof(WarpVertUniform) == 64);

struct WarpFragUniform {
  float tint[4];
  int flags[4]; // flags[0]: hasTexture
};
static_assert(sizeof(WarpFragUniform) == 32);
} // namespace

struct PhWarpComponent2d::Impl {
  PhResourceRef<PhTexture> texture;
  PhColor tint{1.0f, 1.0f, 1.0f, 1.0f};
  bool flipH = false;
  bool flipV = false;
  PhWarp2d warp;
  bool meshDirty = true;

  std::unique_ptr<PhGpuShader> gpuShader;
  std::unique_ptr<PhGpuBuffer> vertexBuffer;
  std::unique_ptr<PhGpuBuffer> indexBuffer;
  std::shared_ptr<PhGpuPipeline> pipeline;
  uint32_t vertexCapacity = 0; // bytes
  uint32_t indexCapacity = 0;  // bytes
  uint32_t indexCount = 0;

  std::unique_ptr<PhGpuTexture> defaultTexture;
  std::unique_ptr<PhGpuSampler> defaultSampler;
};

PhWarpComponent2d::PhWarpComponent2d() : _impl(std::make_unique<Impl>()) {}
PhWarpComponent2d::~PhWarpComponent2d() = default;

void PhWarpComponent2d::setTexture(PhSharedRef<PhTexture> texture) {
  if (_impl->texture.shared() == texture.shared())
    return;
  _impl->texture.set(texture.shared());
  notifyPropertyChanged("texture");
}
PhSharedRef<PhTexture> PhWarpComponent2d::getTexture() const {
  return _impl->texture.shared();
}

void PhWarpComponent2d::setTint(const PhColor &tint) {
  if (_impl->tint == tint)
    return;
  _impl->tint = tint;
  notifyPropertyChanged("tint");
}
PhColor PhWarpComponent2d::getTint() const { return _impl->tint; }

void PhWarpComponent2d::setFlipHorizontal(bool flip) {
  if (_impl->flipH == flip)
    return;
  _impl->flipH = flip;
  _impl->meshDirty = true;
  notifyPropertyChanged("flipHorizontal");
}
bool PhWarpComponent2d::isFlipHorizontal() const { return _impl->flipH; }

void PhWarpComponent2d::setFlipVertical(bool flip) {
  if (_impl->flipV == flip)
    return;
  _impl->flipV = flip;
  _impl->meshDirty = true;
  notifyPropertyChanged("flipVertical");
}
bool PhWarpComponent2d::isFlipVertical() const { return _impl->flipV; }

const PhWarp2d &PhWarpComponent2d::warp() const { return _impl->warp; }
PhWarp2d PhWarpComponent2d::getWarp() const { return _impl->warp; }
void PhWarpComponent2d::setWarp(PhWarp2d warp) {
  _impl->warp = std::move(warp);
  _impl->meshDirty = true;
  notifyPropertyChanged("warp");
}

void PhWarpComponent2d::setWarpMode(PhWarpMode mode) {
  _impl->warp.setMode(mode);
  _impl->meshDirty = true;
  notifyPropertyChanged("warp");
}
void PhWarpComponent2d::setWarpGrid(int cols, int rows) {
  _impl->warp.setGrid(cols, rows);
  _impl->meshDirty = true;
  notifyPropertyChanged("warp");
}
void PhWarpComponent2d::setWarpInterpolation(PhSplineInterpolation interp) {
  _impl->warp.setInterpolation(interp);
  _impl->meshDirty = true;
  notifyPropertyChanged("warp");
}
void PhWarpComponent2d::setControlPoint(int col, int row, const PhVector2f &p) {
  _impl->warp.setControlPoint(col, row, p);
  _impl->meshDirty = true;
  notifyPropertyChanged("warp");
}

PhWarpMode PhWarpComponent2d::getWarpMode() const { return _impl->warp.mode(); }
PhSplineInterpolation PhWarpComponent2d::getWarpInterpolation() const {
  return _impl->warp.interpolation();
}
int PhWarpComponent2d::getGridColumns() const { return _impl->warp.gridCols(); }
int PhWarpComponent2d::getGridRows() const { return _impl->warp.gridRows(); }
void PhWarpComponent2d::setGridColumns(int cols) {
  setWarpGrid(cols, _impl->warp.gridRows());
}
void PhWarpComponent2d::setGridRows(int rows) {
  setWarpGrid(_impl->warp.gridCols(), rows);
}
int PhWarpComponent2d::getTessellation() const {
  return _impl->warp.tessellation();
}
void PhWarpComponent2d::setTessellation(int tessellation) {
  if (_impl->warp.tessellation() == tessellation)
    return;
  _impl->warp.setTessellation(tessellation);
  _impl->meshDirty = true;
  notifyPropertyChanged("warp");
}

bool PhWarpComponent2d::ensureDefaultTexture() {
  if (_impl->defaultTexture && _impl->defaultTexture->isValid())
    return true;

  auto *gs = PhEngine::getInstance().getSubsystem<PhGpuServer>();
  if (!gs || !gs->getDevice())
    return false;
  auto *device = gs->getDevice();

  auto tex = device->newTexture();
  tex->setType(PhGpuTextureType::Texture2D);
  tex->setFormat(PhGpuTextureFormat::RGBA8);
  tex->setUsage(PhGpuTextureUsage::Sampler);
  tex->setSize(1, 1);
  tex->setMipLevels(1);
  if (!tex->create())
    return false;

  PhImage white(1, 1, PhImage::Format::RGBA8);
  white.fill(255, 255, 255, 255);

  auto cmd = device->acquireCommandBuffer();
  if (!cmd)
    return false;
  tex->uploadFromImage(*cmd, white);
  cmd->submit();

  auto sampler = device->newSampler();
  sampler->setMinFilter(PhGpuSamplerFilter::Linear);
  sampler->setMagFilter(PhGpuSamplerFilter::Linear);
  sampler->setAddressModeU(PhGpuSamplerAddressMode::ClampToEdge);
  sampler->setAddressModeV(PhGpuSamplerAddressMode::ClampToEdge);
  sampler->setAddressModeW(PhGpuSamplerAddressMode::ClampToEdge);
  if (!sampler->create())
    return false;

  _impl->defaultTexture = std::move(tex);
  _impl->defaultSampler = std::move(sampler);
  return true;
}

bool PhWarpComponent2d::ensurePipeline() {
  if (_impl->pipeline)
    return true;

  auto *gs = PhEngine::getInstance().getSubsystem<PhGpuServer>();
  if (!gs || !gs->getDevice())
    return false;
  auto *device = gs->getDevice();

  auto shader = device->newShader();
  if (!shader->loadVertexBytecodeFromFile("exe://shader/sprite.vert.spv") ||
      !shader->loadFragmentBytecodeFromFile("exe://shader/sprite.frag.spv")) {
    return false;
  }
  shader->setVertexUniformBufferCount(1);
  shader->setFragmentSamplerCount(1);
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

  PhGpuVertexAttribute uvAttr;
  uvAttr.location = 1;
  uvAttr.binding = 0;
  uvAttr.format = PhGpuVertexFormat::Float2;
  uvAttr.offset = sizeof(float) * 2;
  desc.vertexAttributes.push_back(uvAttr);

  PhGpuVertexBinding vb;
  vb.binding = 0;
  vb.stride = sizeof(WarpVertex);
  vb.inputRate = PhGpuVertexInputRate::Vertex;
  desc.vertexBindings.push_back(vb);

  desc.colorAttachmentFormats.push_back(PhGpuTextureFormat::RGBA8);
  desc.sampleCount = gs->getMsaaSampleCount();
  desc.depthTestEnable = false;
  desc.depthWriteEnable = false;
  desc.depthAttachmentFormat = PhGpuTextureFormat::Unknown;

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

  _impl->gpuShader = std::move(shader);
  _impl->pipeline = std::move(pipeline);
  _impl->meshDirty = true;
  return true;
}

bool PhWarpComponent2d::rebuildMesh() {
  auto *gs = PhEngine::getInstance().getSubsystem<PhGpuServer>();
  if (!gs || !gs->getDevice())
    return false;
  auto *device = gs->getDevice();

  PhWarpMesh mesh = _impl->warp.buildMesh();
  if (mesh.empty())
    return false;

  // Base V is inverted (1 at top) to match the SDL3 GPU bottom-up texture
  // convention, mirroring the sprite renderer; flips toggle each axis.
  std::vector<WarpVertex> vertices(mesh.positions.size());
  for (size_t i = 0; i < mesh.positions.size(); ++i) {
    const PhVector2f &p = mesh.positions[i];
    const PhVector2f &uv = mesh.uvs[i];
    const float u = _impl->flipH ? (1.0f - uv.x()) : uv.x();
    const float v = _impl->flipV ? uv.y() : (1.0f - uv.y());
    vertices[i] = {p.x(), p.y(), u, v};
  }

  const uint32_t vbBytes =
      static_cast<uint32_t>(vertices.size() * sizeof(WarpVertex));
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
      PhByteArray(reinterpret_cast<const uint8_t *>(vertices.data()), vbBytes));
  _impl->indexBuffer->update(PhByteArray(
      reinterpret_cast<const uint8_t *>(mesh.indices.data()), ibBytes));
  _impl->indexCount = static_cast<uint32_t>(mesh.indices.size());
  _impl->meshDirty = false;
  return true;
}

void PhWarpComponent2d::updateTextures() {
  if (_impl->texture)
    _impl->texture->update();
}

bool PhWarpComponent2d::hasLiveContent() const {
  return _impl->texture && _impl->texture->isLive();
}

void PhWarpComponent2d::render2d(PhGpuCommandBuffer &cb,
                                 const PhMatrix4f &ortho) {
  if (!ensurePipeline())
    return;

  auto *node = getNode();
  if (!node)
    return;

  if (_impl->meshDirty || !_impl->vertexBuffer || !_impl->indexBuffer) {
    if (!rebuildMesh())
      return;
  }
  if (_impl->indexCount == 0)
    return;

  PhMatrix4f mvp = ortho * node->getRenderMatrix();

  cb.bindGraphicsPipeline(*_impl->pipeline);
  cb.bindVertexBuffer(0, *_impl->vertexBuffer, 0);
  cb.bindIndexBuffer(*_impl->indexBuffer, 0, false); // 32-bit indices

  WarpVertUniform vert{};
  std::memcpy(vert.mvp, mvp.data(), sizeof(float) * 16);
  cb.pushVertexUniformData(
      0, PhByteArray(reinterpret_cast<const uint8_t *>(&vert), sizeof(vert)));

  PhGpuTexture *bindTex = nullptr;
  PhGpuSampler *bindSampler = nullptr;
  bool hasTexture = false;
  if (_impl->texture) {
    bindTex = _impl->texture->getGpuTexture();
    bindSampler = _impl->texture->getGpuSampler();
    hasTexture =
        bindTex && bindTex->isValid() && bindSampler && bindSampler->isValid();
  }
  if (!hasTexture && ensureDefaultTexture()) {
    bindTex = _impl->defaultTexture.get();
    bindSampler = _impl->defaultSampler.get();
  }
  if (bindTex && bindSampler)
    cb.bindFragmentSampler(0, *bindTex, *bindSampler);

  const float opacity = node->opacity();
  WarpFragUniform frag{};
  frag.tint[0] = _impl->tint.r * opacity;
  frag.tint[1] = _impl->tint.g * opacity;
  frag.tint[2] = _impl->tint.b * opacity;
  frag.tint[3] = _impl->tint.a * opacity;
  frag.flags[0] = hasTexture ? 1 : 0;
  cb.pushFragmentUniformData(
      0, PhByteArray(reinterpret_cast<const uint8_t *>(&frag), sizeof(frag)));

  cb.drawIndexed(_impl->indexCount, 1, 0, 0, 0);
}

void PhWarpComponent2d::onLoad() { _impl->texture.setActive(true); }
void PhWarpComponent2d::onUnload() { _impl->texture.setActive(false); }
void PhWarpComponent2d::onStart() { _impl->meshDirty = true; }

void PhWarpComponent2d::onStop() {
  _impl->pipeline.reset();
  _impl->gpuShader.reset();
  _impl->vertexBuffer.reset();
  _impl->indexBuffer.reset();
  _impl->defaultTexture.reset();
  _impl->defaultSampler.reset();
  _impl->vertexCapacity = 0;
  _impl->indexCapacity = 0;
  _impl->indexCount = 0;
}

PH_REGISTRATION {
  PhType<PhWarpComponent2d>("PhWarpComponent2d")
      .constructor<>()
      .base_class<PhComponent2d>()
      .type_meta("nodePreset", "Warp")
      .type_meta("presetCategory", "2D")
      .property("texture", &PhWarpComponent2d::getTexture,
                &PhWarpComponent2d::setTexture)
      .property(
          "tint", [](const PhWarpComponent2d &w) { return w.getTint(); },
          [](PhWarpComponent2d &w, const PhColor &v) { w.setTint(v); })
      .property(
          "flipHorizontal",
          [](const PhWarpComponent2d &w) { return w.isFlipHorizontal(); },
          [](PhWarpComponent2d &w, bool v) { w.setFlipHorizontal(v); })
      .property(
          "flipVertical",
          [](const PhWarpComponent2d &w) { return w.isFlipVertical(); },
          [](PhWarpComponent2d &w, bool v) { w.setFlipVertical(v); })
      // Flat warp settings shown in the inspector (enum dropdowns / ints). The
      // data lives in the `warp` object below, so these are not serialized.
      .property("warpMode", &PhWarpComponent2d::getWarpMode,
                &PhWarpComponent2d::setWarpMode)
      .property_meta("transient", true)
      .property("interpolation", &PhWarpComponent2d::getWarpInterpolation,
                &PhWarpComponent2d::setWarpInterpolation)
      .property_meta("transient", true)
      .property("gridColumns", &PhWarpComponent2d::getGridColumns,
                &PhWarpComponent2d::setGridColumns)
      .property_meta("transient", true)
      .property_meta("min", 2)
      .property("gridRows", &PhWarpComponent2d::getGridRows,
                &PhWarpComponent2d::setGridRows)
      .property_meta("transient", true)
      .property_meta("min", 2)
      .property("tessellation", &PhWarpComponent2d::getTessellation,
                &PhWarpComponent2d::setTessellation)
      .property_meta("transient", true)
      .property_meta("min", 1)
      // The warp value carries the control grid + persistence; edited via the
      // viewport handles, not a raw inspector row.
      .property("warp", &PhWarpComponent2d::getWarp,
                &PhWarpComponent2d::setWarp)
      .property_meta("editorVisible", false);
}
