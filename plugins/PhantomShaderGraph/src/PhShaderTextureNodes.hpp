#pragma once

#include <core/PhColor.hpp>
#include <core/PhGradient.hpp>
#include "PhShaderNode.hpp"

// A shader graph's textures: each is one a material sets, by its name.

// One that gives what such a texture has somewhere.
class PhShaderTexturedNode : public PhShaderNode {
public:
  // What the texture's numbers are.
  enum class Content { Color, Data };

  using PhShaderNode::PhShaderNode;
  const std::string &texture() const { return _texture; }
  void setTexture(const std::string &v) { change(_texture, v, "texture"); }
  const std::string &description() const { return _description; }
  void setDescription(const std::string &v) {
    change(_description, v, "description");
  }
  Content content() const { return _content; }
  void setContent(Content v) { change(_content, v, "content"); }

protected:
  void addOutputs();
  // Its slot; -1 when there is no room.
  int slot(PhShaderWriter &out) const;
  // Sets them all, from what was read of it: an expression.
  void give(PhShaderWriter &out, int slot, const std::string &sampled) const;

private:
  std::string _texture = "texture";
  std::string _description;
  Content _content = Content::Color;
};

class PhShaderTextureNode : public PhShaderTexturedNode {
public:
  PhShaderTextureNode();
  void write(PhShaderWriter &out) const override;
  float bias() const { return _bias; }
  void setBias(float v) { change(_bias, v, "bias"); }

private:
  float _bias = 0.0f;
};

class PhShaderNormalMapNode : public PhShaderNode {
public:
  PhShaderNormalMapNode();
  void write(PhShaderWriter &out) const override;
  const std::string &texture() const { return _texture; }
  void setTexture(const std::string &v) { change(_texture, v, "texture"); }
  const std::string &description() const { return _description; }
  void setDescription(const std::string &v) {
    change(_description, v, "description");
  }
  float strength() const { return _strength; }
  void setStrength(float v) { change(_strength, v, "strength"); }

private:
  std::string _texture = "normalMap";
  std::string _description;
  float _strength = 1.0f;
};

class PhShaderNoiseNode : public PhShaderNode {
public:
  PhShaderNoiseNode();
  void write(PhShaderWriter &out) const override;
  float scale() const { return _scale; }
  void setScale(float v) { change(_scale, v, "scale"); }
  int octaves() const { return _octaves; }
  void setOctaves(int v);

private:
  float _scale = 5.0f;
  int _octaves = 3;
};

class PhShaderCurlNoiseNode : public PhShaderNode {
public:
  PhShaderCurlNoiseNode();
  void write(PhShaderWriter &out) const override;
  float scale() const { return _scale; }
  void setScale(float v) { change(_scale, v, "scale"); }
  float speed() const { return _speed; }
  void setSpeed(float v) { change(_speed, v, "speed"); }
  float strength() const { return _strength; }
  void setStrength(float v) { change(_strength, v, "strength"); }

private:
  float _scale = 1.0f;
  float _speed = 0.2f;
  float _strength = 1.0f;
};

class PhShaderCheckerNode : public PhShaderNode {
public:
  PhShaderCheckerNode();
  void write(PhShaderWriter &out) const override;
  float scale() const { return _scale; }
  void setScale(float v) { change(_scale, v, "scale"); }

private:
  float _scale = 8.0f;
};

class PhShaderGradientNode : public PhShaderNode {
public:
  enum class Shape { Linear, Radial, Angular };

  PhShaderGradientNode();
  void write(PhShaderWriter &out) const override;
  Shape shape() const { return _shape; }
  void setShape(Shape v) { change(_shape, v, "shape"); }
  const PhColor &from() const { return _from; }
  void setFrom(const PhColor &v) { change(_from, v, "from"); }
  const PhColor &to() const { return _to; }
  void setTo(const PhColor &v) { change(_to, v, "to"); }
  float angle() const { return _angle; }
  void setAngle(float v) { change(_angle, v, "angle"); }

private:
  Shape _shape = Shape::Linear;
  PhColor _from = PhColor(0.0f, 0.0f, 0.0f, 1.0f);
  PhColor _to = PhColor(1.0f, 1.0f, 1.0f, 1.0f);
  float _angle = 0.0f;
};

// Any number of colours along a line, where Gradient has two.
class PhShaderGradientMapNode : public PhShaderNode {
public:
  PhShaderGradientMapNode();
  void write(PhShaderWriter &out) const override;
  const PhGradient &gradient() const { return _gradient; }
  void setGradient(const PhGradient &v) { change(_gradient, v, "gradient"); }

private:
  PhGradient _gradient{{{0.0f, PhColor(0.0f, 0.0f, 0.0f, 1.0f)},
                        {1.0f, PhColor(1.0f, 1.0f, 1.0f, 1.0f)}}};
};
