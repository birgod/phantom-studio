#include "asset/preview/PhFontPreviewProvider.hpp"

#include "PhEngine.hpp"
#include "asset/PhAsset.hpp"
#include "asset/PhAssetServer.hpp"
#include "core/PhColor.hpp"
#include "core/PhImage.hpp"
#include "font/PhFontSample.hpp"
#include "reflection/PhTypeInfo.hpp"
#include "reflection/PhTypeRegistry.hpp"
#include "resource/PhResourceServer.hpp"
#include "resource/font/PhFontResource.hpp"

#include <algorithm>
#include <cstddef>
#include <memory>

namespace {

// "Ag", or a letter of either font where another has the Japanese.
std::shared_ptr<PhImage> specimenOf(const PhFontChoice &font, int size) {
  if (!font.isReady())
    return nullptr;
  const auto has = [](const std::shared_ptr<const PhFontFace> &face,
                      char32_t letter) {
    return face && face->hasGlyph(letter);
  };
  const bool hasOther = !has(font.face, U'あ') && has(font.fallback, U'あ');
  if (!hasOther && (!has(font.face, U'A') || !has(font.face, U'g')))
    return nullptr;
  const auto letters =
      phFontSample(font, hasOther ? "Aあ" : "Ag", std::max(8, size * 55 / 100),
                   PhColor(0.9f, 0.9f, 0.9f));
  if (!letters)
    return nullptr;

  // In the middle; what there is no room for is cut off.
  auto canvas = std::make_shared<PhImage>(size, size, PhPixelFormat::RGBA8);
  canvas->fill(0, 0, 0, 0);
  const int left = std::max(0, (size - letters->width()) / 2);
  const int top = (size - letters->height()) / 2;
  for (int y = std::max(0, -top); y < std::min(letters->height(), size - top);
       ++y)
    std::copy_n(
        letters->data() + static_cast<size_t>(y) * letters->width() * 4,
        static_cast<size_t>(std::min(letters->width(), size - left)) * 4,
        canvas->data() + (static_cast<size_t>(y + top) * size + left) * 4);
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
  return specimenOf(font->choice(), size);
}
