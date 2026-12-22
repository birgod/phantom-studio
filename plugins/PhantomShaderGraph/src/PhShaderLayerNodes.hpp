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

// ── Pictures on wires ────────────────────────────────────────────────────────

// How large a picture is drawn, for the layer's own size.
enum class PhShaderResolution { Full = 1, Half = 2, Quarter = 4, Eighth = 8 };

// Draws what is wired into it as a picture.
class PhShaderPassNode : public PhShaderNode {
public:
  enum class Content { Color, Data };

  PhShaderPassNode();
  void write(PhShaderWriter &) const override {}
  int drawPicture(PhShaderWriter &out) const override;

  const PhColor &color() const { return _color; }
  void setColor(const PhColor &v) { change(_color, v, "color"); }
  float alpha() const { return _alpha; }
  void setAlpha(float v) { change(_alpha, v, "alpha"); }
  PhShaderResolution resolution() const { return _resolution; }
  void setResolution(PhShaderResolution v) {
    change(_resolution, v, "resolution");
  }
  bool holdsData(PhShaderWriter &) const override {
    return _content == Content::Data;
  }
  Content content() const { return _content; }
  void setContent(Content v) { change(_content, v, "content"); }

private:
  PhColor _color = PhColor(0.0f, 0.0f, 0.0f, 1.0f);
  float _alpha = 1.0f;
  PhShaderResolution _resolution = PhShaderResolution::Full;
  Content _content = Content::Color;
};

// A place in a picture.
class PhShaderSampleNode : public PhShaderNode {
public:
  PhShaderSampleNode();
  void write(PhShaderWriter &out) const override;
};

// A picture, blurred as far as one likes for about the same cost.
class PhShaderGaussianBlurNode : public PhShaderNode {
public:
  PhShaderGaussianBlurNode();
  void write(PhShaderWriter &) const override {}
  int drawPicture(PhShaderWriter &out) const override;
  bool holdsData(PhShaderWriter &out) const override;

  float radius() const { return _radius; }
  void setRadius(float v) { change(_radius, v, "radius"); }
  PhShaderResolution resolution() const { return _resolution; }
  void setResolution(PhShaderResolution v) {
    change(_resolution, v, "resolution");
  }

private:
  float _radius = 32.0f;
  PhShaderResolution _resolution = PhShaderResolution::Full;
};

// ── From frame to frame ──────────────────────────────────────────────────────

// A picture as it was a frame earlier: what makes a loop of wires one that can
// be drawn.
class PhShaderFeedbackNode : public PhShaderNode {
public:
  PhShaderFeedbackNode();
  void write(PhShaderWriter &) const override {}
  int drawPicture(PhShaderWriter &out) const override;
  bool holdsData(PhShaderWriter &out) const override;
};

// How long the frame took, for what moves or fades by it to do so alike at any
// frame rate.
class PhShaderFrameTimeNode : public PhShaderNode {
public:
  PhShaderFrameTimeNode();
  void write(PhShaderWriter &out) const override;
  float halfLife() const { return _halfLife; }
  void setHalfLife(float v) { change(_halfLife, v, "halfLife"); }

private:
  float _halfLife = 0.5f;
};
