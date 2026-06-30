#pragma once

#include <ft2build.h>
#include FT_FREETYPE_H
#include <mutex>

// Process-global FreeType handle. FreeType is not reentrant for face creation,
// so FT_New_*_Face must be serialized on a single shared FT_Library. Glyph slot
// access on a given FT_Face is guarded per-PhFontResource instead.
//
// This is intentionally a small internal singleton, not a PhSubsystem. Promote
// to a PhFontServer only if cross-font concerns appear (shared glyph atlas,
// fallback chains, shaping cache). The pimpl in PhFontResource makes that
// non-breaking.
class PhFontLibrary {
public:
  static PhFontLibrary &instance();

  FT_Library handle() const { return _ft; }
  std::mutex &mutex() { return _mutex; }

  PhFontLibrary(const PhFontLibrary &) = delete;
  PhFontLibrary &operator=(const PhFontLibrary &) = delete;

private:
  PhFontLibrary();
  ~PhFontLibrary();

  FT_Library _ft = nullptr;
  std::mutex _mutex;
};
