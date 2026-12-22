#pragma once

#include <core/PhColor.hpp>
#include <math/PhVector.hpp>
#include "PhShaderNode.hpp"

// What puts pictures together: one over another, what is cut out of one, where
// one bends another and where it has edges.

// One colour over another, each with its alpha.
class PhShaderBlendNode : public PhShaderNode {
public:
  enum class Mode {
    Normal,
    Add,
    Subtract,
    Multiply,
    Screen,
    Overlay,
    SoftLight,
    HardLight,
    ColorDodge,
    ColorBurn,
    Darken,
    Lighten,
    Difference,
    Exclusion,
  };

  PhShaderBlendNode();
  void write(PhShaderWriter &out) const override;
  Mode mode() const { return _mode; }
  void setMode(Mode v) { change(_mode, v, "mode"); }
  const PhColor &base() const { return _base; }
  void setBase(const PhColor &v) { change(_base, v, "base"); }
  float baseAlpha() const { return _baseAlpha; }
  void setBaseAlpha(float v) { change(_baseAlpha, v, "baseAlpha"); }
  const PhColor &top() const { return _top; }
  void setTop(const PhColor &v) { change(_top, v, "top"); }
  float topAlpha() const { return _topAlpha; }
  void setTopAlpha(float v) { change(_topAlpha, v, "topAlpha"); }
  float amount() const { return _amount; }
  void setAmount(float v) { change(_amount, v, "amount"); }

private:
  Mode _mode = Mode::Normal;
  PhColor _base = PhColor(0.0f, 0.0f, 0.0f, 1.0f);
  float _baseAlpha = 1.0f;
  PhColor _top = PhColor(1.0f, 1.0f, 1.0f, 1.0f);
  float _topAlpha = 1.0f;
  float _amount = 1.0f;
};

// Takes a colour out: a green screen.
class PhShaderChromaKeyNode : public PhShaderNode {
public:
  PhShaderChromaKeyNode();
  void write(PhShaderWriter &out) const override;
  const PhColor &color() const { return _color; }
  void setColor(const PhColor &v) { change(_color, v, "color"); }
  float alpha() const { return _alpha; }
  void setAlpha(float v) { change(_alpha, v, "alpha"); }
  const PhColor &key() const { return _key; }
  void setKey(const PhColor &v) { change(_key, v, "key"); }
  float tolerance() const { return _tolerance; }
  void setTolerance(float v) { change(_tolerance, v, "tolerance"); }
  float softness() const { return _softness; }
  void setSoftness(float v) { change(_softness, v, "softness"); }
  float spill() const { return _spill; }
  void setSpill(float v) { change(_spill, v, "spill"); }

private:
  PhColor _color = PhColor(1.0f, 1.0f, 1.0f, 1.0f);
  float _alpha = 1.0f;
  PhColor _key = PhColor(0.0f, 1.0f, 0.0f, 1.0f);
  float _tolerance = 0.6f;
  float _softness = 0.3f;
  float _spill = 1.0f;
};

// Takes out what is dark, or what is bright.
class PhShaderLumaKeyNode : public PhShaderNode {
public:
  PhShaderLumaKeyNode();
  void write(PhShaderWriter &out) const override;
  const PhColor &color() const { return _color; }
  void setColor(const PhColor &v) { change(_color, v, "color"); }
  float alpha() const { return _alpha; }
  void setAlpha(float v) { change(_alpha, v, "alpha"); }
  float threshold() const { return _threshold; }
  void setThreshold(float v) { change(_threshold, v, "threshold"); }
  float softness() const { return _softness; }
  void setSoftness(float v) { change(_softness, v, "softness"); }
  bool invert() const { return _invert; }
  void setInvert(bool v) { change(_invert, v, "invert"); }

private:
  PhColor _color = PhColor(1.0f, 1.0f, 1.0f, 1.0f);
  float _alpha = 1.0f;
  float _threshold = 0.2f;
  float _softness = 0.1f;
  bool _invert = false;
};

// ── A layer's ────────────────────────────────────────────────────────────────

// Where to read a picture that another one pushes about.
class PhShaderDisplaceNode : public PhShaderNode {
public:
  PhShaderDisplaceNode();
  void write(PhShaderWriter &out) const override;
  const PhVector2f &map() const { return _map; }
  void setMap(const PhVector2f &v) { change(_map, v, "map"); }
  float amount() const { return _amount; }
  void setAmount(float v) { change(_amount, v, "amount"); }
  float middle() const { return _middle; }
  void setMiddle(float v) { change(_middle, v, "middle"); }

private:
  PhVector2f _map = PhVector2f(0.5f, 0.5f);
  float _amount = 20.0f;
  float _middle = 0.5f;
};

// How much of an edge there is in a picture.
class PhShaderEdgeNode : public PhShaderNode {
public:
  PhShaderEdgeNode();
  void write(PhShaderWriter &out) const override;
  float reach() const { return _reach; }
  void setReach(float v) { change(_reach, v, "reach"); }
  float strength() const { return _strength; }
  void setStrength(float v) { change(_strength, v, "strength"); }

private:
  float _reach = 1.0f;
  float _strength = 1.0f;
};
