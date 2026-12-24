#pragma once

#include "core/PhVectorDocument.hpp"
#include "core/PhVectorPicture.hpp"
#include "reflection/PhApi.hpp"

#include <memory>
#include <string>
#include <string_view>
#include <vector>

// SVG files. Shapes, lines, their gradients, what is used again (<use>), what
// is cut out, masked and blurred, in the styles that drawing programs and icon
// sets write. Not text, pictures within, patterns and other filters: those are
// left out, and said to be.
namespace PhSvg {

struct PH_API Result {
  // Null where it could not be read, and `error` says why.
  std::shared_ptr<const PhVectorDocument> document;
  std::string error;
  // What the file has that is not in the document, in words ("text").
  std::vector<std::string> leftOut;
  // What the document has that its picture() does not show: "masks", "blur".
  std::vector<std::string> notInPicture;
};
PH_API Result read(std::string_view text);

} // namespace PhSvg
