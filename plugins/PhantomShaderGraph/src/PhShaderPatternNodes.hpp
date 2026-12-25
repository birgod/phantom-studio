#pragma once

#include <math/PhVector.hpp>
#include "PhShaderNode.hpp"

// What is drawn out of nothing but where the pixel is.

class PhShaderVoronoiNode : public PhShaderNode {
public:
  PhShaderVoronoiNode();
  void write(PhShaderWriter &out) const override;
  float scale() const { return _scale; }
  void setScale(float v) { change(_scale, v, "scale"); }
  float irregularity() const { return _irregularity; }
  void setIrregularity(float v) { change(_irregularity, v, "irregularity"); }

private:
  float _scale = 5.0f;
  float _irregularity = 1.0f;
};

class PhShaderShapeNode : public PhShaderNode {
public:
  enum class Shape { Ellipse, Rectangle, Polygon };

  PhShaderShapeNode();
  void write(PhShaderWriter &out) const override;
  Shape shape() const { return _shape; }
  void setShape(Shape v) { change(_shape, v, "shape"); }
  const PhVector2f &center() const { return _center; }
  void setCenter(const PhVector2f &v) { change(_center, v, "center"); }
  const PhVector2f &extent() const { return _extent; }
  void setExtent(const PhVector2f &v) { change(_extent, v, "extent"); }
  float angle() const { return _angle; }
  void setAngle(float v) { change(_angle, v, "angle"); }
  float sides() const { return _sides; }
  void setSides(float v) { change(_sides, v, "sides"); }
  float rounding() const { return _rounding; }
  void setRounding(float v) { change(_rounding, v, "rounding"); }
  float softness() const { return _softness; }
  void setSoftness(float v) { change(_softness, v, "softness"); }

private:
  Shape _shape = Shape::Ellipse;
  PhVector2f _center = PhVector2f(0.5f, 0.5f);
  PhVector2f _extent = PhVector2f(0.5f, 0.5f);
  float _angle = 0.0f;
  float _sides = 6.0f;
  float _rounding = 0.0f;
  float _softness = 0.0f;
};
