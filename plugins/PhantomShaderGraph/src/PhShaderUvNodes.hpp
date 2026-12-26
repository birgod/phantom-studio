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

// Turned in the middle and less and less further out: a whirl.
class PhShaderTwirlNode : public PhShaderNode {
public:
  PhShaderTwirlNode();
  void write(PhShaderWriter &out) const override;
  float angle() const { return _angle; }
  void setAngle(float v) { change(_angle, v, "angle"); }
  const PhVector2f &center() const { return _center; }
  void setCenter(const PhVector2f &v) { change(_center, v, "center"); }
  float radius() const { return _radius; }
  void setRadius(float v) { change(_radius, v, "radius"); }

private:
  float _angle = 180.0f;
  PhVector2f _center = PhVector2f(0.5f, 0.5f);
  float _radius = 0.5f;
};

// The same over and over around a point, each beside its image.
class PhShaderKaleidoscopeNode : public PhShaderNode {
public:
  PhShaderKaleidoscopeNode();
  void write(PhShaderWriter &out) const override;
  const PhVector2f &center() const { return _center; }
  void setCenter(const PhVector2f &v) { change(_center, v, "center"); }
  float slices() const { return _slices; }
  void setSlices(float v) { change(_slices, v, "slices"); }
  float angle() const { return _angle; }
  void setAngle(float v) { change(_angle, v, "angle"); }

private:
  PhVector2f _center = PhVector2f(0.5f, 0.5f);
  float _slices = 6.0f;
  float _angle = 0.0f;
};

// Rings, as where a stone fell into water.
class PhShaderRippleNode : public PhShaderNode {
public:
  PhShaderRippleNode();
  void write(PhShaderWriter &out) const override;
  const PhVector2f &center() const { return _center; }
  void setCenter(const PhVector2f &v) { change(_center, v, "center"); }
  float amount() const { return _amount; }
  void setAmount(float v) { change(_amount, v, "amount"); }
  float wave() const { return _wave; }
  void setWave(float v) { change(_wave, v, "wave"); }
  float phase() const { return _phase; }
  void setPhase(float v) { change(_phase, v, "phase"); }

private:
  PhVector2f _center = PhVector2f(0.5f, 0.5f);
  float _amount = 0.02f;
  float _wave = 0.1f;
  float _phase = 0.0f;
};

// Bulging, or hollow.
class PhShaderSpherizeNode : public PhShaderNode {
public:
  PhShaderSpherizeNode();
  void write(PhShaderWriter &out) const override;
  float amount() const { return _amount; }
  void setAmount(float v) { change(_amount, v, "amount"); }
  const PhVector2f &center() const { return _center; }
  void setCenter(const PhVector2f &v) { change(_center, v, "center"); }
  float radius() const { return _radius; }
  void setRadius(float v) { change(_radius, v, "radius"); }

private:
  float _amount = 1.0f;
  PhVector2f _center = PhVector2f(0.5f, 0.5f);
  float _radius = 0.5f;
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
