#include "PhTextRendererComponent2d.hpp"
#include "PhAssetServer.hpp"
#include "PhByteArray.hpp"
#include "PhEngine.hpp"
#include "PhGpuBuffer.hpp"
#include "PhGpuCommandBuffer.hpp"
#include "PhGpuDevice.hpp"
#include "PhGpuPipeline.hpp"
#include "PhGpuSampler.hpp"
#include "PhGpuShader.hpp"
#include "PhGpuTexture.hpp"
#include "PhGraphicsServer.hpp"
#include "PhImage.hpp"
#include "PhImageTexture.hpp"
#include "PhNode2d.hpp"
#include "PhReflection.hpp"
#include "PhResourceServer.hpp"
#include <algorithm>
#include <cstring>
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
  int flags[4];   // flags[0]: 0 raster / 1 sdf / 2 msdf
  float params[4]; // params[0]: distance-field range in texels
};
static_assert(sizeof(TextFragUniform) == 48);

// A glyph rendered to an RGBA8 tile plus its placement and atlas rect.
struct PackedGlyph {
  std::shared_ptr<PhImage> tile; // RGBA8
  int w = 0, h = 0;
  int offsetX = 0, offsetY = 0; // pen/baseline-relative, pixels
  int atlasX = 0, atlasY = 0;
};

// Convert a glyph bitmap to an RGBA8 tile in the convention text.frag expects:
// raster -> coverage in alpha; SDF -> distance in rgb; MSDF -> msdf in rgb.
std::shared_ptr<PhImage> toRgbaTile(const PhImage &src, PhFontRenderMode mode) {
  int w = src.width(), h = src.height();
  auto out = std::make_shared<PhImage>(w, h, PhImage::Format::RGBA8);
  const uint8_t *s = src.data();
  uint8_t *d = out->data();
  for (int i = 0; i < w * h; ++i) {
    uint8_t *o = d + i * 4;
    if (mode == PhFontRenderMode::Raster) {
      o[0] = 255;
      o[1] = 255;
      o[2] = 255;
      o[3] = s[i];
    } else if (mode == PhFontRenderMode::MSDF) {
      o[0] = s[i * 3 + 0];
      o[1] = s[i * 3 + 1];
      o[2] = s[i * 3 + 2];
      o[3] = 255;
    } else { // SDF
      o[0] = o[1] = o[2] = s[i];
      o[3] = 255;
    }
  }
  return out;
}

} // namespace

struct PhTextRendererComponent2d::Impl {
  std::string text;
  std::string fontAssetPath;
  int fontSize = 32;
  PhColor color{1.0f, 1.0f, 1.0f, 1.0f};
  PhFontRenderMode mode = PhFontRenderMode::MSDF;
  PhTextAlign align = PhTextAlign::Left;
  float pxRange = 4.0f;
  float lineSpacing = 1.0f;

  std::shared_ptr<PhFont> font;
  std::shared_ptr<PhImageTexture> atlas;

  std::unique_ptr<PhGpuShader> shader;
  std::unique_ptr<PhGpuBuffer> vertexBuffer;
  std::unique_ptr<PhGpuBuffer> indexBuffer;
  std::shared_ptr<PhGpuPipeline> pipeline;     // textured (raster/SDF/MSDF)
  std::unique_ptr<PhGpuShader> polyShader;
  std::shared_ptr<PhGpuPipeline> polyPipeline; // solid triangles (polygon)

  uint32_t indexCount = 0;
  bool dirty = true;
};

PhTextRendererComponent2d::PhTextRendererComponent2d()
    : _impl(std::make_unique<Impl>()) {}

PhTextRendererComponent2d::~PhTextRendererComponent2d() = default;

void PhTextRendererComponent2d::setText(const std::string &text) {
  _impl->text = text;
  _impl->dirty = true;
}
const std::string &PhTextRendererComponent2d::getText() const {
  return _impl->text;
}

void PhTextRendererComponent2d::setFontAssetPath(const std::string &path) {
  _impl->fontAssetPath = path;
}
const std::string &PhTextRendererComponent2d::getFontAssetPath() const {
  return _impl->fontAssetPath;
}

void PhTextRendererComponent2d::setFontSize(int pixelSize) {
  _impl->fontSize = std::max(1, pixelSize);
  _impl->dirty = true;
}
int PhTextRendererComponent2d::getFontSize() const { return _impl->fontSize; }

void PhTextRendererComponent2d::setColor(const PhColor &color) {
  _impl->color = color;
}
PhColor PhTextRendererComponent2d::getColor() const { return _impl->color; }

void PhTextRendererComponent2d::setRenderMode(PhFontRenderMode mode) {
  _impl->mode = mode;
  _impl->dirty = true;
}
PhFontRenderMode PhTextRendererComponent2d::getRenderMode() const {
  return _impl->mode;
}

void PhTextRendererComponent2d::setAlign(PhTextAlign align) {
  _impl->align = align;
  _impl->dirty = true;
}
PhTextAlign PhTextRendererComponent2d::getAlign() const { return _impl->align; }

void PhTextRendererComponent2d::setPxRange(float pxRange) {
  _impl->pxRange = std::max(1.0f, pxRange);
  _impl->dirty = true;
}
float PhTextRendererComponent2d::getPxRange() const { return _impl->pxRange; }

void PhTextRendererComponent2d::setLineSpacing(float spacing) {
  _impl->lineSpacing = spacing;
  _impl->dirty = true;
}
float PhTextRendererComponent2d::getLineSpacing() const {
  return _impl->lineSpacing;
}

void PhTextRendererComponent2d::setFont(std::shared_ptr<PhFont> font) {
  if (_impl->font)
    _impl->font->disabled();
  _impl->font = std::move(font);
  if (_impl->font)
    _impl->font->enabled();
  _impl->dirty = true;
}
std::shared_ptr<PhFont> PhTextRendererComponent2d::getFont() const {
  return _impl->font;
}

void PhTextRendererComponent2d::updateTextures() {}

bool PhTextRendererComponent2d::ensurePipeline() {
  if (_impl->pipeline)
    return true;

  auto *gs = PhEngine::getInstance().getSubsystem<PhGraphicsServer>();
  if (!gs || !gs->getDevice())
    return false;
  auto *device = gs->getDevice();

  auto shader = device->newShader();
  if (!shader->loadVertexSpirvFromFile("exe://shader/sprite.vert.spv") ||
      !shader->loadFragmentSpirvFromFile("exe://shader/text.frag.spv"))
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

  auto *gs = PhEngine::getInstance().getSubsystem<PhGraphicsServer>();
  if (!gs || !gs->getDevice())
    return false;
  auto *device = gs->getDevice();

  auto shader = device->newShader();
  if (!shader->loadVertexSpirvFromFile("exe://shader/text_poly.vert.spv") ||
      !shader->loadFragmentSpirvFromFile("exe://shader/text_poly.frag.spv"))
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

void PhTextRendererComponent2d::rebuild() {
  _impl->indexCount = 0;

  if (_impl->text.empty()) {
    _impl->dirty = false;
    return;
  }
  if (!_impl->font || !_impl->font->isFaceReady())
    return; // retry once the font is ready

  PhFont &font = *_impl->font;
  PhTextLayout layout =
      phLayoutText(font, _impl->text, _impl->align, _impl->lineSpacing);
  if (layout.glyphs.empty()) {
    _impl->dirty = false;
    return;
  }

  auto *gs = PhEngine::getInstance().getSubsystem<PhGraphicsServer>();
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
    PhGlyphBitmap bmp =
        font.glyphBitmap(pg.codepoint, _impl->fontSize, _impl->mode,
                         _impl->pxRange);
    if (!bmp.image)
      continue; // whitespace / empty
    PackedGlyph g;
    g.tile = toRgbaTile(*bmp.image, _impl->mode);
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
      std::memcpy(dst + ((static_cast<size_t>(g.atlasY + y) * atlasW) +
                         g.atlasX) * 4,
                  src + static_cast<size_t>(y) * g.w * 4,
                  static_cast<size_t>(g.w) * 4);
  }

  if (!_impl->atlas)
    _impl->atlas = std::make_shared<PhImageTexture>();
  _impl->atlas->setImage(
      std::make_shared<PhImage>(std::move(atlasImage)));

  // Build glyph quads in local pixel space (Y up, line-0 baseline at y = 0).
  std::vector<TextVertex> verts;
  std::vector<uint16_t> indices;
  float fs = static_cast<float>(_impl->fontSize);
  float fAtlasW = static_cast<float>(atlasW), fAtlasH = static_cast<float>(atlasH);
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

  bool polygon = _impl->mode == PhFontRenderMode::Polygon;
  if (polygon ? !ensurePolyPipeline() : !ensurePipeline())
    return;

  if (_impl->dirty)
    rebuild();
  if (_impl->indexCount == 0)
    return;

  // Text uses fontSize for sizing; node size (sprite quad scale) does not
  // apply, so use the world matrix (position/rotation/scale) directly.
  PhMatrix4f mvp = ortho * node->getWorldMatrix();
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
  frag.flags[0] = static_cast<int>(_impl->mode);
  frag.params[0] = _impl->pxRange;
  cb.pushFragmentUniformData(
      0, PhByteArray(reinterpret_cast<const uint8_t *>(&frag), sizeof(frag)));

  cb.drawIndexed(_impl->indexCount, 1, 0, 0, 0);
}

void PhTextRendererComponent2d::onLoad() {
  if (!_impl->font && !_impl->fontAssetPath.empty()) {
    auto *as = PhEngine::getInstance().getSubsystem<PhAssetServer>();
    auto *rs = PhEngine::getInstance().getSubsystem<PhResourceServer>();
    if (as && rs) {
      if (const PhAsset *asset = as->getByPath(_impl->fontAssetPath)) {
        if (as->openAsset(_impl->fontAssetPath, rs)) {
          if (auto font =
                  std::dynamic_pointer_cast<PhFont>(rs->getById(asset->id)))
            _impl->font = font;
        }
      }
    }
  }
  if (_impl->font) {
    _impl->font->enabled();
    _impl->dirty = true;
  }
}

void PhTextRendererComponent2d::onUnload() {
  if (_impl->font)
    _impl->font->disabled();
}

void PhTextRendererComponent2d::onStop() {
  _impl->pipeline.reset();
  _impl->shader.reset();
  _impl->polyPipeline.reset();
  _impl->polyShader.reset();
  _impl->vertexBuffer.reset();
  _impl->indexBuffer.reset();
  _impl->atlas.reset();
  _impl->indexCount = 0;
  _impl->dirty = true;
}

PH_REGISTRATION {
  PhType<PhTextRendererComponent2d>("PhTextRendererComponent2d")
      .constructor<>()
      .base_class<PhComponent2d>()
      .type_meta("nodePreset", "Text")
      .type_meta("presetCategory", "2D")
      .begin_enum<PhFontRenderMode>("FontRenderMode")
      .value("Raster", PhFontRenderMode::Raster)
      .value("SDF", PhFontRenderMode::SDF)
      .value("MSDF", PhFontRenderMode::MSDF)
      .end_enum()
      .begin_enum<PhTextAlign>("TextAlign")
      .value("Left", PhTextAlign::Left)
      .value("Center", PhTextAlign::Center)
      .value("Right", PhTextAlign::Right)
      .end_enum()
      .property("text", &PhTextRendererComponent2d::getText,
                &PhTextRendererComponent2d::setText)
      .property("fontAssetPath", &PhTextRendererComponent2d::getFontAssetPath,
                &PhTextRendererComponent2d::setFontAssetPath)
      .property_meta("editorVisible", false)
      .property("fontSize", &PhTextRendererComponent2d::getFontSize,
                &PhTextRendererComponent2d::setFontSize)
      .property(
          "color",
          [](const PhTextRendererComponent2d &t) { return t.getColor(); },
          [](PhTextRendererComponent2d &t, const PhColor &v) {
            t.setColor(v);
          })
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
      .property("pxRange", &PhTextRendererComponent2d::getPxRange,
                &PhTextRendererComponent2d::setPxRange)
      .property("lineSpacing", &PhTextRendererComponent2d::getLineSpacing,
                &PhTextRendererComponent2d::setLineSpacing);
}
