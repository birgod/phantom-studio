#pragma once

#include <math/PhVector.hpp>
#include "PhShaderNode.hpp"

// The thing the surface is of, and which way the surface lies.

// Where that is.
class PhShaderObjectNode : public PhShaderNode {
public:
  PhShaderObjectNode();
  void write(PhShaderWriter &out) const override;
};

// Which of its two sides is seen.
class PhShaderSideNode : public PhShaderNode {
public:
  PhShaderSideNode();
  void write(PhShaderWriter &out) const override;
};

// The ways the texture's picture goes on it.
class PhShaderTangentNode : public PhShaderNode {
public:
  PhShaderTangentNode();
  void write(PhShaderWriter &out) const override;
};

// Out of one space into another.
class PhShaderTransformNode : public PhShaderNode {
public:
  enum class Space { World, Object, Surface };
  enum class Kind { Position, Direction, Normal };
  PhShaderTransformNode();
  void write(PhShaderWriter &out) const override;
  const PhVector3f &in() const { return _in; }
  void setIn(const PhVector3f &v) { change(_in, v, "in"); }
  Kind kind() const { return _kind; }
  void setKind(Kind v) { change(_kind, v, "kind"); }
  Space from() const { return _from; }
  void setFrom(Space v) { change(_from, v, "from"); }
  Space to() const { return _to; }
  void setTo(Space v) { change(_to, v, "to"); }

private:
  PhVector3f _in = PhVector3f::Zero();
  Kind _kind = Kind::Position;
  Space _from = Space::World;
  Space _to = Space::Object;
};
