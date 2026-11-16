#pragma once

#include "reflection/PhApi.hpp"
#include "render/PhTextureCrop2d.hpp"

class PhTypeInfo;

/**
 * @brief A texture source whose picture can be cropped
 *
 * What the viewport's crop tool edits. The source keeps the crop as its "crop"
 * property (a PhTextureCrop2d), which is also what the tool commits as one
 * undo step.
 */
class PH_API PhCroppableLayer {
public:
  virtual ~PhCroppableLayer() = default;

  virtual PhTextureCrop2d getCrop() const = 0;
  // Takes crop.normalized(); a crop that changes nothing notifies nothing.
  virtual void setCrop(const PhTextureCrop2d &crop) = 0;
};

// Whether components of `type` can be cropped -- asked of the reflected type,
// so the editor can tell from a scene's directory without reaching the
// components themselves.
PH_API bool phIsCroppableLayer(PhTypeInfo *type);
