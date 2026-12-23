#pragma once

#include <math/PhVector.hpp>
#include "PhShaderLayerNodes.hpp"
#include "PhShaderNode.hpp"

#include <functional>
#include <string>

// What is made of a picture as it was a while ago, from the frames kept of it
// (PhShaderGraphHistory).
class PhShaderHistoryNode : public PhShaderNode {
public:
  void write(PhShaderWriter &) const override {}
  bool holdsData(PhShaderWriter &out) const override;

  float seconds() const { return _seconds; }
  void setSeconds(float v) { change(_seconds, v, "seconds"); }
  float longest() const { return _longest; }
  void setLongest(float v);
  float rate() const { return _rate; }
  void setRate(float v);
  bool blend() const { return _blend; }
  void setBlend(bool v) { change(_blend, v, "blend"); }
  PhShaderResolution resolution() const { return _resolution; }
  void setResolution(PhShaderResolution v) {
    change(_resolution, v, "resolution");
  }

  static constexpr float kLongest = 60.0f;

protected:
  PhShaderHistoryNode(const char *name, bool blend);

  // Draws the picture as it was at each place: `place` writes what comes before
  // and gives where it is read, and how long ago of `seconds`, which it is told
  // as an expression.
  struct Moment {
    std::string uv;
    std::string seconds;
  };
  int drawMoments(
      PhShaderWriter &out, bool holds,
      const std::function<Moment(const std::string &seconds)> &place) const;

private:
  float _seconds = 1.0f;
  float _longest = 2.0f;
  float _rate = 60.0f;
  bool _blend = false;
  PhShaderResolution _resolution = PhShaderResolution::Full;
};

// A picture some time later: all of it, or each place by a time of its own.
class PhShaderDelayNode : public PhShaderHistoryNode {
public:
  PhShaderDelayNode();
  int drawPicture(PhShaderWriter &out) const override;
};

// A picture that is of another moment at each place.
class PhShaderSlitScanNode : public PhShaderHistoryNode {
public:
  enum class Pattern {
    Line,   // later and later along a direction
    Circle, // out from a point
    Slit,   // along a direction too, and all of it from one line of the picture
  };

  PhShaderSlitScanNode();
  int drawPicture(PhShaderWriter &out) const override;

  Pattern pattern() const { return _pattern; }
  void setPattern(Pattern v) { change(_pattern, v, "pattern"); }
  float angle() const { return _angle; }
  void setAngle(float v) { change(_angle, v, "angle"); }
  const PhVector2f &center() const { return _center; }
  void setCenter(const PhVector2f &v) { change(_center, v, "center"); }
  bool reversed() const { return _reversed; }
  void setReversed(bool v) { change(_reversed, v, "reversed"); }

private:
  Pattern _pattern = Pattern::Line;
  float _angle = 270.0f;
  PhVector2f _center{0.5f, 0.5f};
  bool _reversed = false;
};
