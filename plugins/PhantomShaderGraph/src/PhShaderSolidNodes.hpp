#pragma once

#include <core/PhColor.hpp>
#include <math/PhVector.hpp>
#include "PhShaderNode.hpp"

// A solid by how far each place is from it (shader_graph_solid.hlsli). A shape
// gives the distance at the position wired into it, or else at the place asked
// about: what moves, turns or repeats the position does so to the shape.

// The place asked about.
class PhShaderSolidPlaceNode : public PhShaderNode {
public:
  PhShaderSolidPlaceNode();
  void write(PhShaderWriter &out) const override;
};

class PhShaderSolidSphereNode : public PhShaderNode {
public:
  PhShaderSolidSphereNode();
  void write(PhShaderWriter &out) const override;
  float radius() const { return _radius; }
  void setRadius(float v) { change(_radius, v, "radius"); }

private:
  float _radius = 0.5f;
};

class PhShaderSolidBoxNode : public PhShaderNode {
public:
  PhShaderSolidBoxNode();
  void write(PhShaderWriter &out) const override;
  const PhVector3f &size() const { return _size; }
  void setSize(const PhVector3f &v) { change(_size, v, "size"); }
  float rounding() const { return _rounding; }
  void setRounding(float v) { change(_rounding, v, "rounding"); }

private:
  PhVector3f _size = PhVector3f(1.0f, 0.4f, 1.0f);
  float _rounding = 0.0f;
};

// Two shapes as one.
class PhShaderSolidCombineNode : public PhShaderNode {
public:
  enum class Operation {
    Union,
    Subtract, // a without b
    Intersect,
  };
  PhShaderSolidCombineNode();
  void write(PhShaderWriter &out) const override;
  Operation operation() const { return _operation; }
  void setOperation(Operation v) { change(_operation, v, "operation"); }
  float blend() const { return _blend; }
  void setBlend(float v) { change(_blend, v, "blend"); }

private:
  Operation _operation = Operation::Union;
  float _blend = 0.2f;
};

// What a solid graph comes to.
class PhShaderSolidOutputNode : public PhShaderOutputNode {
public:
  PhShaderSolidOutputNode();
  void write(PhShaderWriter &out) const override;
  PhShaderGraphProgram::Shading shading() const override {
    return PhShaderGraphProgram::Shading::Solid;
  }

  const PhColor &baseColor() const { return _baseColor; }
  void setBaseColor(const PhColor &v) { change(_baseColor, v, "baseColor"); }
  float metalness() const { return _metalness; }
  void setMetalness(float v) { change(_metalness, v, "metalness"); }
  float roughness() const { return _roughness; }
  void setRoughness(float v) { change(_roughness, v, "roughness"); }
  const PhColor &emission() const { return _emission; }
  void setEmission(const PhColor &v) { change(_emission, v, "emission"); }
  float emissionLuminance() const { return _emissionLuminance; }
  void setEmissionLuminance(float v) {
    change(_emissionLuminance, v, "emissionLuminance");
  }

private:
  PhColor _baseColor = PhColor(0.8f, 0.8f, 0.8f, 1.0f);
  float _metalness = 0.0f;
  float _roughness = 0.5f;
  PhColor _emission = PhColor(0.0f, 0.0f, 0.0f, 1.0f);
  float _emissionLuminance = 1.0f;
};
