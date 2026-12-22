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

// The picture, blurred.
class PhShaderBlurNode : public PhShaderNode {
public:
  PhShaderBlurNode();
  void write(PhShaderWriter &out) const override;
  float radius() const { return _radius; }
  void setRadius(float v) { change(_radius, v, "radius"); }
  int samples() const { return _samples; }
  void setSamples(int v);

private:
  float _radius = 8.0f;
  int _samples = 32;
};
