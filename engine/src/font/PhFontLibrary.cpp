#include "font/PhFontLibrary.hpp"

PhFontLibrary &PhFontLibrary::instance() {
  static PhFontLibrary lib;
  return lib;
}

PhFontLibrary::PhFontLibrary() { FT_Init_FreeType(&_ft); }

PhFontLibrary::~PhFontLibrary() {
  if (_ft)
    FT_Done_FreeType(_ft);
}
