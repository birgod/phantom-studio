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
  // Whether it reads smaller levels of the picture, which are drawn for it.
  virtual bool readsSmaller() const { return false; }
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

// Light parts grow, or shrink.
class PhShaderGrowNode : public PhShaderEffectNode {
public:
  PhShaderGrowNode();
  float radius() const { return _radius; }
  void setRadius(float v) { change(_radius, v, "radius"); }

protected:
  std::string effect(PhShaderWriter &out, const std::string &picture,
                     const std::string &uv) const override;

private:
  float _radius = 4.0f;
};

// Specks go, edges stay.
class PhShaderMedianNode : public PhShaderEffectNode {
public:
  PhShaderMedianNode();
  float radius() const { return _radius; }
  void setRadius(float v) { change(_radius, v, "radius"); }

protected:
  std::string effect(PhShaderWriter &out, const std::string &picture,
                     const std::string &uv) const override;

private:
  float _radius = 2.0f;
};

// Lines of light out of what is bright.
class PhShaderStreaksNode : public PhShaderEffectNode {
public:
  PhShaderStreaksNode();
  float threshold() const { return _threshold; }
  void setThreshold(float v) { change(_threshold, v, "threshold"); }
  float length() const { return _length; }
  void setLength(float v) { change(_length, v, "length"); }
  float lines() const { return _lines; }
  void setLines(float v) { change(_lines, v, "lines"); }
  float angle() const { return _angle; }
  void setAngle(float v) { change(_angle, v, "angle"); }
  float strength() const { return _strength; }
  void setStrength(float v) { change(_strength, v, "strength"); }

protected:
  std::string effect(PhShaderWriter &out, const std::string &picture,
                     const std::string &uv) const override;
  bool readsSmaller() const override { return true; }

private:
  float _threshold = 0.7f;
  float _length = 120.0f;
  float _lines = 2.0f;
  float _angle = 0.0f;
  float _strength = 1.0f;
};

// Light that goes to and fro in a lens.
class PhShaderLensFlareNode : public PhShaderEffectNode {
public:
  PhShaderLensFlareNode();
  float threshold() const { return _threshold; }
  void setThreshold(float v) { change(_threshold, v, "threshold"); }
  float ghosts() const { return _ghosts; }
  void setGhosts(float v) { change(_ghosts, v, "ghosts"); }
  float spread() const { return _spread; }
  void setSpread(float v) { change(_spread, v, "spread"); }
  float halo() const { return _halo; }
  void setHalo(float v) { change(_halo, v, "halo"); }
  float fringe() const { return _fringe; }
  void setFringe(float v) { change(_fringe, v, "fringe"); }
  float strength() const { return _strength; }
  void setStrength(float v) { change(_strength, v, "strength"); }

protected:
  std::string effect(PhShaderWriter &out, const std::string &picture,
                     const std::string &uv) const override;
  bool readsSmaller() const override { return true; }

private:
  float _threshold = 0.8f;
  float _ghosts = 4.0f;
  float _spread = 1.2f;
  float _halo = 0.4f;
  float _fringe = 0.03f;
  float _strength = 0.3f;
};

// Blocks of the picture that are not where they belong.
class PhShaderBlockGlitchNode : public PhShaderEffectNode {
public:
  PhShaderBlockGlitchNode();
  float amount() const { return _amount; }
  void setAmount(float v) { change(_amount, v, "amount"); }
  float blockSize() const { return _blockSize; }
  void setBlockSize(float v) { change(_blockSize, v, "blockSize"); }
  float rate() const { return _rate; }
  void setRate(float v) { change(_rate, v, "rate"); }

protected:
  std::string effect(PhShaderWriter &out, const std::string &picture,
                     const std::string &uv) const override;

private:
  float _amount = 0.3f;
  float _blockSize = 48.0f;
  float _rate = 12.0f;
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

// An old screen.
class PhShaderCrtNode : public PhShaderEffectNode {
public:
  PhShaderCrtNode();
  float lines() const { return _lines; }
  void setLines(float v) { change(_lines, v, "lines"); }
  float curve() const { return _curve; }
  void setCurve(float v) { change(_curve, v, "curve"); }
  float amount() const { return _amount; }
  void setAmount(float v) { change(_amount, v, "amount"); }

protected:
  std::string effect(PhShaderWriter &out, const std::string &picture,
                     const std::string &uv) const override;

private:
  float _lines = 240.0f;
  float _curve = 0.3f;
  float _amount = 1.0f;
};

// The pixels of a row in order, from dark to bright.
class PhShaderPixelSortNode : public PhShaderEffectNode {
public:
  PhShaderPixelSortNode();
  float threshold() const { return _threshold; }
  void setThreshold(float v) { change(_threshold, v, "threshold"); }
  float length() const { return _length; }
  void setLength(float v) { change(_length, v, "length"); }
  bool vertical() const { return _vertical; }
  void setVertical(bool v) { change(_vertical, v, "vertical"); }
  bool reversed() const { return _reversed; }
  void setReversed(bool v) { change(_reversed, v, "reversed"); }

protected:
  std::string effect(PhShaderWriter &out, const std::string &picture,
                     const std::string &uv) const override;

private:
  float _threshold = 0.4f;
  float _length = 100.0f;
  bool _vertical = false;
  bool _reversed = false;
};

// Strokes that follow a noise or the picture.
class PhShaderFlowNode : public PhShaderEffectNode {
public:
  enum class Follow { Contours, Noise };

  PhShaderFlowNode();
  Follow follow() const { return _follow; }
  void setFollow(Follow v) { change(_follow, v, "follow"); }
  float reach() const { return _reach; }
  void setReach(float v) { change(_reach, v, "reach"); }
  float strokeSize() const { return _strokeSize; }
  void setStrokeSize(float v) { change(_strokeSize, v, "strokeSize"); }
  float speed() const { return _speed; }
  void setSpeed(float v) { change(_speed, v, "speed"); }

protected:
  std::string effect(PhShaderWriter &out, const std::string &picture,
                     const std::string &uv) const override;

private:
  Follow _follow = Follow::Contours;
  float _reach = 40.0f;
  float _strokeSize = 60.0f;
  float _speed = 0.0f;
};

// A blur along a line.
class PhShaderDirectionalBlurNode : public PhShaderEffectNode {
public:
  PhShaderDirectionalBlurNode();
  float radius() const { return _radius; }
  void setRadius(float v) { change(_radius, v, "radius"); }
  float angle() const { return _angle; }
  void setAngle(float v) { change(_angle, v, "angle"); }

protected:
  std::string effect(PhShaderWriter &out, const std::string &picture,
                     const std::string &uv) const override;

private:
  float _radius = 20.0f;
  float _angle = 0.0f;
};

// A blur out from a point, or around it.
class PhShaderRadialBlurNode : public PhShaderEffectNode {
public:
  PhShaderRadialBlurNode();
  const PhVector2f &center() const { return _center; }
  void setCenter(const PhVector2f &v) { change(_center, v, "center"); }
  float amount() const { return _amount; }
  void setAmount(float v) { change(_amount, v, "amount"); }
  bool around() const { return _around; }
  void setAround(bool v) { change(_around, v, "around"); }

protected:
  std::string effect(PhShaderWriter &out, const std::string &picture,
                     const std::string &uv) const override;

private:
  PhVector2f _center = PhVector2f(0.5f, 0.5f);
  float _amount = 0.2f;
  bool _around = false;
};

// Sharp in a band across it.
class PhShaderTiltShiftNode : public PhShaderEffectNode {
public:
  PhShaderTiltShiftNode();
  float place() const { return _place; }
  void setPlace(float v) { change(_place, v, "place"); }
  float bandWidth() const { return _bandWidth; }
  void setBandWidth(float v) { change(_bandWidth, v, "bandWidth"); }
  float angle() const { return _angle; }
  void setAngle(float v) { change(_angle, v, "angle"); }
  float radius() const { return _radius; }
  void setRadius(float v) { change(_radius, v, "radius"); }

protected:
  std::string effect(PhShaderWriter &out, const std::string &picture,
                     const std::string &uv) const override;

private:
  float _place = 0.5f;
  float _bandWidth = 0.2f;
  float _angle = 0.0f;
  float _radius = 12.0f;
};

// Few levels of each colour.
class PhShaderPosterizeNode : public PhShaderEffectNode {
public:
  PhShaderPosterizeNode();
  float levels() const { return _levels; }
  void setLevels(float v) { change(_levels, v, "levels"); }
  float dither() const { return _dither; }
  void setDither(float v) { change(_dither, v, "dither"); }
  float dotSize() const { return _dotSize; }
  void setDotSize(float v) { change(_dotSize, v, "dotSize"); }

protected:
  std::string effect(PhShaderWriter &out, const std::string &picture,
                     const std::string &uv) const override;

private:
  float _levels = 4.0f;
  float _dither = 1.0f;
  float _dotSize = 2.0f;
};

// A picture made of small ones of itself.
class PhShaderPictureMosaicNode : public PhShaderEffectNode {
public:
  PhShaderPictureMosaicNode();
  float count() const { return _count; }
  void setCount(float v) { change(_count, v, "count"); }
  float tint() const { return _tint; }
  void setTint(float v) { change(_tint, v, "tint"); }

protected:
  std::string effect(PhShaderWriter &out, const std::string &picture,
                     const std::string &uv) const override;
  bool readsSmaller() const override { return true; }

private:
  float _count = 24.0f;
  float _tint = 0.8f;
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
