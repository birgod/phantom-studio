#pragma once

#include "codec/image/PhPictureCompression.hpp"
#include "core/PhImage.hpp"
#include "reflection/PhApi.hpp"

#include <cstddef>
#include <memory>
#include <string>

// Pictures as the GPU takes them (phCompressPicture) on this computer's disk:
// one takes seconds to make. By what it was made of, wherever that came from.

// Under which one is kept that is made for `use` of the picture whose file
// holds these bytes, or of these pixels.
PH_API std::string phPictureKey(const void *file, size_t size,
                                PhPictureUse use);
PH_API std::string phPictureKey(const PhImage &pixels, PhPictureUse use);
// Null when none was kept under it, or not all of it is there.
PH_API std::shared_ptr<PhImage> phReadKeptPicture(const std::string &key);
// Those not read for longest go once there is much.
PH_API void phKeepPicture(const std::string &key, const PhImage &picture);
