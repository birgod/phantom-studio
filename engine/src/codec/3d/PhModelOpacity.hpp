#pragma once

#include "codec/3d/Ph3dCodec.hpp"
#include "reflection/PhApi.hpp"

// Makes opaque what a model calls see-through though nothing is seen through
// it: a material that is all there, whose picture is too. Blended it would hide
// nothing, and its triangles, the leaves of a tree, would lie over each other
// in the order of the file instead of by how near they are.
//
// One without a picture stays as it is: there is no telling why it is blended.
// ⚠️ By the pictures as the file has them, so before they are compressed.
PH_API void phSettleModelOpacity(Ph3dDecodeResult &model);
