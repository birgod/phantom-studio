#pragma once

#include <string>

namespace tvg {
class Text;
}

// What the texts of a Lottie file are set in: the engine reads all fonts for
// ThorVG, by FreeType. Not part of the API: only PhLottie.cpp includes it.
namespace PhLottieFonts {

// Once, before ThorVG loads anything.
void install();

// Sets a text in the installed font nearest to what a file calls it (one name,
// family and style to a line), or in one the file brings along. A letter the
// font has not comes from another one that has it. False without any font.
bool setFont(tvg::Text &text, const std::string &description);
bool setFontFile(tvg::Text &text, const std::string &path);

} // namespace PhLottieFonts
