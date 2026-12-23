#pragma once

#include "core/PhVectorPicture.hpp"
#include "reflection/PhApi.hpp"

#include <memory>
#include <string>
#include <string_view>
#include <vector>

class PhImage;

// SVG files. Shapes, lines, their gradients and what is used again (<use>), in
// the styles that drawing programs and icon sets write. Not text, pictures
// within, patterns, clipping, masks and filters: those are left out, and said
// to be.
namespace PhSvg {

struct PH_API Result {
  // Null where it could not be read, and `error` says why.
  std::shared_ptr<const PhVectorPicture> picture;
  std::string error;
  // What the file has that is not in the picture, in words ("text").
  std::vector<std::string> leftOut;
};
PH_API Result read(std::string_view text);

// As pixels (RGBA8), no larger than `size` either way: for a thumbnail. Null
// where it could not be read.
PH_API std::shared_ptr<PhImage> image(std::string_view text, int size);

} // namespace PhSvg
