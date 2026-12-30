#pragma once

#include "core/PhColor.hpp"
#include "font/PhFontChoice.hpp"
#include "reflection/PhApi.hpp"

#include <memory>
#include <string>

class PhImage;

// A few words in a font, to see by what it is like: `pixels` high letters in
// `color` on nothing, as a Text has them, what the font has not in what goes
// with it. As wide as they are and as high as a line, or more where a letter
// goes beyond that. Null without a font that is ready, and for nothing to see.
PH_API std::shared_ptr<PhImage> phFontSample(const PhFontChoice &font,
                                             const std::string &text,
                                             int pixels, const PhColor &color);
