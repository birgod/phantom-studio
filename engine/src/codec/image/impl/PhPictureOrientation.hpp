#pragma once

#include "codec/image/PhImageCodec.hpp"
#include "reflection/PhApi.hpp"

// The stored picture turned and mirrored as EXIF's (and TIFF's) Orientation
// says, 1 to 8; as it is for 1, or for what is none of them. For pixels of
// whole bytes, whatever their format.
PH_API void phOrientPicture(PhImageDecodeResult &image, int orientation);
