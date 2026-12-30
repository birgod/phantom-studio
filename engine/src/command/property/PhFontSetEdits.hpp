#pragma once

#include "reflection/PhApi.hpp"
#include "resource/font/PhFontSetResource.hpp"

#include <memory>
#include <optional>

class PhCommandServer;
class PhObject;
class PhTypeInfo;

// Whether one of these is set in fonts that a PhFontSetResource can have: a
// Text, or a Text 3D.
PH_API bool phHasFontSet(const PhTypeInfo &type);

// Those it is set in, just as its properties are. None of another object.
PH_API std::optional<PhFontSet> phFontSetOf(PhObject &text);

// Has it be set in that alone, in one step to undo: its own fallback font, size
// and offset go, as the set has them.
PH_API void phUseFontSet(PhCommandServer *commands, PhObject &text,
                         const std::shared_ptr<PhFontSetResource> &set);
