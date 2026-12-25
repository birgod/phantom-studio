#pragma once

#include "PhShaderTextureNodes.hpp"

// Textures that are more than a picture on a surface: what is all around, a
// film, a solid. Each is still one picture, laid out in a way of its own, so
// that anything can be one: a file, a video, what a camera sees.

// On the sides of a box as large as the world: for what has no UV map.
class PhShaderTriplanarNode : public PhShaderTexturedNode {
public:
  PhShaderTriplanarNode();
  void write(PhShaderWriter &out) const override;
  float scale() const { return _scale; }
  void setScale(float v) { change(_scale, v, "scale"); }
  float sharpness() const { return _sharpness; }
  void setSharpness(float v) { change(_sharpness, v, "sharpness"); }

private:
  float _scale = 1.0f;
  float _sharpness = 4.0f;
};

// Read by a direction, as a cube map is.
class PhShaderPanoramaNode : public PhShaderTexturedNode {
public:
  // As environment.hlsli numbers them.
  enum class Layout { Equirectangular, CubemapCross, Domemaster };

  PhShaderPanoramaNode();
  void write(PhShaderWriter &out) const override;
  Layout layout() const { return _layout; }
  void setLayout(Layout v) { change(_layout, v, "layout"); }

private:
  Layout _layout = Layout::Equirectangular;
};

// One of many pictures in a sheet, in rows from the top left.
class PhShaderSheetNode : public PhShaderTexturedNode {
public:
  using PhShaderTexturedNode::PhShaderTexturedNode;
  int columns() const { return _columns; }
  void setColumns(int v);
  int rows() const { return _rows; }
  void setRows(int v);
  int count() const { return _count; }
  void setCount(int v);

protected:
  // As a call takes them: how many across and down, and how many there are.
  std::string sheet() const;

private:
  int _columns = 4;
  int _rows = 4;
  int _count = 0;
};

class PhShaderFlipbookNode : public PhShaderSheetNode {
public:
  PhShaderFlipbookNode();
  void write(PhShaderWriter &out) const override;
  float frame() const { return _frame; }
  void setFrame(float v) { change(_frame, v, "frame"); }
  bool isBlended() const { return _blended; }
  void setBlended(bool v) { change(_blended, v, "blended"); }

private:
  float _frame = 0.0f;
  bool _blended = false;
};

class PhShaderVolumeNode : public PhShaderSheetNode {
public:
  PhShaderVolumeNode();
  void write(PhShaderWriter &out) const override;
  float scale() const { return _scale; }
  void setScale(float v) { change(_scale, v, "scale"); }
  bool repeats() const { return _repeats; }
  void setRepeats(bool v) { change(_repeats, v, "repeats"); }

private:
  float _scale = 1.0f;
  bool _repeats = true;
};

// Moves a UV so that a flat surface looks as deep as a texture says.
class PhShaderParallaxNode : public PhShaderNode {
public:
  PhShaderParallaxNode();
  void write(PhShaderWriter &out) const override;
  const std::string &texture() const { return _texture; }
  void setTexture(const std::string &v) { change(_texture, v, "texture"); }
  const std::string &description() const { return _description; }
  void setDescription(const std::string &v) {
    change(_description, v, "description");
  }
  float depth() const { return _depth; }
  void setDepth(float v) { change(_depth, v, "depth"); }
  int steps() const { return _steps; }
  void setSteps(int v);

private:
  std::string _texture = "height";
  std::string _description;
  float _depth = 0.05f;
  int _steps = 24;
};
