#pragma once

#include <core/PhColor.hpp>
#include "PhShaderNode.hpp"

// A colour by its hue, saturation and value: changed by them, and read.
class PhShaderHsvNode : public PhShaderNode {
public:
  PhShaderHsvNode();
  void write(PhShaderWriter &out) const override;
  const PhColor &color() const { return _color; }
  void setColor(const PhColor &v) { change(_color, v, "color"); }
  float hue() const { return _hue; }
  void setHue(float v) { change(_hue, v, "hue"); }
  float saturation() const { return _saturation; }
  void setSaturation(float v) { change(_saturation, v, "saturation"); }
  float value() const { return _value; }
  void setValue(float v) { change(_value, v, "value"); }

private:
  PhColor _color = PhColor(1.0f, 0.0f, 0.0f, 1.0f);
  float _hue = 0.0f;
  float _saturation = 1.0f;
  float _value = 1.0f;
};
