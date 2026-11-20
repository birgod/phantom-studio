#pragma once

#include "core/PhImage.hpp"
#include "reflection/PhApi.hpp"

#include <cstdint>
#include <memory>
#include <vector>

// Cleans a live depth image (R32F metres, 0 = no reading) so the points made
// from it hold still. Tolerances are fractions of the depth because a depth
// camera's noise grows with distance: 2 % is a few millimetres at half a metre
// and several centimetres at three.
struct PhDepthFilterOptions {
  // Flying pixels: at the edge of something in front of something else, a
  // reading falls between the two surfaces and hangs in the air. A reading is
  // kept when at least `minSupport` of its 8 neighbours lie within
  // `edgeTolerance` of it; the ones between surfaces agree with neither side.
  // 0 keeps everything.
  int minSupport = 3;
  float edgeTolerance = 0.03f;
  // How much of the new reading goes into the held one each frame: 1 takes the
  // new reading as it is, smaller is steadier. A reading further from the held
  // one than `motionTolerance` is something that moved and is taken at once,
  // so smoothing does not leave a trail behind what moves.
  float smoothing = 0.4f;
  float motionTolerance = 0.04f;
  // A pixel that loses its reading keeps the held one for this many frames:
  // the speckle of dropouts on dark or shiny surfaces stays filled. 0 shows a
  // missing reading at once.
  int holdFrames = 2;
};

class PH_API PhDepthFilter {
public:
  // `depth` filtered against the frames before it. A different size starts
  // over.
  std::shared_ptr<PhImage> filter(const PhImage &depth,
                                  const PhDepthFilterOptions &options);
  // Forget the frames before: the next one is taken as it is.
  void reset();

private:
  int _width = 0;
  int _height = 0;
  std::vector<float> _held;
  // Frames since each pixel last had a reading.
  std::vector<uint8_t> _missing;
};

// The flying-pixel step alone, on one image (no history): readings with too
// few neighbours near them become 0.
PH_API std::shared_ptr<PhImage>
phRemoveFlyingPixels(const PhImage &depth, int minSupport, float tolerance);
