#pragma once

#include "reflection/PhApi.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// One installed font face: a family plus a concrete style and its file.
struct PhFontFaceInfo {
  std::string family; // e.g. "Noto Sans CJK JP"
  std::string style;  // e.g. "Regular", "Bold", "Italic"
  std::string file;   // absolute path to the .ttf/.otf/.ttc
  // Which face of the file, as FreeType counts them: a collection has several,
  // and a variable font one for each of its named styles.
  int index = 0;
  std::string postScriptName; // e.g. "NotoSansCJKjp-Bold"
  int weight = 400;           // 100 to 900, as CSS has it
  bool slanted = false;
  // What the user's language calls the family, where that is something else.
  std::string localFamily;
  bool hasJapanese = false; // all that the language is usually written with

  bool operator==(const PhFontFaceInfo &) const = default;
};

// Enumeration of OS-installed fonts. Backed by fontconfig (the approach Godot
// and Unity use on Linux); the interface is platform-neutral so native backends
// (DirectWrite/CoreText) can replace it later. Backs the PhSystemFontResource
// resource, which references an installed face by family/style.
namespace PhFontSystem {

// All installed font faces, sorted by family then style: as they were when any
// was first asked for, or at the last refresh().
PH_API std::vector<PhFontFaceInfo> listFonts();

// Looks again at what is installed, if a folder of fonts has changed: next to
// nothing where none has, a second or so for a full one that has. True if the
// fonts are others now. Those that were opened stay open: what holds one of
// this computer by its name is to look for it anew
// (phFollowInstalledFonts).
PH_API bool refresh();
// Another number each time it found other fonts.
PH_API uint64_t revision();

// Distinct family names, sorted.
PH_API std::vector<std::string> listFamilies();

// The face of a family (and optional style), or the one fontconfig has in its
// place; none only without any font.
PH_API std::optional<PhFontFaceInfo> faceFor(const std::string &family,
                                             const std::string &style = {});
// The path of its file, or empty if none.
PH_API std::string resolve(const std::string &family,
                           const std::string &style = {});

// The face a document means, which may have been made on another computer: the
// one of this PostScript name, or of the family and style, or else the most
// like it there is. Each may be empty. None only without any font.
PH_API std::optional<PhFontFaceInfo> find(const std::string &postScriptName,
                                          const std::string &family = {},
                                          const std::string &style = {});

// A face that has a letter, for where the one a text is set in has not. The
// characters Chinese, Japanese and Korean share look as in the user's language
// if that is one of them, and else as in Japanese. One with serifs where that
// is wanted and there is one.
PH_API std::optional<PhFontFaceInfo> findFor(char32_t letter, int weight = 400,
                                             bool hasSerifs = false);

// 100 to 900 for what a style calls itself: "Bold", "W3", "DemiBold Italic".
PH_API int weightOf(std::string_view style);

} // namespace PhFontSystem
