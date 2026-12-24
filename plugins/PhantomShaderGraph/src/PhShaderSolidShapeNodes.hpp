#pragma once

#include <math/PhVector.hpp>
#include "PhShaderNode.hpp"

// More shapes of a solid's graph (PhShaderSolidNodes), what makes another of
// one, and what a position goes through on its way to a shape to have that
// moved, bent or repeated.

class PhShaderSolidCapsuleNode : public PhShaderNode {
public:
  PhShaderSolidCapsuleNode();
  void write(PhShaderWriter &out) const override;
  float height() const { return _height; }
  void setHeight(float v) { change(_height, v, "height"); }
  float radius() const { return _radius; }
  void setRadius(float v) { change(_radius, v, "radius"); }

private:
  float _height = 1.0f;
  float _radius = 0.25f;
};

class PhShaderSolidCylinderNode : public PhShaderNode {
public:
  PhShaderSolidCylinderNode();
  void write(PhShaderWriter &out) const override;
  float height() const { return _height; }
  void setHeight(float v) { change(_height, v, "height"); }
  float radius() const { return _radius; }
  void setRadius(float v) { change(_radius, v, "radius"); }
  float rounding() const { return _rounding; }
  void setRounding(float v) { change(_rounding, v, "rounding"); }

private:
  float _height = 1.0f;
  float _radius = 0.5f;
  float _rounding = 0.0f;
};

class PhShaderSolidTorusNode : public PhShaderNode {
public:
  PhShaderSolidTorusNode();
  void write(PhShaderWriter &out) const override;
  float radius() const { return _radius; }
  void setRadius(float v) { change(_radius, v, "radius"); }
  float thickness() const { return _thickness; }
  void setThickness(float v) { change(_thickness, v, "thickness"); }

private:
  float _radius = 0.5f;
  float _thickness = 0.25f;
};

class PhShaderSolidPlaneNode : public PhShaderNode {
public:
  PhShaderSolidPlaneNode();
  void write(PhShaderWriter &out) const override;
  const PhVector3f &up() const { return _up; }
  void setUp(const PhVector3f &v) { change(_up, v, "up"); }
  float height() const { return _height; }
  void setHeight(float v) { change(_height, v, "height"); }

private:
  PhVector3f _up = PhVector3f(0.0f, 1.0f, 0.0f);
  float _height = 0.0f;
};

class PhShaderSolidGyroidNode : public PhShaderNode {
public:
  PhShaderSolidGyroidNode();
  void write(PhShaderWriter &out) const override;
  float size() const { return _size; }
  void setSize(float v) { change(_size, v, "size"); }
  float thickness() const { return _thickness; }
  void setThickness(float v) { change(_thickness, v, "thickness"); }

private:
  float _size = 0.5f;
  float _thickness = 0.03f;
};

class PhShaderSolidFractalNode : public PhShaderNode {
public:
  PhShaderSolidFractalNode();
  void write(PhShaderWriter &out) const override;
  float radius() const { return _radius; }
  void setRadius(float v) { change(_radius, v, "radius"); }
  float power() const { return _power; }
  void setPower(float v) { change(_power, v, "power"); }
  float detail() const { return _detail; }
  void setDetail(float v) { change(_detail, v, "detail"); }

private:
  float _radius = 0.8f;
  float _power = 8.0f;
  float _detail = 6.0f;
};

class PhShaderSolidGrowNode : public PhShaderNode {
public:
  PhShaderSolidGrowNode();
  void write(PhShaderWriter &out) const override;
  float amount() const { return _amount; }
  void setAmount(float v) { change(_amount, v, "amount"); }

private:
  float _amount = 0.05f;
};

class PhShaderSolidShellNode : public PhShaderNode {
public:
  PhShaderSolidShellNode();
  void write(PhShaderWriter &out) const override;
  float thickness() const { return _thickness; }
  void setThickness(float v) { change(_thickness, v, "thickness"); }

private:
  float _thickness = 0.05f;
};

class PhShaderSolidMoveNode : public PhShaderNode {
public:
  PhShaderSolidMoveNode();
  void write(PhShaderWriter &out) const override;
  const PhVector3f &move() const { return _move; }
  void setMove(const PhVector3f &v) { change(_move, v, "move"); }
  const PhVector3f &turn() const { return _turn; }
  void setTurn(const PhVector3f &v) { change(_turn, v, "turn"); }
  float scale() const { return _scale; }
  void setScale(float v) { change(_scale, v, "scale"); }

private:
  PhVector3f _move = PhVector3f::Zero();
  PhVector3f _turn = PhVector3f::Zero();
  float _scale = 1.0f;
};

class PhShaderSolidRepeatNode : public PhShaderNode {
public:
  PhShaderSolidRepeatNode();
  void write(PhShaderWriter &out) const override;
  const PhVector3f &spacing() const { return _spacing; }
  void setSpacing(const PhVector3f &v) { change(_spacing, v, "spacing"); }
  const PhVector3f &count() const { return _count; }
  void setCount(const PhVector3f &v) { change(_count, v, "count"); }

private:
  PhVector3f _spacing = PhVector3f(1.0f, 1.0f, 1.0f);
  PhVector3f _count = PhVector3f::Zero();
};

class PhShaderSolidMirrorNode : public PhShaderNode {
public:
  PhShaderSolidMirrorNode();
  void write(PhShaderWriter &out) const override;
  bool x() const { return _x; }
  void setX(bool v) { change(_x, v, "x"); }
  bool y() const { return _y; }
  void setY(bool v) { change(_y, v, "y"); }
  bool z() const { return _z; }
  void setZ(bool v) { change(_z, v, "z"); }

private:
  bool _x = true;
  bool _y = false;
  bool _z = false;
};

class PhShaderSolidTwistNode : public PhShaderNode {
public:
  PhShaderSolidTwistNode();
  void write(PhShaderWriter &out) const override;
  float angle() const { return _angle; }
  void setAngle(float v) { change(_angle, v, "angle"); }

private:
  float _angle = 90.0f;
};

class PhShaderSolidBendNode : public PhShaderNode {
public:
  PhShaderSolidBendNode();
  void write(PhShaderWriter &out) const override;
  float angle() const { return _angle; }
  void setAngle(float v) { change(_angle, v, "angle"); }

private:
  float _angle = 45.0f;
};
