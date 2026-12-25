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

// What that looks like.
class PhShaderSceneColorNode : public PhShaderNode {
private:
  float _blur = 0.0f;

public:
  PhShaderSceneColorNode();
  float blur() const { return _blur; }
  void setBlur(float v) { change(_blur, v, "blur"); }
  void write(PhShaderWriter &out) const override;
};

// That as it is seen through glass or water.
class PhShaderRefractionNode : public PhShaderNode {
private:
  float _ior = 1.33f;
  float _thickness = 0.1f;
  float _roughness = 0.0f;

public:
  PhShaderRefractionNode();
  float ior() const { return _ior; }
  void setIor(float v) { change(_ior, v, "ior"); }
  float thickness() const { return _thickness; }
  void setThickness(float v) { change(_thickness, v, "thickness"); }
  float roughness() const { return _roughness; }
  void setRoughness(float v) { change(_roughness, v, "roughness"); }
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
