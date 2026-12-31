#pragma once

#include "font/PhTextLayout.hpp" // PhTextAlign
#include "graph/nodes/geometry/PhGeometryNodes.hpp"
#include "reflection/PhApi.hpp"

#include <algorithm>
#include <cstdint>
#include <string>
#include <vector>

class PhFontResource;
class PhSvgResource;
class PhTextureResource;

// The nodes that make something of a file of the project: a font, a drawing, a
// picture.

class PH_API PhGeometryTextNode : public PhGeometryNode {
public:
  PhGeometryTextNode();
  ~PhGeometryTextNode() override;
  const std::string &text() const { return _text; }
  void setText(const std::string &text) { change(_text, text, "text"); }
  PhRef<PhFontResource> font() const;
  void setFont(PhRef<PhFontResource> font);
  float size() const { return _size; }
  void setSize(float metres) {
    change(_size, std::max(metres, 0.001f), "size");
  }
  float depth() const { return _depth; }
  void setDepth(float metres) {
    change(_depth, std::max(metres, 0.0f), "depth");
  }
  float bevel() const { return _bevel; }
  void setBevel(float metres) {
    change(_bevel, std::max(metres, 0.0f), "bevel");
  }
  // Of the renderer it is drawn with: 0 is its first.
  int sideMaterial() const { return _sideMaterial; }
  void setSideMaterial(int slot) {
    change(_sideMaterial, std::max(slot, 0), "sideMaterial");
  }
  PhTextAlign align() const { return _align; }
  void setAlign(PhTextAlign align) { change(_align, align, "align"); }
  float lineSpacing() const { return _lineSpacing; }
  void setLineSpacing(float lines) {
    change(_lineSpacing, std::max(lines, 0.0f), "lineSpacing");
  }

  Geometry make(PhGeometryMaking &making) const override;
  std::vector<PhRef<PhResource>> resources() const override;

private:
  std::string _text = "Text";
  PhRef<PhFontResource> _font;
  float _size = 0.5f;
  float _depth = 0.1f;
  float _bevel = 0.0f;
  int _sideMaterial = 0;
  PhTextAlign _align = PhTextAlign::Center;
  float _lineSpacing = 1.0f;
};

class PH_API PhGeometrySvgNode : public PhGeometryNode {
public:
  PhGeometrySvgNode();
  ~PhGeometrySvgNode() override;
  PhRef<PhSvgResource> picture() const;
  void setPicture(PhRef<PhSvgResource> picture);
  float size() const { return _size; }
  void setSize(float metres) {
    change(_size, std::max(metres, 0.001f), "size");
  }
  float depth() const { return _depth; }
  void setDepth(float metres) {
    change(_depth, std::max(metres, 0.0f), "depth");
  }
  float bevel() const { return _bevel; }
  void setBevel(float metres) {
    change(_bevel, std::max(metres, 0.0f), "bevel");
  }
  // Of the renderer it is drawn with: 0 is its first.
  int sideMaterial() const { return _sideMaterial; }
  void setSideMaterial(int slot) {
    change(_sideMaterial, std::max(slot, 0), "sideMaterial");
  }

  Geometry make(PhGeometryMaking &making) const override;
  std::vector<PhRef<PhResource>> resources() const override;

private:
  PhRef<PhSvgResource> _picture;
  float _size = 1.0f;
  float _depth = 0.1f;
  float _bevel = 0.0f;
  int _sideMaterial = 0;
};

class PH_API PhGeometryPictureNode : public PhGeometryNode {
public:
  PhGeometryPictureNode();
  ~PhGeometryPictureNode() override;
  PhRef<PhTextureResource> picture() const;
  void setPicture(PhRef<PhTextureResource> picture);
  const std::string &column() const { return _column; }
  void setColumn(const std::string &name) { change(_column, name, "column"); }
  bool brightness() const { return _brightness; }
  void setBrightness(bool alone) { change(_brightness, alone, "brightness"); }

  Geometry make(PhGeometryMaking &making) const override;
  std::vector<PhRef<PhResource>> resources() const override;

private:
  PhRef<PhTextureResource> _picture;
  std::string _column = "color";
  bool _brightness = false;
};
