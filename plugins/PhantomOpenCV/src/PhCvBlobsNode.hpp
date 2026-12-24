#pragma once

#include <graph/PhGraphNode.hpp>

#include <memory>

// Bright (or dark) patches in a picture, each with its outline: hands over a
// table lit from below, people in an infrared camera, a depth mask's shapes.
// The picture is made black and white at `threshold` (Otsu's own when
// `automatic`), after a blur of `blur` pixels; `mask`, when given, says where
// to look -- its bright part.
//
// `blobs` is a tensor with a row for each outer outline, the largest first:
// x, y, width, height (its box, as Detect People and Detect Faces give one, so
// Track Objects and Track Box take it as it is), then its centre of mass x and
// y, its area and the radius of the circle round it, in pixels. `center` and
// `radius` are the largest's alone (none when nothing is found): what Pixel To
// Plane takes. `image` shows them, `binary` what was found in.
//
// `outlines` is a tensor with x and y of each corner of their outlines, in
// pixels, going round one blob after another, and `outlineBlobs` has the row of
// `blobs` that each corner is of: points and line of Draw Line.
class PhCvBlobsNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhCvBlobsNode();
  ~PhCvBlobsNode() override;

  float threshold() const;
  void setThreshold(float threshold);
  bool automatic() const;
  void setAutomatic(bool automatic);
  // Dark patches on a light ground.
  bool invert() const;
  void setInvert(bool invert);
  float blur() const;
  void setBlur(float pixels);
  float minArea() const;
  void setMinArea(float pixels);
  // 0: no bound.
  float maxArea() const;
  void setMaxArea(float pixels);
  // How much of the circle round it a blob fills, at least, 0..1: a ball
  // about 0.8, a glint along a rim far less. 0 keeps every shape.
  float minRoundness() const;
  void setMinRoundness(float roundness);
  int maxBlobs() const;
  void setMaxBlobs(int blobs);
  // How far off `outlines` may be, in pixels, for having fewer corners. 0: each
  // as it was found.
  float outlineTolerance() const;
  void setOutlineTolerance(float pixels);

  void process() override;
};
