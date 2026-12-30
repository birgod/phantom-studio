#pragma once

#include "font/PhFontFace.hpp"
#include "reflection/PhApi.hpp"

#include <memory>

// The face of this computer that a letter is taken from where the font a text
// is set in has not got it: one that goes with that, as heavy and with serifs
// or without. Null where no font has it. The same face each time, until other
// fonts are installed (PhFontSystem::revision). Any thread.
PH_API std::shared_ptr<const PhFontFace> phFaceWith(char32_t letter,
                                                    const PhFontLook &look);

// The face of this computer for what nobody chose a font for: one that has
// Japanese too, if there is any. Null when it has none. Any thread.
PH_API std::shared_ptr<const PhFontFace> phUsualFace();
