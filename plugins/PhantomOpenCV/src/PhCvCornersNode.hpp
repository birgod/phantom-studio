#pragma once

#include <reflection/PhApi.hpp>
#include <scene/graph/PhGraphNode.hpp>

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

  PhCvCornerMethod getMethod() const;
  void setMethod(PhCvCornerMethod method);
  int getMaxCorners() const;
  void setMaxCorners(int corners);
  float getQuality() const;
  void setQuality(float quality);
  float getMinDistance() const;
  void setMinDistance(float pixels);
  int getBlockSize() const;
  void setBlockSize(int pixels);
  float getHarrisK() const;
  void setHarrisK(float k);
  bool getSubPixel() const;
  void setSubPixel(bool refine);

  void process() override;
};
