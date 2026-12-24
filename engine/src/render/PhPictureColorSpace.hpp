#pragma once

#include "reflection/PhApi.hpp"
#include "render/PhColorTransformProvider.hpp"

#include <cstdint>
#include <memory>
#include <string>

class PhImage;

// Who manages colour here just now, and with which of its configurations. What
// was worked out under another is to be worked out again.
struct PhColorManagement {
  std::string provider; // empty when nobody does
  uint64_t revision = 0;

  bool operator==(const PhColorManagement &) const = default;
};
PH_API PhColorManagement phColorManagement();

struct PhPictureRead {
  std::shared_ptr<PhImage> image; // null when the file cannot be read
  PhColorManagement management;   // what the colour space was looked up in
  // Why the colour space came to nothing; the picture is then as its file says.
  std::string problem;
};
// The picture in a file. `colorSpace` is what its numbers are in, by a name the
// colour configuration knows, whatever the file says of itself: it then comes
// as light (RGBA16F, linear). Empty, as PhReadImage reads it.
PH_API PhPictureRead phReadPicture(const std::string &path,
                                   const std::string &colorSpace);

// The light `picture` stands for (RGBA16F, linear), its numbers turned into it
// by `toLight` and its alpha as it was. Null for pixels that are no plain
// numbers (blocks, YUV).
PH_API std::shared_ptr<PhImage>
phPictureToLight(const PhImage &picture, const PhColorConversion &toLight);
