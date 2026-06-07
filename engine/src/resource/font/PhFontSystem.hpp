#pragma once

#include "PhApi.hpp"
#include <string>
#include <vector>

// One installed font face: a family plus a concrete style and its file.
struct PhSystemFont {
  std::string family; // e.g. "Noto Sans CJK JP"
  std::string style;  // e.g. "Regular", "Bold", "Italic"
  std::string file;   // absolute path to the .ttf/.otf/.ttc
};

// Enumeration of OS-installed fonts. Backed by fontconfig (the approach Godot and
// Unity use on Linux); the interface is platform-neutral so native backends
// (DirectWrite/CoreText) can replace it later. Used by the editor to let users
// pick a system font and import it as a project asset.
namespace PhFontSystem {

// All installed font faces, sorted by family then style. Results are cached.
PH_API const std::vector<PhSystemFont> &listFonts();

// Distinct family names, sorted.
PH_API std::vector<std::string> listFamilies();

// Resolve a family (and optional style) to a font file path, or empty if none.
PH_API std::string resolve(const std::string &family,
                           const std::string &style = {});

} // namespace PhFontSystem
