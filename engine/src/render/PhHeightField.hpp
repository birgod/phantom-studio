#pragma once

#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"

#include <cstdint>
#include <memory>
#include <vector>

class PhImage;
class PhMesh3d;

// How high the ground is over a rectangle, at the corners of a grid: what
// particles, smoke and bodies meet a height field by. To the first two it is
// solid below, without end, and nothing beyond its sides; what a body finds
// down there is up to the physics. In metres, y being up.
struct PH_API PhHeightField {
  PhVector2f half{0.5f, 0.5f}; // of the rectangle, along x and z
  uint32_t columns = 0;        // corners along x, two at least, and along z
  uint32_t rows = 0;
  std::vector<float> values; // from -x and -z on; x runs fastest
  // The lowest and the highest it can be, black and white being so: those of
  // another picture in its place are the same.
  PhVector2f range{0.0f, 0.0f};
  // How far it is from the ground at least, as a part of how far down it is.
  float least = 1.0f;

  // Works out how far that is.
  void measure();

  // Half of a box round it and round its own (0, 0, 0).
  PhVector3f reach() const;

  // Between the corners, and beyond the sides as at them.
  float at(float x, float z) const;

  // `height` is how much higher white is than black, and `middle` how bright
  // it is at y = 0. The picture lies as on a plane mesh that large: this is
  // where Displace has that one's points. No more than `most` corners each way.
  // Null for a picture that is not there.
  static std::shared_ptr<const PhHeightField> read(const PhImage &picture,
                                                   const PhVector2f &half,
                                                   float height, float middle,
                                                   uint32_t most);
  // Of a mesh that is one: an even grid seen from above, about its own middle,
  // with every triangle there. Null for any other.
  static std::shared_ptr<const PhHeightField> read(const PhMesh3d &mesh,
                                                   uint32_t most);
};
