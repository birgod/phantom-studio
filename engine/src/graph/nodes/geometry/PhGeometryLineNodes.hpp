#pragma once

#include "graph/nodes/geometry/PhGeometryNodes.hpp"
#include "reflection/PhApi.hpp"

#include <algorithm>
#include <cstdint>
#include <string>

enum class PhGeometryAxis : uint8_t;

// The nodes that draw lines, and make surfaces of them (PhGeometryLines).

class PH_API PhGeometrySplineNode : public PhGeometryNode {
public:
  PhGeometrySplineNode();
  float step() const { return _step; }
  void setStep(float metres) {
    change(_step, std::max(metres, 0.0001f), "step");
  }

  Geometry make(PhGeometryMaking &making) const override;
  bool readsSpline() const override { return true; }

private:
  float _step = 0.05f;
};

class PH_API PhGeometryCurveNode : public PhGeometryNode {
public:
  PhGeometryCurveNode();
  const std::string &points() const { return _points; }
  void setPoints(const std::string &points) {
    change(_points, points, "points");
  }
  bool round() const { return _round; }
  void setRound(bool round) { change(_round, round, "round"); }
  bool isClosed() const { return _closed; }
  void setClosed(bool closed) { change(_closed, closed, "closed"); }
  float step() const { return _step; }
  void setStep(float metres) {
    change(_step, std::max(metres, 0.0001f), "step");
  }

  Geometry make(PhGeometryMaking &making) const override;

private:
  std::string _points = "0, 0, 0\n0.3, 0.5, 0\n0, 1, 0";
  bool _round = true;
  bool _closed = false;
  float _step = 0.05f;
};

class PH_API PhGeometryResampleNode : public PhGeometryNode {
public:
  PhGeometryResampleNode();
  int count() const { return _count; }
  void setCount(int count) {
    change(_count, std::clamp(count, 0, 1'000'000), "count");
    notifyPropertyChanged("isBySpacing");
  }
  float spacing() const { return _spacing; }
  void setSpacing(float metres) {
    change(_spacing, std::max(metres, 0.0001f), "spacing");
  }
  bool isBySpacing() const { return _count == 0; }
  bool round() const { return _round; }
  void setRound(bool round) { change(_round, round, "round"); }

  Geometry make(PhGeometryMaking &making) const override;

private:
  int _count = 0;
  float _spacing = 0.1f;
  bool _round = false;
};

class PH_API PhGeometryCarveNode : public PhGeometryNode {
public:
  PhGeometryCarveNode();
  float from() const { return _from; }
  void setFrom(float share) {
    change(_from, std::clamp(share, 0.0f, 1.0f), "from");
  }
  float to() const { return _to; }
  void setTo(float share) { change(_to, std::clamp(share, 0.0f, 1.0f), "to"); }

  Geometry make(PhGeometryMaking &making) const override;

private:
  float _from = 0.0f;
  float _to = 1.0f;
};

// ── Surfaces of them ─────────────────────────────────────────────────────────

class PH_API PhGeometrySweepNode : public PhGeometryNode {
public:
  PhGeometrySweepNode();
  float radius() const { return _radius; }
  void setRadius(float metres) {
    change(_radius, std::max(metres, 0.0f), "radius");
  }
  int sides() const { return _sides; }
  void setSides(int sides) {
    change(_sides, std::clamp(sides, 3, 512), "sides");
  }
  float turns() const { return _turns; }
  void setTurns(float degrees) { change(_turns, degrees, "turns"); }
  bool hasCaps() const { return _caps; }
  void setHasCaps(bool caps) { change(_caps, caps, "caps"); }
  float crease() const { return _crease; }
  void setCrease(float degrees) {
    change(_crease, std::clamp(degrees, 0.0f, 180.0f), "crease");
  }

  Geometry make(PhGeometryMaking &making) const override;

private:
  float _radius = 0.05f;
  int _sides = 12;
  float _turns = 0.0f;
  bool _caps = true;
  float _crease = 40.0f;
};

class PH_API PhGeometrySpinNode : public PhGeometryNode {
public:
  PhGeometrySpinNode();
  PhGeometryAxis axis() const { return _axis; }
  void setAxis(PhGeometryAxis axis) { change(_axis, axis, "axis"); }
  int steps() const { return _steps; }
  void setSteps(int steps) {
    change(_steps, std::clamp(steps, 1, 4096), "steps");
  }
  float angle() const { return _angle; }
  void setAngle(float degrees) { change(_angle, degrees, "angle"); }
  float rise() const { return _rise; }
  void setRise(float metres) { change(_rise, metres, "rise"); }
  float crease() const { return _crease; }
  void setCrease(float degrees) {
    change(_crease, std::clamp(degrees, 0.0f, 180.0f), "crease");
  }

  Geometry make(PhGeometryMaking &making) const override;

private:
  PhGeometryAxis _axis{1}; // Y
  int _steps = 32;
  float _angle = 360.0f;
  float _rise = 0.0f;
  float _crease = 40.0f;
};

class PH_API PhGeometryFillNode : public PhGeometryNode {
public:
  PhGeometryFillNode();
  Geometry make(PhGeometryMaking &making) const override;
};

enum class PhGeometryEdgeKind : uint8_t { All, Sharp, Border };

class PH_API PhGeometryEdgesNode : public PhGeometryNode {
public:
  PhGeometryEdgesNode();
  PhGeometryEdgeKind kind() const { return _kind; }
  void setKind(PhGeometryEdgeKind kind) { change(_kind, kind, "kind"); }
  float over() const { return _over; }
  void setOver(float degrees) {
    change(_over, std::clamp(degrees, 0.0f, 180.0f), "over");
  }

  Geometry make(PhGeometryMaking &making) const override;

private:
  PhGeometryEdgeKind _kind = PhGeometryEdgeKind::All;
  float _over = 30.0f;
};

class PH_API PhGeometryPathNode : public PhGeometryNode {
public:
  PhGeometryPathNode();
  const std::string &from() const { return _from; }
  void setFrom(const std::string &formula) { change(_from, formula, "from"); }
  const std::string &to() const { return _to; }
  void setTo(const std::string &formula) { change(_to, formula, "to"); }

  Geometry make(PhGeometryMaking &making) const override;
  std::vector<std::string> formulas() const override { return {_from, _to}; }

private:
  std::string _from = "index == count - 1";
  std::string _to = "index == 0";
};

// ── What grows ───────────────────────────────────────────────────────────────

class PH_API PhGeometryGrowNode : public PhGeometryNode {
public:
  PhGeometryGrowNode();
  const std::string &start() const { return _start; }
  void setStart(const std::string &text) { change(_start, text, "start"); }
  const std::string &rules() const { return _rules; }
  void setRules(const std::string &rules) { change(_rules, rules, "rules"); }
  int times() const { return _times; }
  void setTimes(int times) {
    change(_times, std::clamp(times, 0, 30), "times");
  }
  float length() const { return _length; }
  void setLength(float metres) { change(_length, metres, "length"); }
  float angle() const { return _angle; }
  void setAngle(float degrees) { change(_angle, degrees, "angle"); }
  float thinner() const { return _thinner; }
  void setThinner(float times) {
    change(_thinner, std::max(times, 0.0f), "thinner");
  }
  float shorter() const { return _shorter; }
  void setShorter(float times) {
    change(_shorter, std::max(times, 0.0f), "shorter");
  }
  float spread() const { return _spread; }
  void setSpread(float share) {
    change(_spread, std::clamp(share, 0.0f, 1.0f), "spread");
  }
  int seed() const { return _seed; }
  void setSeed(int seed) { change(_seed, seed, "seed"); }

  Geometry make(PhGeometryMaking &making) const override;

private:
  // A tree: a shoot parts into three, each turned on from the last.
  std::string _start = "FFA";
  std::string _rules = "A = [&F\"!AL]/////[&F\"!AL]///////[&F\"!AL]";
  int _times = 5;
  float _length = 0.25f;
  float _angle = 25.0f;
  float _thinner = 0.7f;
  float _shorter = 0.85f;
  float _spread = 0.2f;
  int _seed = 0;
};
