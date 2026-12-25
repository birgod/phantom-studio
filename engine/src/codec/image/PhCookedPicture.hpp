#pragma once

#include "core/PhImage.hpp"
#include "reflection/PhApi.hpp"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>

// A picture as the GPU takes it, with its mipmaps (phCompressPicture): what an
// exported project has in place of its .png or .jpg, under the same name. Read
// by the engine it was exported with and no other, so it has no versions.
PH_API std::vector<uint8_t> phWriteCookedPicture(const PhImage &picture);
// Whether these bytes begin one.
PH_API bool phIsCookedPicture(const uint8_t *data, size_t size);
// Null when they are none, or not all of one.
PH_API std::shared_ptr<PhImage> phReadCookedPicture(const uint8_t *data,
                                                    size_t size);
