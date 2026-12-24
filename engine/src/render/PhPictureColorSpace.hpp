#pragma once

#include "reflection/PhApi.hpp"
#include "render/PhColorTransformProvider.hpp"

#include <cstdint>
#include <memory>
#include <string>

class PhImage;
struct PhLightCurve;

// Who manages colour here just now, and with which of its configurations. What
// was worked out under another is to be worked out again.
struct PhColorManagement {
  std::string provider; // empty when nobody does
  uint64_t revision = 0;

  bool operator==(const PhColorManagement &) const = default;
};
PH_API PhColorManagement phColorManagement();

// The colour spaces there are to choose from (PhMeta::OptionsMethod), after
// `none`: what choosing none of them is called.
PH_API std::string phColorSpaceOptions(const std::string &none);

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

struct PhLightCurveRead {
  std::shared_ptr<const PhLightCurve> curve; // null without a colour space
  PhColorManagement management;              // what it was looked up in
  std::string problem;                       // why it came to nothing
};
// A colour space as something the GPU applies to every frame of a movie. Not
// every one can be: see phLightCurveOf. Takes milliseconds.
PH_API PhLightCurveRead phReadLightCurve(const std::string &colorSpace);

// `toLight` over signals of 0 to 1, as a curve for each channel and a matrix.
// Null, with the reason in `error`, for one of another shape: one that looks at
// all three channels (HLG as a display shows it) or has a matrix before its
// curve (film scans).
PH_API std::shared_ptr<const PhLightCurve>
phLightCurveOf(const PhColorConversion &toLight, std::string &error);
