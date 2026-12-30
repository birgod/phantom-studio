#include "font/PhFontFallback.hpp"

#include "font/PhFontSystem.hpp"

#include <map>
#include <mutex>
#include <string>
#include <utility>

namespace {

using Face = std::shared_ptr<const PhFontFace>;

struct Found {
  std::mutex mutex;
  uint64_t revision = 0; // of the fonts it was found among
  std::map<std::pair<char32_t, PhFontLook>, Face> faces;
  std::map<std::pair<std::string, int>, Face> open;

  Face faceFor(char32_t letter, const PhFontLook &look) {
    const auto [at, isNew] = faces.try_emplace({letter, look});
    if (!isNew)
      return at->second;
    // Chinese and Japanese letters are of one font as far as it has them.
    // Asked for each of the thousands there are, fontconfig would say the same,
    // and take a second for some hundreds.
    constexpr char32_t kFirst = U'\u3042';
    if (letter >= 0x3000 && letter <= 0x9FFF && letter != kFirst)
      if (const Face usual = faceFor(kFirst, look);
          usual && usual->hasGlyph(letter))
        return at->second = usual;
    const auto info =
        PhFontSystem::findFor(letter, look.weight, look.hasSerifs);
    if (!info)
      return nullptr;
    Face &face = open[{info->file, info->index}];
    if (!face) {
      auto made = std::make_shared<PhFontFace>();
      made->open(info->file, info->index);
      face = std::move(made);
    }
    if (face->hasGlyph(letter))
      at->second = face;
    return at->second;
  }
};

} // namespace

std::shared_ptr<const PhFontFace> phFaceWith(char32_t letter,
                                             const PhFontLook &look) {
  static Found found;
  const std::lock_guard lock(found.mutex);
  if (const uint64_t now = PhFontSystem::revision(); found.revision != now) {
    found.revision = now;
    found.faces.clear();
    found.open.clear();
  }
  return found.faceFor(letter, look);
}
