#pragma once

#include "codec/3d/Ph3dCodec.hpp"
#include "codec/image/PhPictureCompression.hpp"
#include "reflection/PhApi.hpp"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

// A model as a codec read it: what an exported project has in place of its
// .glb or .fbx, under the same name. The engine's scene container reads it, as
// it does the file, and no other program does. Read by the engine it was
// exported with and no other, so it has no versions. ⚠️ Not for one with
// primitives that move (Ph3dDecodePrimitive::moves): those are read from its
// file as it plays.

// What the materials of a model take each of its pictures for; none for one
// that no material names.
PH_API std::vector<std::optional<PhPictureUse>>
phModelPictureUses(const Ph3dDecodeResult &model);
// Makes those that are used for something ones the GPU takes
// (phCompressPicture). How many it made.
PH_API size_t
phCompressModelPictures(Ph3dDecodeResult &model,
                        const std::vector<std::optional<PhPictureUse>> &uses);

PH_API std::vector<uint8_t> phWriteCookedModel(const Ph3dDecodeResult &model);
// Whether these bytes begin one.
PH_API bool phIsCookedModel(const uint8_t *data, size_t size);
// False when they are none, or not all of one.
PH_API bool phReadCookedModel(const uint8_t *data, size_t size,
                              Ph3dDecodeResult &out);
