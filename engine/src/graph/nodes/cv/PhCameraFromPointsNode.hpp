#pragma once

#include "graph/PhGraphNode.hpp"
#include "reflection/PhApi.hpp"

#include <memory>

// A camera known only by where known places land in its picture: its lens and
// where it is, all at once (a projection matrix fitted directly, then refined,
// then taken apart). `objectPoints` is a tensor of rows x, y, z and
// `imagePoints` of rows x, y in pixels, one each a place; the places have to
// surround a volume, not lie on one plane.
//
// Out come K (3 x 3), `pose` (4 x 4: the places' frame -> the camera's, x
// right, y down, z ahead, as OpenCV's), where the camera is (`centre`, in the
// places' frame) and how far each place lands from where it was seen (`rms`,
// pixels). The picture's size is `image`'s if one is wired, else imageWidth
// and imageHeight.
class PH_API PhCameraFromPointsNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhCameraFromPointsNode();
  ~PhCameraFromPointsNode() override;

  int imageWidth() const;
  void setImageWidth(int pixels);
  int imageHeight() const;
  void setImageHeight(int pixels);
  // Some places are wrong: what most agree on to within `tolerance` pixels.
  bool allowStrays() const;
  void setAllowStrays(bool allow);
  float tolerance() const;
  void setTolerance(float pixels);

  void process() override;
};
