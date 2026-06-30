#include "PhTextRendererComponent2d.hpp"
#include "PhByteArray.hpp"
#include "PhEngine.hpp"
#include "PhFontResource.hpp"
#include "PhGpuBuffer.hpp"
#include "PhGpuCommandBuffer.hpp"
#include "PhGpuDevice.hpp"
#include "PhGpuPipeline.hpp"
#include "PhGpuSampler.hpp"
#include "PhGpuServer.hpp"
#include "PhGpuShader.hpp"
#include "PhGpuTexture.hpp"
#include "PhImage.hpp"
#include "PhImageTextureResource.hpp"
#include "PhNode2d.hpp"
#include "PhReflection.hpp"
#include "PhResourceRef.hpp"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <memory>
#include <unordered_map>
#include <vector>

namespace {

struct TextVertex {
  float x, y, u, v;
};
static_assert(sizeof(TextVertex) == 16);

struct TextVertUniform {
  float mvp[16];
};
static_assert(sizeof(TextVertUniform) == 64);

struct TextFragUniform {
  float tint[4];
};
static_assert(sizeof(TextFragUniform) == 16);

// A glyph rendered to an RGBA8 tile plus its placement and atlas rect.
struct PackedGlyph {
  std::shared_ptr<PhImage> tile; // RGBA8
  int w = 0, h = 0;
  int offsetX = 0, offsetY = 0; // pen/baseline-relative, pixels
  int atlasX = 0, atlasY = 0;
};

// Convert an R8 coverage glyph to an RGBA8 tile (white with coverage in alpha),
// the convention text.frag expects.
std::shared_ptr<PhImage> toRgbaTile(const PhImage &src) {
  int w = src.width(), h = src.height();
  auto out = std::make_shared<PhImage>(w, h, PhImage::Format::RGBA8);
  const uint8_t *s = src.data();
  uint8_t *d = out->data();
  for (int i = 0; i < w * h; ++i) {
    uint8_t *o = d + i * 4;
    o[0] = 255;
    o[1] = 255;
    o[2] = 255;
    o[3] = s[i];
  }
  return out;
}

} // namespace

struct PhTextRendererComponent2d::Impl {
  std::string text;
  int fontSize = 32;
  PhColor color{1.0f, 1.0f, 1.0f, 1.0f};
  PhFontRenderMode mode = PhFontRenderMode::Polygon;
  PhTextAlign align = PhTextAlign::Left;
  float lineSpacing = 1.0f;
  PhTextSizeMode sizeMode = PhTextSizeMode::Content;
  PhTextLayout layout;
  PhVector2f contentSize{0.0f, 0.0f};

  PhResourceRef<PhFontResource> font;
  std::shared_ptr<PhImageTextureResource> atlas;

  std::unique_ptr<PhGpuShader> shader;
  std::unique_ptr<PhGpuBuffer> vertexBuffer;
  std::unique_ptr<PhGpuBuffer> indexBuffer;
  std::shared_ptr<PhGpuPipeline> pipeline; // textured (raster/SDF/MSDF)
  std::unique_ptr<PhGpuShader> polyShader;
  std::shared_ptr<PhGpuPipeline> polyPipeline; // solid triangles (polygon)

  uint32_t indexCount = 0;
  PhObject::PropertyChangeConnectionId nodeSizeConnection = 0;
  bool syncingNodeSize = false;
  bool layoutDirty = true;
  bool dirty = true;
};

PhTextRendererComponent2d::PhTextRendererComponent2d()
    : _impl(std::make_unique<Impl>()) {}

PhTextRendererComponent2d::~PhTextRendererComponent2d() = default;

void PhTextRendererComponent2d::setNode(PhNode2d *node) {
  if (getNode() == node)
    return;

  if (auto *oldNode = getNode(); oldNode && _impl->nodeSizeConnection != 0)
    oldNode->disconnectPropertyChanged(_impl->nodeSizeConnection);
  _impl->nodeSizeConnection = 0;

  PhComponent2d::setNode(node);
  if (!node)
    return;

  _impl->nodeSizeConnection =
      node->onPropertyChanged([this](const PhPropertyChangeEvent &event) {
        if (event.propertyPath != "size" || _impl->syncingNodeSize)
          return;
        if (_impl->sizeMode != PhTextSizeMode::Fixed) {
          _impl->sizeMode = PhTextSizeMode::Fixed;
          notifyPropertyChanged("sizeMode");
        }
        if (updateLayout())
          syncFontSizeToNode();
      });
  if (updateLayout()) {
    syncNodeSize();
    syncFontSizeToNode();
  }
}

void PhTextRendererComponent2d::setText(const std::string &text) {
  if (_impl->text == text)
    return;
  _impl->text = text;
  _impl->layoutDirty = true;
  _impl->dirty = true;
  updateLayout();
  notifyPropertyChanged("text");
}
const std::string &PhTextRendererComponent2d::getText() const {
  return _impl->text;
}

void PhTextRendererComponent2d::setFontSize(int pixelSize) {
  pixelSize = std::max(1, pixelSize);
  if (_impl->fontSize == pixelSize)
    return;
  _impl->fontSize = pixelSize;
  _impl->dirty = true;
  if (updateLayout()) {
    updateContentSize();
    syncNodeSize();
  }
  notifyPropertyChanged("fontSize");
}
int PhTextRendererComponent2d::getFontSize() const { return _impl->fontSize; }

void PhTextRendererComponent2d::setColor(const PhColor &color) {
  if (_impl->color.r == color.r && _impl->color.g == color.g &&
      _impl->color.b == color.b && _impl->color.a == color.a)
    return;
  _impl->color = color;
  notifyPropertyChanged("color");
}
PhColor PhTextRendererComponent2d::getColor() const { return _impl->color; }

void PhTextRendererComponent2d::setRenderMode(PhFontRenderMode mode) {
  if (_impl->mode == mode)
    return;
  _impl->mode = mode;
  _impl->dirty = true;
  notifyPropertyChanged("renderMode");
}
PhFontRenderMode PhTextRendererComponent2d::getRenderMode() const {
  return _impl->mode;
}

void PhTextRendererComponent2d::setAlign(PhTextAlign align) {
  if (_impl->align == align)
    return;
  _impl->align = align;
  _impl->layoutDirty = true;
  _impl->dirty = true;
  updateLayout();
  notifyPropertyChanged("align");
}
PhTextAlign PhTextRendererComponent2d::getAlign() const { return _impl->align; }

void PhTextRendererComponent2d::setLineSpacing(float spacing) {
  spacing = std::max(0.01f, spacing);
  if (std::abs(_impl->lineSpacing - spacing) < 1e-6f)
    return;
  _impl->lineSpacing = spacing;
  _impl->layoutDirty = true;
  _impl->dirty = true;
  updateLayout();
  notifyPropertyChanged("lineSpacing");
}
float PhTextRendererComponent2d::getLineSpacing() const {
  return _impl->lineSpacing;
}

void PhTextRendererComponent2d::setSizeMode(PhTextSizeMode mode) {
  if (_impl->sizeMode == mode)
    return;
  _impl->sizeMode = mode;
  if (mode == PhTextSizeMode::Content) {
    if (_impl->layoutDirty)
      updateLayout();
    else
      syncNodeSize();
  } else if (_impl->layoutDirty) {
    updateLayout();
  } else {
    syncFontSizeToNode();
  }
  notifyPropertyChanged("sizeMode");
}

PhTextSizeMode PhTextRendererComponent2d::getSizeMode() const {
  return _impl->sizeMode;
}

PhVector2f PhTextRendererComponent2d::getContentSize() const {
  return _impl->contentSize;
}

void PhTextRendererComponent2d::setFont(PhSharedRef<PhFontResource> font) {
  if (_impl->font.shared() == font.shared())
    return;
  _impl->font.set(font.shared());
  _impl->layoutDirty = true;
  _impl->dirty = true;
  updateLayout();
  notifyPropertyChanged("font");
}
PhSharedRef<PhFontResource> PhTextRendererComponent2d::getFont() const {
  return _impl->font.shared();
}

void PhTextRendererComponent2d::updateTextures() {}

bool PhTextRendererComponent2d::ensurePipeline() {
  if (_impl->pipeline)
    return true;

  auto *gs = PhEngine::getInstance().getSubsystem<PhGpuServer>();
  if (!gs || !gs->getDevice())
    return false;
  auto *device = gs->getDevice();

  auto shader = device->newShader();
  if (!shader->loadVertexBytecodeFromFile("exe://shader/sprite.vert.spv") ||
      !shader->loadFragmentBytecodeFromFile("exe://shader/text.frag.spv"))
    return false;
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

  PhGpuVertexBinding vbind;
  vbind.binding = 0;
  vbind.stride = sizeof(TextVertex);
  vbind.inputRate = PhGpuVertexInputRate::Vertex;
  desc.vertexBindings.push_back(vbind);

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

  _impl->shader = std::move(shader);
  _impl->pipeline = std::move(pipeline);
  return true;
}

bool PhTextRendererComponent2d::ensurePolyPipeline() {
  if (_impl->polyPipeline)
    return true;

  auto *gs = PhEngine::getInstance().getSubsystem<PhGpuServer>();
  if (!gs || !gs->getDevice())
    return false;
  auto *device = gs->getDevice();

  auto shader = device->newShader();
  if (!shader->loadVertexBytecodeFromFile("exe://shader/text_poly.vert.spv") ||
      !shader->loadFragmentBytecodeFromFile("exe://shader/text_poly.frag.spv"))
    return false;
  shader->setVertexUniformBufferCount(1);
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

  PhGpuVertexBinding vbind;
  vbind.binding = 0;
  vbind.stride = sizeof(float) * 2;
  vbind.inputRate = PhGpuVertexInputRate::Vertex;
  desc.vertexBindings.push_back(vbind);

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

  _impl->polyShader = std::move(shader);
  _impl->polyPipeline = std::move(pipeline);
  return true;
}

bool PhTextRendererComponent2d::updateLayout() {
  if (!_impl->layoutDirty)
    return true;
  if (!_impl->font)
    return false;

  _impl->font->load();
  if (!_impl->font->isFaceReady())
    return false;

  _impl->layout =
      phLayoutText(*_impl->font, _impl->text, _impl->align, _impl->lineSpacing);
  _impl->layoutDirty = false;
  updateContentSize();
  if (_impl->sizeMode == PhTextSizeMode::Content)
    syncNodeSize();
  else
    syncFontSizeToNode();
  return true;
}

void PhTextRendererComponent2d::updateContentSize() {
  const float fontSize = static_cast<float>(_impl->fontSize);
  _impl->contentSize = {
      std::max(0.0f, _impl->layout.width * fontSize),
      std::max(0.0f, _impl->layout.height * fontSize),
  };
}

void PhTextRendererComponent2d::syncNodeSize() {
  auto *node = getNode();
  if (!node || _impl->sizeMode != PhTextSizeMode::Content)
    return;

  const PhVector2f size{std::max(1.0f, _impl->contentSize.x()),
                        std::max(1.0f, _impl->contentSize.y())};
  _impl->syncingNodeSize = true;
  node->setSize(size);
  _impl->syncingNodeSize = false;
}

void PhTextRendererComponent2d::syncFontSizeToNode() {
  auto *node = getNode();
  if (!node || _impl->sizeMode != PhTextSizeMode::Fixed ||
      _impl->layout.glyphs.empty())
    return;

  float fittedSize = std::numeric_limits<float>::max();
  if (_impl->layout.width > 1e-6f)
    fittedSize = std::min(fittedSize, node->size().x() / _impl->layout.width);
  if (_impl->layout.height > 1e-6f)
    fittedSize = std::min(fittedSize, node->size().y() / _impl->layout.height);
  if (!std::isfinite(fittedSize))
    return;

  const int fontSize =
      std::max(1, static_cast<int>(std::floor(fittedSize + 1e-4f)));
  if (_impl->fontSize == fontSize)
    return;

  _impl->fontSize = fontSize;
  _impl->dirty = true;
  updateContentSize();
  notifyPropertyChanged("fontSize");
}

void PhTextRendererComponent2d::rebuild() {
  _impl->indexCount = 0;

  if (!updateLayout())
    return;
  if (_impl->text.empty()) {
    _impl->dirty = false;
    return;
  }

  PhFontResource &font = *_impl->font;
  const PhTextLayout &layout = _impl->layout;
  if (layout.glyphs.empty()) {
    _impl->dirty = false;
    return;
  }

  auto *gs = PhEngine::getInstance().getSubsystem<PhGpuServer>();
  auto *device = gs ? gs->getDevice() : nullptr;
  if (!device)
    return;

  // Polygon mode: solid triangle geometry from each glyph's triangulated mesh.
  if (_impl->mode == PhFontRenderMode::Polygon) {
    std::vector<float> verts; // x, y pairs in local pixels
    std::vector<uint32_t> indices;
    float fs = static_cast<float>(_impl->fontSize);
    for (const PhPositionedGlyph &pg : layout.glyphs) {
      const PhGlyphMesh &mesh = font.glyphMesh(pg.codepoint);
      if (mesh.vertices.empty())
        continue;
      uint32_t base = static_cast<uint32_t>(verts.size() / 2);
      for (const PhVector2f &v : mesh.vertices) {
        verts.push_back((pg.x + v.x()) * fs);
        verts.push_back((pg.y + v.y()) * fs);
      }
      for (uint32_t idx : mesh.indices)
        indices.push_back(base + idx);
    }
    if (indices.empty()) {
      _impl->dirty = false;
      return;
    }

    auto vb = device->newBuffer();
    vb->setType(PhGpuBufferType::Vertex);
    vb->setUsage(PhGpuBufferUsage::Static);
    vb->setSize(verts.size() * sizeof(float));
    if (!vb->create())
      return;
    vb->update(PhByteArray(reinterpret_cast<const uint8_t *>(verts.data()),
                           verts.size() * sizeof(float)));

    auto ib = device->newBuffer();
    ib->setType(PhGpuBufferType::Index);
    ib->setUsage(PhGpuBufferUsage::Static);
    ib->setSize(indices.size() * sizeof(uint32_t));
    if (!ib->create())
      return;
    ib->update(PhByteArray(reinterpret_cast<const uint8_t *>(indices.data()),
                           indices.size() * sizeof(uint32_t)));

    _impl->vertexBuffer = std::move(vb);
    _impl->indexBuffer = std::move(ib);
    _impl->indexCount = static_cast<uint32_t>(indices.size());
    _impl->dirty = false;
    return;
  }

  // Rasterize each unique drawable glyph into an RGBA8 tile.
  std::unordered_map<char32_t, PackedGlyph> glyphs;
  for (const PhPositionedGlyph &pg : layout.glyphs) {
    if (glyphs.count(pg.codepoint))
      continue;
    PhGlyphBitmap bmp = font.glyphBitmap(pg.codepoint, _impl->fontSize);
    if (!bmp.image)
      continue; // whitespace / empty
    PackedGlyph g;
    g.tile = toRgbaTile(*bmp.image);
    g.w = bmp.image->width();
    g.h = bmp.image->height();
    g.offsetX = bmp.offsetX;
    g.offsetY = bmp.offsetY;
    glyphs.emplace(pg.codepoint, std::move(g));
  }
  if (glyphs.empty()) {
    _impl->dirty = false;
    return;
  }

  // Shelf-pack tiles into a single atlas.
  constexpr int pad = 1;
  int atlasW = 128;
  for (auto &[cp, g] : glyphs)
    atlasW = std::max(atlasW, g.w + 2 * pad);
  int penX = pad, penY = pad, rowH = 0;
  for (auto &[cp, g] : glyphs) {
    if (penX + g.w + pad > atlasW) {
      penX = pad;
      penY += rowH + pad;
      rowH = 0;
    }
    g.atlasX = penX;
    g.atlasY = penY;
    penX += g.w + pad;
    rowH = std::max(rowH, g.h);
  }
  int atlasH = penY + rowH + pad;

  PhImage atlasImage(atlasW, atlasH, PhImage::Format::RGBA8);
  atlasImage.fill(0, 0, 0, 0);
  uint8_t *dst = atlasImage.data();
  for (auto &[cp, g] : glyphs) {
    const uint8_t *src = g.tile->data();
    for (int y = 0; y < g.h; ++y)
      std::memcpy(
          dst + ((static_cast<size_t>(g.atlasY + y) * atlasW) + g.atlasX) * 4,
          src + static_cast<size_t>(y) * g.w * 4, static_cast<size_t>(g.w) * 4);
  }

  if (!_impl->atlas)
    _impl->atlas = std::make_shared<PhImageTextureResource>();
  _impl->atlas->setImage(std::make_shared<PhImage>(std::move(atlasImage)));

  // Build glyph quads in local pixel space (Y up, line-0 baseline at y = 0).
  std::vector<TextVertex> verts;
  std::vector<uint16_t> indices;
  float fs = static_cast<float>(_impl->fontSize);
  float fAtlasW = static_cast<float>(atlasW),
        fAtlasH = static_cast<float>(atlasH);
  for (const PhPositionedGlyph &pg : layout.glyphs) {
    auto it = glyphs.find(pg.codepoint);
    if (it == glyphs.end())
      continue;
    const PackedGlyph &g = it->second;

    float left = pg.x * fs + g.offsetX;
    float top = pg.y * fs + g.offsetY;
    float right = left + g.w;
    float bottom = top - g.h;

    float u0 = g.atlasX / fAtlasW;
    float u1 = (g.atlasX + g.w) / fAtlasW;
    float v0 = g.atlasY / fAtlasH;
    float v1 = (g.atlasY + g.h) / fAtlasH;

    uint16_t base = static_cast<uint16_t>(verts.size());
    verts.push_back({left, top, u0, v0});
    verts.push_back({right, top, u1, v0});
    verts.push_back({right, bottom, u1, v1});
    verts.push_back({left, bottom, u0, v1});
    indices.push_back(base + 0);
    indices.push_back(base + 1);
    indices.push_back(base + 2);
    indices.push_back(base + 0);
    indices.push_back(base + 2);
    indices.push_back(base + 3);
  }
  if (indices.empty()) {
    _impl->dirty = false;
    return;
  }

  auto vb = device->newBuffer();
  vb->setType(PhGpuBufferType::Vertex);
  vb->setUsage(PhGpuBufferUsage::Static);
  vb->setSize(verts.size() * sizeof(TextVertex));
  if (!vb->create())
    return;
  vb->update(PhByteArray(reinterpret_cast<const uint8_t *>(verts.data()),
                         verts.size() * sizeof(TextVertex)));

  auto ib = device->newBuffer();
  ib->setType(PhGpuBufferType::Index);
  ib->setUsage(PhGpuBufferUsage::Static);
  ib->setSize(indices.size() * sizeof(uint16_t));
  if (!ib->create())
    return;
  ib->update(PhByteArray(reinterpret_cast<const uint8_t *>(indices.data()),
                         indices.size() * sizeof(uint16_t)));

  _impl->vertexBuffer = std::move(vb);
  _impl->indexBuffer = std::move(ib);
  _impl->indexCount = static_cast<uint32_t>(indices.size());
  _impl->dirty = false;
}

void PhTextRendererComponent2d::render2d(PhGpuCommandBuffer &cb,
                                         const PhMatrix4f &ortho) {
  auto *node = getNode();
  if (!node)
    return;

  if (_impl->layoutDirty)
    updateLayout();
  if (_impl->dirty)
    rebuild();
  if (_impl->indexCount == 0)
    return;

  bool polygon = _impl->mode == PhFontRenderMode::Polygon;
  if (polygon ? !ensurePolyPipeline() : !ensurePipeline())
    return;

  const auto &pivot = node->pivot();
  const float width = _impl->contentSize.x();
  const float height = _impl->contentSize.y();
  const float ascent =
      _impl->font->metrics().ascent * static_cast<float>(_impl->fontSize);
  PhMatrix4f placement = PhMatrix4f::Identity();
  placement(0, 3) = -pivot.x() * width;
  placement(1, 3) = (1.0f - pivot.y()) * height - ascent;
  PhMatrix4f mvp = ortho * node->getWorldMatrix() * placement;
  float opacity = node->opacity();

  if (polygon) {
    cb.bindGraphicsPipeline(*_impl->polyPipeline);
    cb.bindVertexBuffer(0, *_impl->vertexBuffer, 0);
    cb.bindIndexBuffer(*_impl->indexBuffer, 0, false); // 32-bit indices

    TextVertUniform vert{};
    std::memcpy(vert.mvp, mvp.data(), sizeof(float) * 16);
    cb.pushVertexUniformData(
        0, PhByteArray(reinterpret_cast<const uint8_t *>(&vert), sizeof(vert)));

    float tint[4] = {_impl->color.r, _impl->color.g, _impl->color.b,
                     _impl->color.a * opacity};
    cb.pushFragmentUniformData(
        0, PhByteArray(reinterpret_cast<const uint8_t *>(tint), sizeof(tint)));

    cb.drawIndexed(_impl->indexCount, 1, 0, 0, 0);
    return;
  }

  if (!_impl->atlas)
    return;

  PhGpuTexture *tex = _impl->atlas->getGpuTexture();
  PhGpuSampler *sampler = _impl->atlas->getGpuSampler();
  if (!tex || !tex->isValid() || !sampler || !sampler->isValid())
    return;

  cb.bindGraphicsPipeline(*_impl->pipeline);
  cb.bindVertexBuffer(0, *_impl->vertexBuffer, 0);
  cb.bindIndexBuffer(*_impl->indexBuffer, 0, true);

  TextVertUniform vert{};
  std::memcpy(vert.mvp, mvp.data(), sizeof(float) * 16);
  cb.pushVertexUniformData(
      0, PhByteArray(reinterpret_cast<const uint8_t *>(&vert), sizeof(vert)));

  cb.bindFragmentSampler(0, *tex, *sampler);

  TextFragUniform frag{};
  frag.tint[0] = _impl->color.r;
  frag.tint[1] = _impl->color.g;
  frag.tint[2] = _impl->color.b;
  frag.tint[3] = _impl->color.a * opacity;
  cb.pushFragmentUniformData(
      0, PhByteArray(reinterpret_cast<const uint8_t *>(&frag), sizeof(frag)));

  cb.drawIndexed(_impl->indexCount, 1, 0, 0, 0);
}

// The font reference itself is restored by the archive (resource id resolved
// through the resource server); only the enable refcount needs balancing.
void PhTextRendererComponent2d::onLoad() {
  _impl->font.setActive(true);
  _impl->layoutDirty = true;
  _impl->dirty = true;
  updateLayout();
}

void PhTextRendererComponent2d::onUnload() { _impl->font.setActive(false); }

void PhTextRendererComponent2d::onStop() {
  _impl->pipeline.reset();
  _impl->shader.reset();
  _impl->polyPipeline.reset();
  _impl->polyShader.reset();
  _impl->vertexBuffer.reset();
  _impl->indexBuffer.reset();
  _impl->atlas.reset();
  _impl->indexCount = 0;
  _impl->layoutDirty = true;
  _impl->dirty = true;
}

PH_REGISTRATION {
  PhType<PhTextRendererComponent2d>("PhTextRendererComponent2d")
      .constructor<>()
      .base_class<PhComponent2d>()
      .type_meta("nodePreset", "Text")
      .type_meta("presetCategory", "2D")
      .begin_enum<PhTextSizeMode>("TextSizeMode")
      .value("Content", PhTextSizeMode::Content)
      .value("Fixed", PhTextSizeMode::Fixed)
      .end_enum()
      .begin_enum<PhFontRenderMode>("FontRenderMode")
      .value("Raster", PhFontRenderMode::Raster)
      .value("Polygon", PhFontRenderMode::Polygon)
      .end_enum()
      .begin_enum<PhTextAlign>("TextAlign")
      .value("Left", PhTextAlign::Left)
      .value("Center", PhTextAlign::Center)
      .value("Right", PhTextAlign::Right)
      .end_enum()
      .property(
          "sizeMode",
          [](const PhTextRendererComponent2d &t) {
            return static_cast<int>(t.getSizeMode());
          },
          [](PhTextRendererComponent2d &t, int v) {
            t.setSizeMode(static_cast<PhTextSizeMode>(v));
          })
      .property_meta("enum", "TextSizeMode")
      .property("text", &PhTextRendererComponent2d::getText,
                &PhTextRendererComponent2d::setText)
      // Stored as a resource reference (id), resolved on load.
      .property("font", &PhTextRendererComponent2d::getFont,
                &PhTextRendererComponent2d::setFont)
      .property("fontSize", &PhTextRendererComponent2d::getFontSize,
                &PhTextRendererComponent2d::setFontSize)
      .property(
          "color",
          [](const PhTextRendererComponent2d &t) { return t.getColor(); },
          [](PhTextRendererComponent2d &t, const PhColor &v) { t.setColor(v); })
      .property(
          "renderMode",
          [](const PhTextRendererComponent2d &t) {
            return static_cast<int>(t.getRenderMode());
          },
          [](PhTextRendererComponent2d &t, int v) {
            t.setRenderMode(static_cast<PhFontRenderMode>(v));
          })
      .property_meta("enum", "FontRenderMode")
      .property(
          "align",
          [](const PhTextRendererComponent2d &t) {
            return static_cast<int>(t.getAlign());
          },
          [](PhTextRendererComponent2d &t, int v) {
            t.setAlign(static_cast<PhTextAlign>(v));
          })
      .property_meta("enum", "TextAlign")
      .property("lineSpacing", &PhTextRendererComponent2d::getLineSpacing,
                &PhTextRendererComponent2d::setLineSpacing)
      .readonly_property("contentSize",
                         &PhTextRendererComponent2d::getContentSize)
      .property_meta("editorVisible", false)
      .property_meta("transient", true);
}
