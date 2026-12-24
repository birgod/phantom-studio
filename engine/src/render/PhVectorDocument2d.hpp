#pragma once

#include "core/PhVectorDocument.hpp"
#include "reflection/PhApi.hpp"
#include "render/PhVectorCanvas2d.hpp"

#include <memory>

class PhImage;

// A drawing as it was made (PhVectorDocument), with its masks and blurs and
// what is faded as one.
namespace PhVectorDocument2d {

// Takes it down over what `canvas` has. `places` takes the document's to the
// canvas's.
PH_API void draw(const PhVectorDocument &document, PhVectorCanvas2d &canvas,
                 const PhVectorTransform &places);

// As pixels (RGBA8, straight), no larger than `size` either way: for a
// thumbnail. Null without a GPU, or where there is nothing. Under the runtime
// GPU render lock.
PH_API std::shared_ptr<PhImage> image(const PhVectorDocument &document,
                                      int size);

} // namespace PhVectorDocument2d
