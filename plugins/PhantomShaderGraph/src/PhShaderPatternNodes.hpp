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
  float turn() const { return _turn; }
  void setTurn(float v) { change(_turn, v, "turn"); }

private:
  float _scale = 5.0f;
  float _irregularity = 1.0f;
  float _turn = 0.0f;
};

class PhShaderShapeNode : public PhShaderNode {
public:
  enum class Shape { Ellipse, Rectangle, Polygon, Star };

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
  float inner() const { return _inner; }
  void setInner(float v) { change(_inner, v, "inner"); }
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
  float _inner = 0.5f;
  float _rounding = 0.0f;
  float _softness = 0.0f;
};

// What a wall or a floor is laid with.
class PhShaderTilesNode : public PhShaderNode {
public:
  enum class Layout { Grid, Bricks, Hexagons };

  PhShaderTilesNode();
  void write(PhShaderWriter &out) const override;
  Layout layout() const { return _layout; }
  void setLayout(Layout v) { change(_layout, v, "layout"); }
  float count() const { return _count; }
  void setCount(float v) { change(_count, v, "count"); }
  float ratio() const { return _ratio; }
  void setRatio(float v) { change(_ratio, v, "ratio"); }
  float gap() const { return _gap; }
  void setGap(float v) { change(_gap, v, "gap"); }

private:
  Layout _layout = Layout::Bricks;
  float _count = 8.0f;
  float _ratio = 2.0f;
  float _gap = 0.08f;
};

// Quarters of circles that meet at random: a line that winds without an end.
class PhShaderTruchetNode : public PhShaderNode {
public:
  PhShaderTruchetNode();
  void write(PhShaderWriter &out) const override;
  float count() const { return _count; }
  void setCount(float v) { change(_count, v, "count"); }
  float lineWidth() const { return _lineWidth; }
  void setLineWidth(float v) { change(_lineWidth, v, "lineWidth"); }
  int seed() const { return _seed; }
  void setSeed(int v) { change(_seed, v, "seed"); }

private:
  float _count = 10.0f;
  float _lineWidth = 0.2f;
  int _seed = 0;
};
