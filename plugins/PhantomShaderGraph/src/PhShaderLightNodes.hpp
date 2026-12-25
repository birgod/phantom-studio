#pragma once

#include "PhShaderNode.hpp"

// The light being worked out, of all the scene has: for what goes into a
// Surface's lighting, and nowhere else.
class PhShaderLightNode : public PhShaderNode {
public:
  PhShaderLightNode();
  void write(PhShaderWriter &out) const override;
  bool goesByLight() const override { return true; }
};

// The light that comes from no lamp: the environment's.
class PhShaderAmbientLightNode : public PhShaderNode {
private:
  float _roughness = 0.0f;

public:
  PhShaderAmbientLightNode();
  float roughness() const { return _roughness; }
  void setRoughness(float v) { change(_roughness, v, "roughness"); }
  void write(PhShaderWriter &out) const override;
};
