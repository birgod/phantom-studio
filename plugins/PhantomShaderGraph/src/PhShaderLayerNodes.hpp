#pragma once

#include <core/PhColor.hpp>
#include "PhShaderNode.hpp"

// The nodes only a layer's graph has (PhLayerShaderResource).

// What a layer shows.
class PhShaderLayerOutputNode : public PhShaderOutputNode {
public:
  PhShaderLayerOutputNode();
  void write(PhShaderWriter &out) const override;

  PhShaderGraphProgram::Shading shading() const override {
    return PhShaderGraphProgram::Shading::Layer;
  }

  const PhColor &color() const { return _color; }
  void setColor(const PhColor &v) { change(_color, v, "color"); }
  float opacity() const { return _opacity; }
  void setOpacity(float v) { change(_opacity, v, "opacity"); }

private:
  PhColor _color = PhColor(1.0f, 1.0f, 1.0f, 1.0f);
  float _opacity = 1.0f;
};

// The picture of the layer the graph draws.
class PhShaderPictureNode : public PhShaderNode {
public:
  PhShaderPictureNode();
  void write(PhShaderWriter &out) const override;
};

class PhShaderLayerInfoNode : public PhShaderNode {
public:
  PhShaderLayerInfoNode();
  void write(PhShaderWriter &out) const override;
};
