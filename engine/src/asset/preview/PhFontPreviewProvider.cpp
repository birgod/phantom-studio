#include "asset/preview/PhFontPreviewProvider.hpp"

#include "PhEngine.hpp"
#include "asset/PhAsset.hpp"
#include "asset/PhAssetServer.hpp"
#include "core/PhImage.hpp"
#include "reflection/PhTypeInfo.hpp"
#include "reflection/PhTypeRegistry.hpp"
#include "resource/PhResourceServer.hpp"
#include "resource/font/PhFontResource.hpp"

#include <algorithm>

namespace {

constexpr char32_t kSpecimen[] = U"Ag";
constexpr uint8_t kGlyphGray = 230;

void blitCoverage(PhImage &canvas, const PhImage &coverage, int left, int top) {
  uint8_t *dst = canvas.data();
  const uint8_t *src = coverage.data();
  for (int y = 0; y < coverage.height(); ++y) {
    const int cy = top + y;
    if (cy < 0 || cy >= canvas.height())
      continue;
    for (int x = 0; x < coverage.width(); ++x) {
      const int cx = left + x;
      if (cx < 0 || cx >= canvas.width())
        continue;
      const uint8_t cov = src[y * coverage.width() + x];
      if (cov == 0)
        continue;
      uint8_t *pixel = dst + (cy * canvas.width() + cx) * 4;
      pixel[0] = kGlyphGray;
      pixel[1] = kGlyphGray;
      pixel[2] = kGlyphGray;
      pixel[3] = std::max(pixel[3], cov);
    }
  }
}

std::shared_ptr<PhImage> rasterizeSpecimen(const PhFontFace &font, int size) {
  if (!font.isReady())
    return nullptr;

  const int em = std::max(8, size * 55 / 100);
  float advance = 0.0f;
  for (size_t i = 0; kSpecimen[i]; ++i) {
    if (!font.hasGlyph(kSpecimen[i]))
      return nullptr;
    advance += font.glyphMetrics(kSpecimen[i]).advance;
    if (kSpecimen[i + 1])
      advance += font.kerning(kSpecimen[i], kSpecimen[i + 1]);
  }

  const PhFontMetrics &metrics = font.metrics();
  const float textHeight = (metrics.ascent - metrics.descent) * em;
  const float baselineY = (size - textHeight) / 2.0f + metrics.ascent * em;
  float penX = std::max(0.0f, (size - advance * em) / 2.0f);

  auto canvas = std::make_shared<PhImage>(size, size, PhPixelFormat::RGBA8);
  canvas->fill(0, 0, 0, 0);
  for (size_t i = 0; kSpecimen[i]; ++i) {
    const PhGlyphBitmap glyph = font.glyphBitmap(kSpecimen[i], em);
    if (glyph.image && glyph.image->isValid())
      blitCoverage(*canvas, *glyph.image,
                   static_cast<int>(penX) + glyph.offsetX,
                   static_cast<int>(baselineY) - glyph.offsetY);
    penX += font.glyphMetrics(kSpecimen[i]).advance * em;
    if (kSpecimen[i + 1])
      penX += font.kerning(kSpecimen[i], kSpecimen[i + 1]) * em;
  }
  return canvas;
}

} // namespace

std::shared_ptr<PhImage>
PhFontPreviewProvider::generate(const PhAsset &asset,
                                const std::string &sourcePath, int size) {
  // Resolve the shared, already-configured resource: system fonts store their
  // family/style as instance data (a .res TOML), so the raw source path is not
  // a font face — only the loaded resource knows which face to rasterize.
  auto &engine = PhEngine::getInstance();
  auto *rs = engine.findSubsystem<PhResourceServer>();
  auto *as = engine.findSubsystem<PhAssetServer>();
  if (!rs || !as)
    return nullptr;
  if (!rs->isCreated(asset.id))
    as->openAssetById(asset.id);
  auto font = std::dynamic_pointer_cast<PhFontResource>(rs->getById(asset.id));
  if (!font)
    return nullptr;
  font->load();
  return rasterizeSpecimen(*font->face(), size);
}
