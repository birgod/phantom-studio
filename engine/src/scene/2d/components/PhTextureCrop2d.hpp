#pragma once

#include "PhApi.hpp"
#include "PhRect.hpp"
#include <algorithm>

class PhTypeInfo;

/**
 * @brief What is trimmed off each edge of a source's picture
 *
 * Fractions of the picture (0..1), measured from its own edges the way it reads
 * unflipped: left trims columns from the left, top rows from the top. What is
 * left is PhTextureProvider2d::sourceRect(). Held as four edges rather than a
 * rect because that is how a crop is authored -- each handle moves one edge and
 * leaves the other three where they are.
 *
 * A reflected value, stored whole: an undo that put the edges back one at a
 * time would pass through crops the clamp below rejects (moving a narrow crop
 * from the left of the picture to the right widens it on the way), and land
 * somewhere else.
 */
struct PhTextureCrop2d {
  // The narrowest strip a crop leaves. Not zero: a rect with nothing in it
  // gives a layer with no picture and no way to find its handles again.
  static constexpr float kMinVisible = 0.001f;

  float left = 0.0f;
  float top = 0.0f;
  float right = 0.0f;
  float bottom = 0.0f;

  // Sets one edge, kept inside the picture and short of the opposite one.
  // False when that leaves it where it was.
  static bool setEdge(float &edge, float opposite, float value) {
    const float limit = std::max(0.0f, 1.0f - opposite - kMinVisible);
    value = std::clamp(value, 0.0f, limit);
    if (edge == value)
      return false;
    edge = value;
    return true;
  }

  // The nearest crop that leaves something: each edge inside the picture, and
  // where a pair overlaps, the far edge (right, bottom) gives way.
  PhTextureCrop2d normalized() const {
    PhTextureCrop2d crop;
    setEdge(crop.left, 0.0f, left);
    setEdge(crop.right, crop.left, right);
    setEdge(crop.top, 0.0f, top);
    setEdge(crop.bottom, crop.top, bottom);
    return crop;
  }

  // The crop that leaves `source` (fractions of the picture) showing.
  static PhTextureCrop2d fromSourceRect(const PhRectf &source) {
    PhTextureCrop2d crop;
    crop.left = source.x();
    crop.top = source.y();
    crop.right = 1.0f - source.x() - source.width();
    crop.bottom = 1.0f - source.y() - source.height();
    return crop.normalized();
  }

  PhRectf sourceRect() const {
    return {left, top, 1.0f - left - right, 1.0f - top - bottom};
  }

  bool operator==(const PhTextureCrop2d &other) const {
    return left == other.left && top == other.top && right == other.right &&
           bottom == other.bottom;
  }
  bool operator!=(const PhTextureCrop2d &other) const {
    return !(*this == other);
  }
};

/**
 * @brief A texture source whose picture can be cropped
 *
 * What the viewport's crop tool edits. The source keeps the crop as its "crop"
 * property (a PhTextureCrop2d), which is also what the tool commits as one
 * undo step.
 */
class PH_API PhCroppable2d {
public:
  virtual ~PhCroppable2d() = default;

  virtual PhTextureCrop2d getCrop() const = 0;
  // Takes crop.normalized(); a crop that changes nothing notifies nothing.
  virtual void setCrop(const PhTextureCrop2d &crop) = 0;
};

// Whether components of `type` can be cropped -- asked of the reflected type,
// so the editor can tell from a scene's directory without reaching the
// components themselves.
PH_API bool phIsCroppable2d(PhTypeInfo *type);
