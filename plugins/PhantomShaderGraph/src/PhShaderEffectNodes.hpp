#pragma once

#include <math/PhVector.hpp>
#include "PhShaderNode.hpp"

// What is done to a picture as a whole. Each takes a picture -- the layer's own
// when none is wired in -- and gives the colour and the alpha at the pixel, or
// at the UV wired in.

class PhShaderEffectNode : public PhShaderNode {
public:
  void write(PhShaderWriter &out) const final;

protected:
  PhShaderEffectNode(
      const char *name,
      std::initializer_list<std::pair<const char *, const char *>> inputs);
  // The effect as an expression of a Picture and a place, four numbers wide.
  virtual std::string effect(PhShaderWriter &out, const std::string &picture,
                             const std::string &uv) const = 0;
};

// What differs from its surroundings differs more.
class PhShaderSharpenNode : public PhShaderEffectNode {
public:
  PhShaderSharpenNode();
  float radius() const { return _radius; }
  void setRadius(float v) { change(_radius, v, "radius"); }
  float amount() const { return _amount; }
  void setAmount(float v) { change(_amount, v, "amount"); }

protected:
  std::string effect(PhShaderWriter &out, const std::string &picture,
                     const std::string &uv) const override;

private:
  float _radius = 1.0f;
  float _amount = 1.0f;
};

// A blur that stops at edges.
class PhShaderBilateralNode : public PhShaderEffectNode {
public:
  PhShaderBilateralNode();
  float radius() const { return _radius; }
  void setRadius(float v) { change(_radius, v, "radius"); }
  float tolerance() const { return _tolerance; }
  void setTolerance(float v) { change(_tolerance, v, "tolerance"); }
  int samples() const { return _samples; }
  void setSamples(int v);

protected:
  std::string effect(PhShaderWriter &out, const std::string &picture,
                     const std::string &uv) const override;

private:
  float _radius = 8.0f;
  float _tolerance = 0.15f;
  int _samples = 48;
};

// Dabs of paint.
class PhShaderKuwaharaNode : public PhShaderEffectNode {
public:
  PhShaderKuwaharaNode();
  float radius() const { return _radius; }
  void setRadius(float v) { change(_radius, v, "radius"); }

protected:
  std::string effect(PhShaderWriter &out, const std::string &picture,
                     const std::string &uv) const override;

private:
  float _radius = 6.0f;
};

// The colours apart, as a poor lens or a bad cable has them.
class PhShaderRgbShiftNode : public PhShaderEffectNode {
public:
  PhShaderRgbShiftNode();
  const PhVector2f &shift() const { return _shift; }
  void setShift(const PhVector2f &v) { change(_shift, v, "shift"); }

protected:
  std::string effect(PhShaderWriter &out, const std::string &picture,
                     const std::string &uv) const override;

private:
  PhVector2f _shift = PhVector2f(4.0f, 0.0f);
};

// Dots of ink.
class PhShaderHalftoneNode : public PhShaderEffectNode {
public:
  PhShaderHalftoneNode();
  float size() const { return _size; }
  void setSize(float v) { change(_size, v, "dotSize"); }
  float angle() const { return _angle; }
  void setAngle(float v) { change(_angle, v, "angle"); }
  bool colored() const { return _colored; }
  void setColored(bool v) { change(_colored, v, "colored"); }

protected:
  std::string effect(PhShaderWriter &out, const std::string &picture,
                     const std::string &uv) const override;

private:
  float _size = 8.0f;
  float _angle = 30.0f;
  bool _colored = true;
};

// An old video tape.
class PhShaderVhsNode : public PhShaderEffectNode {
public:
  PhShaderVhsNode();
  float amount() const { return _amount; }
  void setAmount(float v) { change(_amount, v, "amount"); }

protected:
  std::string effect(PhShaderWriter &out, const std::string &picture,
                     const std::string &uv) const override;

private:
  float _amount = 1.0f;
};

// A picture that takes its time to go: what moves in it leaves a trail, or
// comes and goes softly.
class PhShaderTrailNode : public PhShaderNode {
public:
  enum class Mode {
    Trail,  // what is brighter stays, and fades
    Smooth, // everything is on its way to what it is now
  };

  PhShaderTrailNode();
  void write(PhShaderWriter &) const override {}
  int drawPicture(PhShaderWriter &out) const override;
  bool holdsData(PhShaderWriter &out) const override;

  Mode mode() const { return _mode; }
  void setMode(Mode v) { change(_mode, v, "mode"); }
  float halfLife() const { return _halfLife; }
  void setHalfLife(float v) { change(_halfLife, v, "halfLife"); }

private:
  Mode _mode = Mode::Trail;
  float _halfLife = 0.3f;
};
