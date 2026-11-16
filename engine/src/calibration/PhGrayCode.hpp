#pragma once

#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

class PhImage;

// Finding which projector pixel each camera pixel sees: the projector shows a
// sequence of stripes that gives every column and row of it its own code, a
// camera watches, and each of its pixels reads off the code it saw. Gray codes,
// because neighbouring columns differ by one bit: a pixel on an edge between
// two stripes can be wrong by one column, but not by half the screen.
//
// Every bit is shown and then shown inverted. A pixel reads the bit by which of
// the two is brighter, which holds whatever the surface's colour, the room's
// light and the camera's curve.

PH_API int phGrayCodeBits(int length);
inline int phGrayEncode(int value) { return value ^ (value >> 1); }
inline int phGrayDecode(int gray) {
  int value = gray;
  while (gray >>= 1)
    value ^= gray;
  return value;
}

enum class PhGrayCodeStepKind : uint8_t { Black, White, Column, Row };

struct PhGrayCodeStep {
  PhGrayCodeStepKind kind = PhGrayCodeStepKind::Black;
  int bit = 0; // from the coarsest
  bool inverted = false;
};

// Where the code is shown: an area of a picture, the rest of it black. An area
// because one output can feed several projectors, each a part of its picture.
// Coordinates decoded are in pixels of the area.
struct PH_API PhGrayCodeLayout {
  int pictureWidth = 1920;
  int pictureHeight = 1080;
  int left = 0;
  int top = 0;
  int width = 1920;
  int height = 1080;

  // Black, white, then each bit of the columns and of the rows and its inverse.
  int stepCount() const;
  PhGrayCodeStep step(int index) const;
  bool isValid() const;
  bool operator==(const PhGrayCodeLayout &) const = default;
};

// One picture of the sequence: RGBA8, of the picture's size.
PH_API std::shared_ptr<PhImage> phDrawGrayCode(const PhGrayCodeLayout &layout,
                                               int step);

struct PhGrayCodeOptions {
  // Levels white has to be above black for a pixel to count: anything less is
  // outside the projection, or too dark to read.
  float minContrast = 15.0f;
  // Camera pixels around each pixel to fit its answer from. More smooths more,
  // and loses more around edges of things.
  int window = 4;
};

// What each camera pixel sees of the projector, in pixels of the area with
// their centres at whole coordinates. Negative where nothing is known.
struct PH_API PhGrayCodeMap {
  int width = 0;
  int height = 0;
  int projectorWidth = 0;
  int projectorHeight = 0;
  std::vector<float> u;
  std::vector<float> v;
  size_t known = 0;
  // How fine the stripes were that the camera could read, in projector pixels:
  // a camera with fewer pixels than the projector cannot see the finest.
  int columnStripe = 1;
  int rowStripe = 1;
  std::string error;

  bool isKnown(int x, int y) const {
    return u[static_cast<size_t>(y) * width + x] >= 0.0f;
  }
};

// `frames`, one for each step, R8 of one size.
PH_API PhGrayCodeMap
phDecodeGrayCode(const PhGrayCodeLayout &layout,
                 const std::vector<std::shared_ptr<const PhImage>> &frames,
                 const PhGrayCodeOptions &options = {});

// A map as it is kept: every so many camera pixels, which is enough for all
// that is done with it and small enough to save with a project.
struct PH_API PhProjectionSamples {
  int width = 0; // of the camera's picture
  int height = 0;
  int projectorWidth = 0; // of the area
  int projectorHeight = 0;
  int left = 0; // of the area in the picture shown
  int top = 0;
  int pictureWidth = 0;
  int pictureHeight = 0;
  int spacing = 8;
  std::vector<float> values; // u, v of each node, along the rows; negative none

  int columns() const { return width > 0 ? (width - 1) / spacing + 1 : 0; }
  int rows() const { return height > 0 ? (height - 1) / spacing + 1 : 0; }
  bool isValid() const {
    return width > 0 && height > 0 && spacing > 0 &&
           values.size() == static_cast<size_t>(columns()) * rows() * 2;
  }
  // The projector pixel seen at this camera pixel, between the nodes around it.
  // False if any of them does not know.
  bool at(float x, float y, PhVector2f &projector) const;
  bool operator==(const PhProjectionSamples &) const = default;
};

PH_API PhProjectionSamples phSampleProjection(const PhGrayCodeMap &map,
                                              const PhGrayCodeLayout &layout,
                                              int spacing);

// A control grid that makes a picture look undistorted from where the camera
// is. Each node of the picture, as a share of it from the bottom left, goes to
// where the projector has to put it for the camera to see it at its place in
// `region` of the camera's picture, as a share of the picture shown, from the
// bottom left (2D has y up). Nodes the scan knows nothing of carry on from
// those it does: they are off what the camera saw, where nothing can be wrong.
//
// `region` is x, y, width, height in camera pixels; empty is all the scan
// knows. Empty if the scan knows nothing.
PH_API std::vector<PhVector2f>
phFitGridToProjection(const PhProjectionSamples &samples, PhVector4f region,
                      int columns, int rows);

// Where a picture's points went, from scattered pairs rather than a grid: each
// of `points` is the u, v of a place on a model's surface (from the top left of
// its texture) and the projector pixel that lights it. The same control grid,
// so the picture lies on the model by its own texture coordinates, wherever
// anyone stands. `samples` says the projector's area and picture.
PH_API std::vector<PhVector2f>
phFitGridToSurface(const std::vector<float> &points,
                   const PhProjectionSamples &samples, int columns, int rows);
