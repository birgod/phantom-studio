#pragma once

#include "animation/PhTimeline.hpp"
#include "core/PhColor.hpp"
#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"
#include "reflection/PhVariant.hpp"
#include "scene/composite/PhShapeLayers.hpp"
#include "serialization/PhArchive.hpp"

#include <map>
#include <string>
#include <string_view>

// Layers that move as a Lottie animation does, made of what a person edits: as
// PhShapeLayers has them, a Text for each of its texts, and a timeline with the
// keys of the file, eased as they are there.
//
// A layer of the file is a layer, and so are its groups where they are more
// than one shape. One that is moved by another lies in it as long as nothing is
// drawn between them that does not: else it lies in a layer of its own that
// moves the same.
//
// Their fonts are of nobody yet: PhSystemFontResource of an installed one, the
// most like it where the one it names is not, or PhFileFontResource of one that
// came with the file. One in the file itself is written to cache://.
namespace PhLottieLayers {

struct How {
  // Of the layer it comes to lie in, in pixels: all of it is stretched over
  // that.
  PhVector2f size{0.0f, 0.0f};
  PhVector2f pivot{0.5f, 0.5f};
  PhColor tint{1.0f, 1.0f, 1.0f, 1.0f};
  // Where the file is, and its fonts beside it. Without, those are not found.
  std::string folder;
  // In place of the file's own (PhLottie::setValues).
  std::map<std::string, PhVariant> values;
  PhArchive theme;
  // The moment the layers are left at, in seconds.
  double at = 0.0;
};

struct Made : PhShapeLayers::Made {
  PhTimeline timeline; // without tracks where nothing moves
};
PH_API Made make(std::string_view json, const How &how);

} // namespace PhLottieLayers
