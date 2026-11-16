#pragma once

#include "reflection/PhApi.hpp"

#include <string>
#include <vector>

// One installed font face: a family plus a concrete style and its file.
struct PhFontFaceInfo {
  std::string family; // e.g. "Noto Sans CJK JP"
  std::string style;  // e.g. "Regular", "Bold", "Italic"
  std::string file;   // absolute path to the .ttf/.otf/.ttc
};

// Enumeration of OS-installed fonts. Backed by fontconfig (the approach Godot
// and Unity use on Linux); the interface is platform-neutral so native backends
// (DirectWrite/CoreText) can replace it later. Backs the PhSystemFontResource
// resource, which references an installed face by family/style.
namespace PhFontSystem {

// Warm up fontconfig once, quietly. The Conan-bundled fontconfig is older than
// the host's /etc/fonts and chatters version-skew warnings while parsing it; we
// silence them here so the cached config is reused (e.g. by Qt) without noise.
// Call before any other library initializes fontconfig.
PH_API void initialize();

// All installed font faces, sorted by family then style. Results are cached.
PH_API const std::vector<PhFontFaceInfo> &listFonts();

// Distinct family names, sorted.
PH_API std::vector<std::string> listFamilies();

// Resolve a family (and optional style) to a font file path, or empty if none.
PH_API std::string resolve(const std::string &family,
                           const std::string &style = {});

} // namespace PhFontSystem
