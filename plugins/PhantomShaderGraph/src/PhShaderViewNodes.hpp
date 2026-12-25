#pragma once

#include "PhShaderNode.hpp"

// Where in the picture the pixel is, whatever it is on.
class PhShaderScreenPositionNode : public PhShaderNode {
public:
  PhShaderScreenPositionNode();
  void write(PhShaderWriter &out) const override;
};

// The opaque thing behind the pixel, or at any other place in the picture.
class PhShaderSceneDepthNode : public PhShaderNode {
public:
  PhShaderSceneDepthNode();
  void write(PhShaderWriter &out) const override;
};

// How near the surface is to what is behind it.
class PhShaderDepthFadeNode : public PhShaderNode {
private:
  float _distance = 0.5f;

public:
  PhShaderDepthFadeNode();
  float distance() const { return _distance; }
  void setDistance(float v) { change(_distance, v, "distance"); }
  void write(PhShaderWriter &out) const override;
};
