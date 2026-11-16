#pragma once

#include "core/PhImage.hpp"
#include "math/PhCameraIntrinsics.hpp"
#include "reflection/PhApi.hpp"

#include <cstdint>
#include <memory>
#include <vector>

// What is done with a picture so its lines come out straight, which moves its
// edges: a lens that bows inwards leaves room at the sides and throws away the
// corners, or the other way round.
//   SameLens  the focal length and principal point stay: pixels near the middle
//             do not move, and what falls outside the frame is lost
//   Inside    enlarged until nothing in the frame is empty
//   Whole     reduced until nothing of the picture is lost
enum class PhUndistortFit : uint8_t { SameLens, Inside, Whole };

// The lens a picture from `lens` has once straightened, on the same grid: no
// distortion, and a focal length and principal point that follow from `fit`.
PH_API PhCameraIntrinsics phStraightLens(const PhCameraIntrinsics &lens,
                                         PhUndistortFit fit);

// Straightens pictures. It keeps a table from one picture to the next, so make
// one per stream and it costs only the sampling after the first. Not thread
// safe: one stream, one thread.
class PH_API PhUndistorter {
public:
  // A new picture of the same size and format (those a decoder hands out for
  // the GPU come out RGBA8), `lens` being scaled to it if it was measured on
  // another size. Where nothing of the picture falls is zero, which is
  // transparent, and no reading in a depth image. 8-bit formats are sampled
  // between pixels; float ones take the nearest, since a depth half way across
  // an edge is on neither side of it. Null without a lens.
  std::shared_ptr<PhImage> apply(const PhImage &picture,
                                 const PhCameraIntrinsics &lens,
                                 PhUndistortFit fit);

  // The lens of the last picture out.
  const PhCameraIntrinsics &straightLens() const { return _straight; }

private:
  struct Sample {
    uint32_t pixel = kOutside; // the top left of the four it falls between
    uint16_t alongX = 0;       // 0..256 towards the next column
    uint16_t alongY = 0;       // 0..256 towards the next row
  };
  static constexpr uint32_t kOutside = UINT32_MAX;

  void build(const PhCameraIntrinsics &lens, PhUndistortFit fit);

  std::vector<Sample> _table;
  PhCameraIntrinsics _lens;
  PhCameraIntrinsics _straight;
  PhUndistortFit _fit = PhUndistortFit::SameLens;
  bool _built = false;
};
