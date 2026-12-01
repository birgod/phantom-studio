#pragma once

#include <core/PhColor.hpp>
#include <scene/graph/PhGraphNode.hpp>

#include <memory>

// Where a picture is of one colour: white where its hue is within `hueRange`
// degrees of `color`'s and it is vivid and bright enough (`minSaturation`,
// `minValue`, 0..1), black elsewhere. Judged by hue, so the same ball reads as
// itself in shade and in light, and a white or grey ground drops out. `clean`
// pixels of opening and closing take away specks and fill a highlight's hole.
//
// `mask` is R8: wire it to Find Blobs for where the coloured things are.
class PhCvColorMaskNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhCvColorMaskNode();
  ~PhCvColorMaskNode() override;

  PhColor getColor() const;
  void setColor(const PhColor &color);
  float getHueRange() const;
  void setHueRange(float degrees);
  float getMinSaturation() const;
  void setMinSaturation(float saturation);
  float getMinValue() const;
  void setMinValue(float value);
  int getClean() const;
  void setClean(int pixels);

  void process() override;
};
