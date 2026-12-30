#include "font/PhFontFallback.hpp"

#include "font/PhFontSystem.hpp"

#include <algorithm>
#include <map>
#include <mutex>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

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

std::shared_ptr<const PhFontFace> phUsualFace() {
  // Looked for once: listing what is installed takes a while.
  static const std::shared_ptr<const PhFontFace> found =
      []() -> std::shared_ptr<const PhFontFace> {
    const std::vector<std::string> installed = PhFontSystem::listFamilies();
    // One that also has Japanese, which a person may well type into a field;
    // then whatever there is. A family goes by the name its file has first,
    // which on a Mac is in Japanese for the Japanese ones.
    struct Family {
      const char *name;
      const char *style = "";
    };
    for (const bool japanese : {true, false})
      for (const Family &family :
           {Family{"ヒラギノ角ゴシック", "W3"}, Family{"Hiragino Sans", "W3"},
            Family{"Yu Gothic UI"}, Family{"Noto Sans CJK JP"},
            Family{"Noto Sans"}, Family{"Segoe UI"}, Family{"DejaVu Sans"},
            Family{"Arial"}, Family{"sans-serif"}}) {
        // One that is not installed is not to be stood in for by another; that
        // is for the last of them.
        const std::string_view name = family.name;
        if (name != "sans-serif" &&
            !std::ranges::binary_search(installed, name))
          continue;
        const std::string file =
            PhFontSystem::resolve(family.name, family.style);
        if (file.empty())
          continue;
        auto face = std::make_shared<PhFontFace>();
        if (face->open(file) && face->hasGlyph(U'A') && face->hasGlyph(U'0') &&
            (!japanese || (face->hasGlyph(U'あ') && face->hasGlyph(U'夜'))))
          return face;
      }
    return nullptr;
  }();
  return found;
}
