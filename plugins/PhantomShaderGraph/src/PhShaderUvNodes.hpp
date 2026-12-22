#pragma once

#include <math/PhVector.hpp>
#include "PhShaderNode.hpp"

// Where to read a texture, a pattern or the layer's picture: a UV in, another
// out. What is round or square on a layer stays so, however wide it is.

class PhShaderRotateUvNode : public PhShaderNode {
public:
  PhShaderRotateUvNode();
  void write(PhShaderWriter &out) const override;
  float angle() const { return _angle; }
  void setAngle(float v) { change(_angle, v, "angle"); }
  const PhVector2f &center() const { return _center; }
  void setCenter(const PhVector2f &v) { change(_center, v, "center"); }

private:
  float _angle = 0.0f;
  PhVector2f _center = PhVector2f(0.5f, 0.5f);
};

class PhShaderPolarNode : public PhShaderNode {
public:
  enum class Conversion { ToPolar, FromPolar };

  PhShaderPolarNode();
  void write(PhShaderWriter &out) const override;
  Conversion conversion() const { return _conversion; }
  void setConversion(Conversion v) { change(_conversion, v, "conversion"); }
  const PhVector2f &center() const { return _center; }
  void setCenter(const PhVector2f &v) { change(_center, v, "center"); }

private:
  Conversion _conversion = Conversion::ToPolar;
  PhVector2f _center = PhVector2f(0.5f, 0.5f);
};

class PhShaderMosaicNode : public PhShaderNode {
public:
  PhShaderMosaicNode();
  void write(PhShaderWriter &out) const override;
  float count() const { return _count; }
  void setCount(float v) { change(_count, v, "count"); }

private:
  float _count = 20.0f;
};
