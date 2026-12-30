#pragma once

#include "core/PhImage.hpp"
#include "reflection/PhApi.hpp"

#include <memory>
#include <stop_token>
#include <vector>

// What the numbers of a picture on a surface are, which decides how it is made
// smaller and what is lost in it.
enum class PhPictureUse {
  Color,  // seen as it is
  Normal, // which way the surface faces: x, y and z in red, green and blue
  Data,   // a number in each channel: roughness, a mask
  // Seen where its alpha is half or more, and not at all elsewhere: leaves.
  // Averaged alone, thin ones would be gone from afar.
  Cutout,
};
// For one that is used in two ways: what does harm to neither.
PH_API PhPictureUse phUseForBoth(PhPictureUse one, PhPictureUse other);

// Gives a picture its mipmaps, averaged as those of a compressed one are: see
// phCompressPicture, which says of which pictures. Any other stays as it is.
PH_API void phMakeMipmaps(PhImage &picture, PhPictureUse use);
// The same for one that is not to be changed; none of any other.
PH_API std::vector<std::shared_ptr<const PhImage>>
phMipmapsOf(const PhImage &picture, PhPictureUse use);

// The picture in blocks the GPU samples as they are, at a quarter of the memory
// of RGBA8 or an eighth of RGBA16F:
//
//   colours and data   BC7, grey too: BC4 is red to whoever samples it
//   normals            BC5: x and y, and who reads it works out z
//   light (RGBA16F)    BC6H
//
// One they cannot hold stays in its format: one whose sides are no multiples of
// four, and light with an alpha or below 0.
//
// Either way it comes with its mipmaps, down to one pixel, each averaged from
// the one before: colours as light, and as much as they are seen; normals as
// directions. Of a cutout as much is there in each as in the picture.
//
// For 8-bit pictures of 1, 3 or 4 channels and for RGBA16F; null for any other.
// Takes a moment (a tenth of a second for 1024x1024), on as many
// threads as heavy work in the background may have. Null, and soon, once `stop`
// asks for it.
PH_API std::shared_ptr<PhImage>
phCompressPicture(std::shared_ptr<const PhImage> picture, PhPictureUse use,
                  std::stop_token stop = {});
