#pragma once

#include "codec/3d/Ph3dCodec.hpp"
#include "codec/image/PhImageCodec.hpp"
#include "reflection/PhApi.hpp"

#include <cstddef>
#include <cstdint>
#include <memory>

// A picture of a model from the bytes of its file, by the codec its first ones
// pick. False when none reads it.
PH_API bool phDecodeModelImage(const uint8_t *data, size_t size,
                               PhImageDecodeResult &out);
// The pixels of a texture that came as its file has them (`encoded`), in place
// of those bytes. False, and it is as it was, when they cannot be read; true
// for one that has its pixels.
PH_API bool phDecodeModelPicture(Ph3dDecodeTexture &texture);
// Its pixels as an image, taken from it: null, and it is as it was, when there
// are none, or in a number of channels the engine has no format for.
PH_API std::shared_ptr<PhImage> phTakePixels(Ph3dDecodeTexture &texture);
