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
#include <cmath>
#include <string_view>
#include <vector>

namespace {

constexpr char32_t kSpecimen[] = U"Ag";
// With another font for the letters the first has not.
constexpr char32_t kWithFallback[] = U"Aあ";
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

std::shared_ptr<PhImage> rasterizeSpecimen(const PhFontChoice &choice,
                                           int size) {
  if (!choice.face || !choice.face->isReady())
    return nullptr;
  const PhFontFace &font = *choice.face;
  const bool hasFallback = choice.fallback && !font.hasGlyph(U'あ') &&
                           choice.fallback->hasGlyph(U'あ');
  const std::u32string_view letters = hasFallback ? kWithFallback : kSpecimen;

  const int em = std::max(8, size * 55 / 100);
  struct Letter {
    const PhFontFace *face;
    int em;
    float up; // in pixels
    float advance;
  };
  std::vector<Letter> placed;
  float width = 0.0f;
  for (size_t i = 0; i < letters.size(); ++i) {
    const bool isOwn = font.hasGlyph(letters[i]);
    if (!isOwn && !hasFallback)
      return nullptr;
    Letter letter{&font, em, 0.0f, 0.0f};
    if (!isOwn)
      letter = {choice.fallback.get(),
                std::max(1, static_cast<int>(std::lround(
                                static_cast<float>(em) * choice.fallbackSize))),
                choice.fallbackOffset * static_cast<float>(em), 0.0f};
    letter.advance = letter.face->glyphMetrics(letters[i]).advance *
                     static_cast<float>(letter.em);
    if (isOwn && i + 1 < letters.size())
      letter.advance +=
          font.kerning(letters[i], letters[i + 1]) * static_cast<float>(em);
    width += letter.advance;
    placed.push_back(letter);
  }

  const PhFontMetrics &metrics = font.metrics();
  const float textHeight = (metrics.ascent - metrics.descent) * em;
  const float baselineY = (size - textHeight) / 2.0f + metrics.ascent * em;
  float penX = std::max(0.0f, (size - width) / 2.0f);

  auto canvas = std::make_shared<PhImage>(size, size, PhPixelFormat::RGBA8);
  canvas->fill(0, 0, 0, 0);
  for (size_t i = 0; i < letters.size(); ++i) {
    const Letter &letter = placed[i];
    const PhGlyphBitmap glyph = letter.face->glyphBitmap(letters[i], letter.em);
    if (glyph.image && glyph.image->isValid())
      blitCoverage(*canvas, *glyph.image,
                   static_cast<int>(penX) + glyph.offsetX,
                   static_cast<int>(baselineY - letter.up) - glyph.offsetY);
    penX += letter.advance;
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
  auto &engine = PhEngine::instance();
  auto *rs = engine.findSubsystem<PhResourceServer>();
  auto *as = engine.findSubsystem<PhAssetServer>();
  if (!rs || !as)
    return nullptr;
  if (!rs->isCreated(asset.id))
    as->openAssetById(asset.id);
  auto font = std::dynamic_pointer_cast<PhFontResource>(rs->findById(asset.id));
  if (!font)
    return nullptr;
  font->load();
  return rasterizeSpecimen(font->choice(), size);
}
