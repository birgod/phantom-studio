#pragma once

#include "core/PhBreakPattern.hpp"
#include "graph/nodes/geometry/PhGeometryNodes.hpp"
#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"

#include <algorithm>
#include <cstdint>
#include <string>
#include <utility>

// The nodes that give a geometry other faces, or the ones it has another look:
// what the mesh modifiers do to a mesh, here to a part of it, or more than once
// (PhGeometryRebuild).

enum class PhGeometryAxis : uint8_t { X, Y, Z };

class PH_API PhGeometrySubdivideNode : public PhGeometryNode {
public:
  PhGeometrySubdivideNode();
  int levels() const { return _levels; }
  void setLevels(int levels) {
    change(_levels, std::clamp(levels, 0, 7), "levels");
  }
  bool round() const { return _round; }
  void setRound(bool round) { change(_round, round, "round"); }
  float crease() const { return _crease; }
  void setCrease(float degrees) {
    change(_crease, std::clamp(degrees, 0.0f, 180.0f), "crease");
  }

  Geometry make(PhGeometryMaking &making) const override;

private:
  int _levels = 1;
  bool _round = true;
  float _crease = 180.0f;
};

class PH_API PhGeometrySmoothNode : public PhGeometryWhereNode {
public:
  PhGeometrySmoothNode();
  int times() const { return _times; }
  void setTimes(int times) {
    change(_times, std::clamp(times, 0, 200), "times");
  }
  float strength() const { return _strength; }
  void setStrength(float strength) {
    change(_strength, std::clamp(strength, 0.0f, 1.0f), "strength");
  }
  bool keepsVolume() const { return _keepsVolume; }
  void setKeepsVolume(bool keeps) { change(_keepsVolume, keeps, "keepVolume"); }

  Geometry make(PhGeometryMaking &making) const override;

private:
  int _times = 10;
  float _strength = 0.5f;
  bool _keepsVolume = true;
};

enum class PhGeometryFacing : uint8_t { Keep, Outward, Inward };

class PH_API PhGeometryNormalsNode : public PhGeometryNode {
public:
  PhGeometryNormalsNode();
  float crease() const { return _crease; }
  void setCrease(float degrees) {
    change(_crease, std::clamp(degrees, 0.0f, 180.0f), "crease");
  }
  PhGeometryFacing facing() const { return _facing; }
  void setFacing(PhGeometryFacing facing) { change(_facing, facing, "facing"); }

  Geometry make(PhGeometryMaking &making) const override;

private:
  float _crease = 30.0f;
  PhGeometryFacing _facing = PhGeometryFacing::Keep;
};

enum class PhGeometryDeform : uint8_t { Twist, Bend, Taper };

class PH_API PhGeometryDeformNode : public PhGeometryWhereNode {
public:
  PhGeometryDeformNode();
  PhGeometryDeform kind() const { return _kind; }
  void setKind(PhGeometryDeform kind);
  PhGeometryAxis axis() const { return _axis; }
  void setAxis(PhGeometryAxis axis) { change(_axis, axis, "axis"); }
  float angle() const { return _angle; }
  void setAngle(float degrees) { change(_angle, degrees, "angle"); }
  float direction() const { return _direction; }
  void setDirection(float degrees) { change(_direction, degrees, "direction"); }
  // ⚠️ Not "width": that is how wide the box of any node is drawn.
  float endWidth() const { return _endWidth; }
  void setEndWidth(float width) { change(_endWidth, width, "endWidth"); }
  float from() const { return _from; }
  void setFrom(float share) {
    change(_from, std::clamp(share, 0.0f, 1.0f), "from");
  }
  float to() const { return _to; }
  void setTo(float share) { change(_to, std::clamp(share, 0.0f, 1.0f), "to"); }
  bool turns() const { return _kind != PhGeometryDeform::Taper; }

  Geometry make(PhGeometryMaking &making) const override;

private:
  PhGeometryDeform _kind = PhGeometryDeform::Twist;
  PhGeometryAxis _axis = PhGeometryAxis::Y;
  float _angle = 90.0f;
  float _direction = 0.0f;
  float _endWidth = 0.5f;
  float _from = 0.0f;
  float _to = 1.0f;
};

// ── Edges and holes ──────────────────────────────────────────────────────────

class PH_API PhGeometryBevelNode : public PhGeometryWhereNode {
public:
  PhGeometryBevelNode();
  float size() const { return _size; }
  void setSize(float metres) { change(_size, std::max(metres, 0.0f), "size"); }
  int steps() const { return _steps; }
  void setSteps(int steps) {
    change(_steps, std::clamp(steps, 1, 16), "steps");
  }
  float over() const { return _over; }
  void setOver(float degrees) {
    change(_over, std::clamp(degrees, 1.0f, 179.0f), "over");
  }
  int material() const { return _material; }
  void setMaterial(int slot) {
    change(_material, std::max(slot, 0), "material");
  }

  Geometry make(PhGeometryMaking &making) const override;

private:
  float _size = 0.05f;
  int _steps = 1;
  float _over = 30.0f;
  int _material = 0;
};

class PH_API PhGeometryCloseHolesNode : public PhGeometryNode {
public:
  PhGeometryCloseHolesNode();
  int mostEdges() const { return _mostEdges; }
  void setMostEdges(int edges) {
    change(_mostEdges, std::max(edges, 0), "mostEdges");
  }

  Geometry make(PhGeometryMaking &making) const override;

private:
  int _mostEdges = 0;
};

// ── Other triangles ──────────────────────────────────────────────────────────

class PH_API PhGeometryDecimateNode : public PhGeometryNode {
public:
  PhGeometryDecimateNode();
  float keep() const { return _keep; }
  void setKeep(float share) {
    change(_keep, std::clamp(share, 0.0f, 1.0f), "keep");
  }
  float error() const { return _error; }
  void setError(float metres) {
    change(_error, std::max(metres, 0.0f), "error");
  }
  float crease() const { return _crease; }
  void setCrease(float degrees) {
    change(_crease, std::clamp(degrees, 0.0f, 180.0f), "crease");
  }

  Geometry make(PhGeometryMaking &making) const override;

private:
  float _keep = 0.5f;
  float _error = 0.0f;
  float _crease = 30.0f;
};

class PH_API PhGeometryRemeshNode : public PhGeometryNode {
public:
  PhGeometryRemeshNode();
  float cell() const { return _cell; }
  void setCell(float metres) {
    change(_cell, std::max(metres, 0.001f), "cell");
  }
  float grow() const { return _grow; }
  void setGrow(float metres) { change(_grow, std::max(metres, 0.0f), "grow"); }

  Geometry make(PhGeometryMaking &making) const override;

private:
  float _cell = 0.05f;
  float _grow = 0.0f;
};

// ── Parts of it ──────────────────────────────────────────────────────────────

class PH_API PhGeometryMirrorNode : public PhGeometryNode {
public:
  PhGeometryMirrorNode();
  PhGeometryAxis axis() const { return _axis; }
  void setAxis(PhGeometryAxis axis) { change(_axis, axis, "axis"); }
  float at() const { return _at; }
  void setAt(float metres) { change(_at, metres, "at"); }
  bool cut() const { return _cut; }
  void setCut(bool cut) { change(_cut, cut, "cut"); }
  bool below() const { return _below; }
  void setBelow(bool below) { change(_below, below, "below"); }

  Geometry make(PhGeometryMaking &making) const override;

private:
  PhGeometryAxis _axis = PhGeometryAxis::X;
  float _at = 0.0f;
  bool _cut = false;
  bool _below = false;
};

class PH_API PhGeometryCutNode : public PhGeometryNode {
public:
  PhGeometryCutNode();
  const PhVector3f &direction() const { return _direction; }
  void setDirection(const PhVector3f &way) {
    change(_direction, way, "direction");
  }
  float from() const { return _from; }
  void setFrom(float share) {
    change(_from, std::clamp(share, 0.0f, 1.0f), "from");
  }
  float to() const { return _to; }
  void setTo(float share) { change(_to, std::clamp(share, 0.0f, 1.0f), "to"); }
  bool closes() const { return _closes; }
  void setCloses(bool closes) { change(_closes, closes, "close"); }
  int material() const { return _material; }
  void setMaterial(int slot) {
    change(_material, std::max(slot, 0), "material");
  }

  Geometry make(PhGeometryMaking &making) const override;

private:
  PhVector3f _direction{0.0f, 1.0f, 0.0f};
  float _from = 0.0f;
  float _to = 0.5f;
  bool _closes = true;
  int _material = 0;
};

class PH_API PhGeometryFractureNode : public PhGeometryNode {
public:
  static constexpr int MostPieces = 5000;

  PhGeometryFractureNode();
  const PhBreakPattern &pattern() const { return _pattern; }
  template <typename V>
  void changePattern(V PhBreakPattern::*member, V value, const char *property) {
    change(_pattern.*member, std::move(value), property);
  }
  float gap() const { return _gap; }
  void setGap(float metres) { change(_gap, std::max(metres, 0.0f), "gap"); }
  float rough() const { return _rough; }
  void setRough(float metres) {
    change(_rough, std::max(metres, 0.0f), "rough");
  }
  float apart() const { return _apart; }
  void setApart(float times) { change(_apart, times, "apart"); }
  int material() const { return _material; }
  void setMaterial(int slot) {
    change(_material, std::max(slot, 0), "material");
  }

  Geometry make(PhGeometryMaking &making) const override;

private:
  PhBreakPattern _pattern;
  float _gap = 0.0f;
  float _rough = 0.0f;
  float _apart = 0.0f;
  int _material = 0;
};

class PH_API PhGeometryPiecesNode : public PhGeometryNode {
public:
  PhGeometryPiecesNode();
  const std::string &column() const { return _column; }
  void setColumn(const std::string &name) { change(_column, name, "column"); }

  Geometry make(PhGeometryMaking &making) const override;

private:
  std::string _column = "piece";
};

// ── Values ───────────────────────────────────────────────────────────────────

enum class PhGeometryLayout : uint8_t { Flat, Box, Cylinder, Sphere };

class PH_API PhGeometryLayoutNode : public PhGeometryNode {
public:
  PhGeometryLayoutNode();
  PhGeometryLayout kind() const { return _kind; }
  void setKind(PhGeometryLayout kind);
  PhGeometryAxis axis() const { return _axis; }
  void setAxis(PhGeometryAxis axis) { change(_axis, axis, "axis"); }
  bool hasAxis() const { return _kind != PhGeometryLayout::Box; }
  bool fits() const { return _fits; }
  void setFits(bool fits) { change(_fits, fits, "fit"); }
  const PhVector2f &repeat() const { return _repeat; }
  void setRepeat(const PhVector2f &times) { change(_repeat, times, "repeat"); }

  Geometry make(PhGeometryMaking &making) const override;

private:
  PhGeometryLayout _kind = PhGeometryLayout::Box;
  PhGeometryAxis _axis = PhGeometryAxis::Y;
  bool _fits = true;
  PhVector2f _repeat{1.0f, 1.0f};
};

class PH_API PhGeometryCopyValuesNode : public PhGeometryNode {
public:
  PhGeometryCopyValuesNode();
  const std::string &names() const { return _names; }
  void setNames(const std::string &names) { change(_names, names, "names"); }
  PhGeometryPart part() const { return _part; }
  void setPart(PhGeometryPart part) { change(_part, part, "part"); }
  float within() const { return _within; }
  void setWithin(float metres) {
    change(_within, std::max(metres, 0.0f), "within");
  }

  Geometry make(PhGeometryMaking &making) const override;

private:
  std::string _names;
  PhGeometryPart _part = PhGeometryPart::Points;
  float _within = 0.0f;
};

class PH_API PhGeometryDistanceNode : public PhGeometryNode {
public:
  PhGeometryDistanceNode();
  const std::string &column() const { return _column; }
  void setColumn(const std::string &name) { change(_column, name, "column"); }
  float most() const { return _most; }
  void setMost(float metres) { change(_most, std::max(metres, 0.0f), "most"); }

  Geometry make(PhGeometryMaking &making) const override;

private:
  std::string _column = "distance";
  float _most = 10.0f;
};

class PH_API PhGeometryStickNode : public PhGeometryWhereNode {
public:
  PhGeometryStickNode();
  float above() const { return _above; }
  void setAbove(float metres) { change(_above, metres, "above"); }
  float within() const { return _within; }
  void setWithin(float metres) {
    change(_within, std::max(metres, 0.0f), "within");
  }
  bool turns() const { return _turns; }
  void setTurns(bool turns) { change(_turns, turns, "turn"); }

  Geometry make(PhGeometryMaking &making) const override;

private:
  float _above = 0.0f;
  float _within = 0.0f;
  bool _turns = true;
};
