#pragma once

#include <math/PhVector.hpp>
#include "PhShaderNode.hpp"

// Vectors: their directions, and the numbers they are made of.

class PhShaderVectorMathNode : public PhShaderNode {
public:
  enum class Operation { Dot, Cross, Distance, Reflect };
  PhShaderVectorMathNode();
  void write(PhShaderWriter &out) const override;
  Operation operation() const { return _operation; }
  void setOperation(Operation v) { change(_operation, v, "operation"); }
  const PhVector3f &a() const { return _a; }
  void setA(const PhVector3f &v) { change(_a, v, "a"); }
  const PhVector3f &b() const { return _b; }
  void setB(const PhVector3f &v) { change(_b, v, "b"); }

private:
  Operation _operation = Operation::Dot;
  PhVector3f _a = PhVector3f::Zero();
  PhVector3f _b = PhVector3f::Zero();
};

class PhShaderNormalizeNode : public PhShaderNode {
public:
  PhShaderNormalizeNode();
  void write(PhShaderWriter &out) const override;
  const PhVector3f &in() const { return _in; }
  void setIn(const PhVector3f &v) { change(_in, v, "in"); }

private:
  PhVector3f _in = PhVector3f(0.0f, 1.0f, 0.0f);
};

// About an axis.
class PhShaderTurnNode : public PhShaderNode {
public:
  PhShaderTurnNode();
  void write(PhShaderWriter &out) const override;
  const PhVector3f &axis() const { return _axis; }
  void setAxis(const PhVector3f &v) { change(_axis, v, "axis"); }
  const PhVector3f &center() const { return _center; }
  void setCenter(const PhVector3f &v) { change(_center, v, "center"); }
  float angle() const { return _angle; }
  void setAngle(float v) { change(_angle, v, "angle"); }

private:
  PhVector3f _axis = PhVector3f(0.0f, 1.0f, 0.0f);
  PhVector3f _center = PhVector3f::Zero();
  float _angle = 0.0f;
};

class PhShaderSplitNode : public PhShaderNode {
public:
  PhShaderSplitNode();
  void write(PhShaderWriter &out) const override;
};

class PhShaderCombineNode : public PhShaderNode {
public:
  PhShaderCombineNode();
  void write(PhShaderWriter &out) const override;
  float x() const { return _x; }
  void setX(float v) { change(_x, v, "x"); }
  float y() const { return _y; }
  void setY(float v) { change(_y, v, "y"); }
  float z() const { return _z; }
  void setZ(float v) { change(_z, v, "z"); }
  float w() const { return _w; }
  void setW(float v) { change(_w, v, "w"); }

private:
  float _x = 0.0f;
  float _y = 0.0f;
  float _z = 0.0f;
  float _w = 1.0f;
};

class PhShaderFresnelNode : public PhShaderNode {
public:
  PhShaderFresnelNode();
  void write(PhShaderWriter &out) const override;
  float power() const { return _power; }
  void setPower(float v) { change(_power, v, "power"); }

private:
  float _power = 5.0f;
};
