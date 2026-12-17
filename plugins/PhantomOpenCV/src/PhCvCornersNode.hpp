#pragma once

#include <graph/PhGraphNode.hpp>
#include <reflection/PhApi.hpp>

#include <cstdint>
#include <memory>

// How a corner is told: Harris's response (det - k trace^2 of the second
// moment matrix), or Shi-Tomasi's (its smaller eigenvalue).
enum class PhCvCornerMethod : uint8_t { Harris, ShiTomasi };

// Corners in a picture: places that differ from their neighbours whichever way
// one looks. `corners` is a tensor with a row for each, the strongest first:
// x, y in pixels (refined below a pixel), and how strong it is next to the
// strongest. `image` shows them. `mask`, when given, says where to look:
// its bright part (a Matting node's matte, a region drawn white).
class PhCvCornersNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhCvCornersNode();
  ~PhCvCornersNode() override;

  PhCvCornerMethod method() const;
  void setMethod(PhCvCornerMethod method);
  int maxCorners() const;
  void setMaxCorners(int corners);
  float quality() const;
  void setQuality(float quality);
  float minDistance() const;
  void setMinDistance(float pixels);
  int blockSize() const;
  void setBlockSize(int pixels);
  float harrisK() const;
  void setHarrisK(float k);
  bool subPixel() const;
  void setSubPixel(bool refine);

  void process() override;
};
