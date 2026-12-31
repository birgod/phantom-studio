#pragma once

#include "graph/nodes/geometry/PhGeometryNodes.hpp"
#include "reflection/PhApi.hpp"

#include <algorithm>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

// The nodes that say what is made at all, and how often. PhGeometryMaker does
// what a repeat is: these two say where it begins and ends.

enum class PhGeometryEach : uint8_t { Pieces, Faces, Points, Times };

// What is between this and the next Repeat End is made again and again. What
// it gives there is another each time; `turn` and `turns` are in the formulas.
class PH_API PhGeometryRepeatNode : public PhGeometryNode {
public:
  PhGeometryRepeatNode();
  PhGeometryEach each() const { return _each; }
  void setEach(PhGeometryEach each) { change(_each, each, "each"); }
  const std::string &column() const { return _column; }
  void setColumn(const std::string &name) { change(_column, name, "column"); }
  int times() const { return _times; }
  void setTimes(int times) {
    change(_times, std::clamp(times, 0, kMostTurns), "times");
  }

  static constexpr int kMostTurns = 10'000;
  // What each turn begins with; for Times there is only the first.
  std::vector<Geometry> parts(const Geometry &geometry) const;

  // As one turn alone, by itself.
  Geometry make(PhGeometryMaking &making) const override;

private:
  PhGeometryEach _each = PhGeometryEach::Pieces;
  std::string _column = "piece";
  int _times = 5;
};

class PH_API PhGeometryRepeatEndNode : public PhGeometryNode {
public:
  PhGeometryRepeatEndNode();
  // Of what the turns made, all as one.
  Geometry make(PhGeometryMaking &making) const override;
};

class PH_API PhGeometrySwitchNode : public PhGeometryNode {
public:
  PhGeometrySwitchNode();
  const std::string &which() const { return _which; }
  void setWhich(const std::string &formula) {
    change(_which, formula, "which");
  }

  Geometry make(PhGeometryMaking &making) const override;
  std::vector<std::string> formulas() const override { return {_which}; }
  bool isChoosing() const override { return true; }
  std::optional<size_t> choose(PhGeometryMaking &making,
                               size_t count) const override;

private:
  std::string _which = "0";
};

// ── From a solid ─────────────────────────────────────────────────────────────

// The one of the graph, which the graphics card knows: whoever uses the graph
// has it measured there (PhGeometryMaker::Request::solid).
class PH_API PhGeometrySolidNode : public PhGeometryNode {
public:
  PhGeometrySolidNode();
  const PhVector3f &size() const { return _box.size; }
  void setSize(const PhVector3f &size);
  int cells() const { return _box.cells; }
  void setCells(int cells) {
    change(_box.cells, std::clamp(cells, 4, 200), "cells");
  }

  Geometry make(PhGeometryMaking &making) const override;
  std::optional<PhGeometrySolidBox> readsSolid() const override { return _box; }

private:
  PhGeometrySolidBox _box;
};
