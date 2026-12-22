#pragma once

#include "PhShaderNode.hpp"

// A shader graph's textures: each is one a material sets, by its name.

class PhShaderTextureNode : public PhShaderNode {
public:
  // What the texture's numbers are.
  enum class Content { Color, Data };

  PhShaderTextureNode();
  void write(PhShaderWriter &out) const override;
  const std::string &texture() const { return _texture; }
  void setTexture(const std::string &v) { change(_texture, v, "texture"); }
  const std::string &description() const { return _description; }
  void setDescription(const std::string &v) {
    change(_description, v, "description");
  }
  Content content() const { return _content; }
  void setContent(Content v) { change(_content, v, "content"); }

private:
  std::string _texture = "texture";
  std::string _description;
  Content _content = Content::Color;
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

class PhShaderCheckerNode : public PhShaderNode {
public:
  PhShaderCheckerNode();
  void write(PhShaderWriter &out) const override;
  float scale() const { return _scale; }
  void setScale(float v) { change(_scale, v, "scale"); }

private:
  float _scale = 8.0f;
};
