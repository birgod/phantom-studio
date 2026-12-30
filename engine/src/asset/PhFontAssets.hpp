#pragma once

#include "reflection/PhApi.hpp"

#include <memory>
#include <string>

class PhAssetServer;
class PhFontResource;
class PhFontSetResource;
struct PhFontSet;

// The asset of the project that is the same font as `font`, which is of no
// project: one that is there already, or a new one in assets://Fonts. The file
// of a PhFileFontResource is copied there; of a PhSystemFontResource only its
// name is kept. `font` itself where it is an asset already, and null where none
// can be made.
//
// On the thread the assets are changed on, or while that one waits.
PH_API std::shared_ptr<PhFontResource>
phFontAssetOf(PhAssetServer &assets,
              const std::shared_ptr<PhFontResource> &font);

// Has the FontSetResource at that path be `set`, with its fonts as assets of
// the project and no set among them, and saves it. Null where that fails.
PH_API std::shared_ptr<PhFontSetResource>
phKeepFontSet(PhAssetServer &assets, const std::string &path, PhFontSet set);
