#include "graph/nodes/geometry/PhGeometryLineNodes.hpp"

#include "core/PhGeometryLines.hpp"
#include "core/PhGeometryModify.hpp"
#include "graph/PhGraphMeta.hpp"
#include "graph/PhGraphPort.hpp"
#include "graph/nodes/geometry/PhGeometryMeshNodes.hpp"
#include "math/PhSplinePath3d.hpp"
#include "reflection/PhReflection.hpp"

#include <array>
#include <cmath>
#include <cstdlib>
#include <format>
#include <optional>
#include <sstream>

namespace {

// "x, y, z" or "x, y, z, size" on each line; nothing, with where in `error`,
// when one is something else.
std::optional<std::vector<PhSplinePoint3d>>
pointsOf(const std::string &text, bool round, std::string &error) {
  std::vector<PhSplinePoint3d> points;
  std::istringstream lines(text);
  int number = 0;
  for (std::string line; std::getline(lines, line);) {
    ++number;
    std::array<float, 4> values{0.0f, 0.0f, 0.0f, 1.0f};
    size_t count = 0;
    bool isWrong = false;
    for (const char *at = line.c_str(); *at;) {
      if (*at == ',' || *at == ' ' || *at == '\t' || *at == '\r') {
        ++at;
        continue;
      }
      std::istringstream rest(at);
      rest.imbue(std::locale::classic());
      float value = 0.0f;
      if (count == values.size() || !(rest >> value) || !std::isfinite(value)) {
        isWrong = true;
        break;
      }
      values[count++] = value;
      if (rest.eof())
        break;
      at += rest.tellg();
    }
    if (count == 0 && !isWrong)
      continue;
    if (isWrong || count < 3) {
      error = std::format("Line {} is no point: three numbers, x, y and z, "
                          "and a fourth for how large it is there.",
                          number);
      return std::nullopt;
    }
    points.push_back({.position = {values[0], values[1], values[2]},
                      .size = values[3],
                      .corner = !round});
  }
  return points;
}

void sayNoLines(PhGeometryMaking &making, const PhGeometry &from) {
  if (from.isEmpty() || from.hasLines())
    return;
  making.report(PhDiagnostic::info(
      "There are no lines in it. Faces to Lines makes some of its edges."));
}

} // namespace

// ── Spline Input ─────────────────────────────────────────────────────────────

PhGeometrySplineNode::PhGeometrySplineNode() : PhGeometryNode("Spline Input") {}

PhGeometryNode::Geometry
PhGeometrySplineNode::make(PhGeometryMaking &making) const {
  if (!making.spline()) {
    making.report(PhDiagnostic::info(
        "The node this is used on has no Spline: add one to it."));
    return std::make_shared<PhGeometry>();
  }
  const Geometry made = PhGeometryLines::curve(*making.spline(), _step);
  if (made->isEmpty())
    making.report(PhDiagnostic::info(
        "The Spline has fewer than two points: add some under its node."));
  return made;
}

// ── Curve ────────────────────────────────────────────────────────────────────

PhGeometryCurveNode::PhGeometryCurveNode() : PhGeometryNode("Curve") {}

PhGeometryNode::Geometry
PhGeometryCurveNode::make(PhGeometryMaking &making) const {
  std::string error;
  auto points = pointsOf(_points, _round, error);
  if (!points) {
    making.report(PhDiagnostic::error(std::move(error)));
    return nullptr;
  }
  const Geometry made = PhGeometryLines::curve(
      {.points = std::move(*points), .closed = _closed, .upright = false},
      // Straight from point to point, it takes no others.
      _round ? _step : 1e6f);
  if (made->isEmpty())
    making.report(
        PhDiagnostic::info("It takes two points in different places."));
  // Up is how the line turns, which a Sweep finds by itself.
  auto line = std::make_shared<PhGeometry>(*made);
  line->removeColumn(PhGeometryPart::Points, "normal");
  return line;
}

// ── Resample ─────────────────────────────────────────────────────────────────

PhGeometryResampleNode::PhGeometryResampleNode() : PhGeometryNode("Resample") {
  addInput("geometry", "geometry");
}

PhGeometryNode::Geometry
PhGeometryResampleNode::make(PhGeometryMaking &making) const {
  const Geometry from = making.input("geometry");
  sayNoLines(making, *from);
  return PhGeometryLines::resample(
      from, {.count = _count, .spacing = _spacing, .round = _round});
}

// ── Carve ────────────────────────────────────────────────────────────────────

PhGeometryCarveNode::PhGeometryCarveNode() : PhGeometryNode("Carve") {
  addInput("geometry", "geometry");
}

PhGeometryNode::Geometry
PhGeometryCarveNode::make(PhGeometryMaking &making) const {
  const Geometry from = making.input("geometry");
  sayNoLines(making, *from);
  return PhGeometryLines::carve(from, _from, _to);
}

// ── Sweep ────────────────────────────────────────────────────────────────────

PhGeometrySweepNode::PhGeometrySweepNode() : PhGeometryNode("Sweep") {
  addInput("geometry", "geometry");
  addInput("shape", "geometry");
}

PhGeometryNode::Geometry
PhGeometrySweepNode::make(PhGeometryMaking &making) const {
  const Geometry from = making.input("geometry");
  sayNoLines(making, *from);
  return PhGeometryLines::sweep(from, making.input("shape"),
                                {.radius = _radius,
                                 .sides = _sides,
                                 .turns = _turns,
                                 .caps = _caps,
                                 .crease = _crease});
}

// ── Spin ─────────────────────────────────────────────────────────────────────

PhGeometrySpinNode::PhGeometrySpinNode() : PhGeometryNode("Spin") {
  addInput("geometry", "geometry");
}

PhGeometryNode::Geometry
PhGeometrySpinNode::make(PhGeometryMaking &making) const {
  const Geometry from = making.input("geometry");
  sayNoLines(making, *from);
  return PhGeometryLines::spin(from, {.axis = static_cast<int>(_axis),
                                      .steps = _steps,
                                      .angle = _angle,
                                      .rise = _rise,
                                      .crease = _crease});
}

// ── To faces, and back ───────────────────────────────────────────────────────

PhGeometryFillNode::PhGeometryFillNode() : PhGeometryNode("Lines to Faces") {
  addInput("geometry", "geometry");
}

PhGeometryNode::Geometry
PhGeometryFillNode::make(PhGeometryMaking &making) const {
  return PhGeometryLines::fill(making.input("geometry"));
}

PhGeometryEdgesNode::PhGeometryEdgesNode() : PhGeometryNode("Faces to Lines") {
  addInput("geometry", "geometry");
}

PhGeometryNode::Geometry
PhGeometryEdgesNode::make(PhGeometryMaking &making) const {
  return PhGeometryLines::edges(making.input("geometry"),
                                static_cast<PhGeometryLines::EdgeKind>(_kind),
                                _over);
}

// ── Shortest Path ────────────────────────────────────────────────────────────

PhGeometryPathNode::PhGeometryPathNode() : PhGeometryNode("Shortest Path") {
  addInput("geometry", "geometry");
}

PhGeometryNode::Geometry
PhGeometryPathNode::make(PhGeometryMaking &making) const {
  const Geometry geometry = PhGeometryModify::written(making.input("geometry"));
  std::array<std::vector<char>, 2> ends;
  for (int i = 0; i < 2; ++i) {
    const auto much =
        making.where(*geometry, PhGeometryPart::Points, i == 0 ? _from : _to);
    if (!much)
      return nullptr;
    for (const float each : *much)
      ends[i].push_back(char(each > 0.5f));
  }
  int lost = 0;
  const Geometry made =
      PhGeometryLines::paths(geometry, ends[0], ends[1], &lost);
  if (lost > 0)
    making.report(PhDiagnostic::warning(std::format(
        "From {} of the points there is no way: no edge leads on.", lost)));
  else if (made->isEmpty() && !geometry->isEmpty())
    making.report(PhDiagnostic::info(
        "No way to go: \"from\" and \"to\" have no two different points."));
  return made;
}

// ── L-System ─────────────────────────────────────────────────────────────────

PhGeometryGrowNode::PhGeometryGrowNode() : PhGeometryNode("L-System") {}

PhGeometryNode::Geometry
PhGeometryGrowNode::make(PhGeometryMaking &making) const {
  PhGeometryLines::Grown grown =
      PhGeometryLines::grow({.start = _start,
                             .rules = _rules,
                             .times = _times,
                             .length = _length,
                             .angle = _angle,
                             .thinner = _thinner,
                             .shorter = _shorter,
                             .spread = _spread,
                             .seed = static_cast<uint32_t>(_seed)});
  if (!grown.error.empty())
    making.report(PhDiagnostic::error(std::move(grown.error)));
  else if (grown.isCutShort)
    making.report(PhDiagnostic::warning(
        "It becomes too much: it stopped growing before the last times."));
  return grown.geometry;
}

// ── Registration ─────────────────────────────────────────────────────────────

PH_REGISTRATION {
  PhEnum<PhGeometryEdgeKind>("GeometryEdgeKind")
      .module("Geometry")
      .value("All", PhGeometryEdgeKind::All)
      .value("Sharp", PhGeometryEdgeKind::Sharp)
      .value("Border", PhGeometryEdgeKind::Border);

  using Input = PhGeometrySplineNode;
  PhType<Input>("GeometrySplineNode")
      .module("Geometry")
      .constructor<>()
      .base<PhGeometryNode>()
      .typeMeta(PhMeta::Label, "Spline Input")
      .typeMeta(PhMeta::Category, "Geometry")
      .typeMeta(PhMeta::Description,
                "The Spline of the node the graph is used on, as a line. It "
                "is as large as its points are: a Sweep of it is thicker "
                "there.")
      .property("step", &Input::step, &Input::setStep)
      .meta(PhMeta::Min, 0.0001)
      .meta(PhMeta::Step, 0.01)
      .meta(PhMeta::Unit, "m")
      .meta(PhMeta::Description, "How far apart its points are.");

  using Curve = PhGeometryCurveNode;
  PhType<Curve>("GeometryCurveNode")
      .module("Geometry")
      .constructor<>()
      .base<PhGeometryNode>()
      .typeMeta(PhMeta::Label, "Curve")
      .typeMeta(PhMeta::Category, "Geometry")
      .typeMeta(PhMeta::Description, "A line through some points.")
      .property("points", &Curve::points, &Curve::setPoints)
      .meta(PhMeta::Widget, "multiline")
      .meta(PhMeta::Description,
            "One on each line: x, y and z in metres, and if you like a fourth "
            "number for how large it is there.")
      .property("round", &Curve::round, &Curve::setRound)
      .meta(PhMeta::Description,
            "Smooth through them. Off, straight from one to the next.")
      .property("closed", &Curve::isClosed, &Curve::setClosed)
      .meta(PhMeta::Description, "It goes back to its first point.")
      .property("step", &Curve::step, &Curve::setStep)
      .meta(PhMeta::Min, 0.0001)
      .meta(PhMeta::Step, 0.01)
      .meta(PhMeta::Unit, "m")
      .meta(PhMeta::EditorVisibleWhen, "round")
      .meta(PhMeta::Description, "How far apart the points it gets are.");

  using Resample = PhGeometryResampleNode;
  PhType<Resample>("GeometryResampleNode")
      .module("Geometry")
      .constructor<>()
      .base<PhGeometryNode>()
      .typeMeta(PhMeta::Label, "Resample")
      .typeMeta(PhMeta::Category, "Geometry")
      .typeMeta(PhMeta::Description,
                "The same lines with their points evenly along them. Each "
                "point has a value \"along\", from 0 at the beginning of its "
                "line to 1 at the end.")
      .property("count", &Resample::count, &Resample::setCount)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Description,
            "How many each line has. 0 goes by the spacing.")
      .readOnlyProperty("isBySpacing", &Resample::isBySpacing)
      .meta(PhMeta::EditorVisible, false)
      .meta(PhMeta::Transient)
      .property("spacing", &Resample::spacing, &Resample::setSpacing)
      .meta(PhMeta::Min, 0.0001)
      .meta(PhMeta::Step, 0.01)
      .meta(PhMeta::Unit, "m")
      .meta(PhMeta::EditorVisibleWhen, "isBySpacing")
      .meta(PhMeta::Description, "About how far apart they are.")
      .property("round", &Resample::round, &Resample::setRound)
      .meta(PhMeta::Description,
            "Bends the lines smoothly through the points they had.");

  using Carve = PhGeometryCarveNode;
  PhType<Carve>("GeometryCarveNode")
      .module("Geometry")
      .constructor<>()
      .base<PhGeometryNode>()
      .typeMeta(PhMeta::Label, "Carve")
      .typeMeta(PhMeta::Category, "Geometry")
      .typeMeta(PhMeta::Description,
                "Only a part of each line: moved from 0 to 1, it is drawn.")
      .property("from", &Carve::from, &Carve::setFrom)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 1)
      .meta(PhMeta::Widget, "slider")
      .meta(PhMeta::Description, "Where along it that begins.")
      .property("to", &Carve::to, &Carve::setTo)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 1)
      .meta(PhMeta::Widget, "slider")
      .meta(PhMeta::Description, "Where it ends.");

  using Sweep = PhGeometrySweepNode;
  PhType<Sweep>("GeometrySweepNode")
      .module("Geometry")
      .constructor<>()
      .base<PhGeometryNode>()
      .typeMeta(PhMeta::Label, "Sweep")
      .typeMeta(PhMeta::Category, "Geometry")
      .typeMeta(PhMeta::Description,
                "A tube round each line, or whatever is wired into \"shape\" "
                "drawn along it: its faces or lines, as they are seen from "
                "above. It is as large as the points' value \"size\": set "
                "that to 1 - along for one that ends in a point.")
      .property("radius", &Sweep::radius, &Sweep::setRadius)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Step, 0.01)
      .meta(PhMeta::Unit, "m")
      .meta(PhMeta::Description, "Of the tube, without a shape.")
      .property("sides", &Sweep::sides, &Sweep::setSides)
      .meta(PhMeta::Min, 3)
      .meta(PhMeta::Max, 512)
      .meta(PhMeta::Description, "Of the tube, without a shape.")
      .property("turns", &Sweep::turns, &Sweep::setTurns)
      .meta(PhMeta::Label, "Twist")
      .meta(PhMeta::Unit, "deg")
      .meta(PhMeta::Description,
            "How far it is wrung from one end to the other.")
      .property("caps", &Sweep::hasCaps, &Sweep::setHasCaps)
      .meta(PhMeta::Description, "Faces that close its ends.")
      .property("crease", &Sweep::crease, &Sweep::setCrease)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 180)
      .meta(PhMeta::Unit, "deg")
      .meta(PhMeta::Description,
            "What bends more than this shows an edge; the rest is round.");

  using Spin = PhGeometrySpinNode;
  PhType<Spin>("GeometrySpinNode")
      .module("Geometry")
      .constructor<>()
      .base<PhGeometryNode>()
      .typeMeta(PhMeta::Label, "Spin")
      .typeMeta(PhMeta::Category, "Geometry")
      .typeMeta(PhMeta::Description,
                "What the lines leave behind as they are turned about an "
                "axis: a vase of half its outline.")
      .property("axis", &Spin::axis, &Spin::setAxis)
      .meta(PhMeta::Description, "Through the origin.")
      .property("steps", &Spin::steps, &Spin::setSteps)
      .meta(PhMeta::Min, 1)
      .meta(PhMeta::Max, 4096)
      .property("angle", &Spin::angle, &Spin::setAngle)
      .meta(PhMeta::Unit, "deg")
      .meta(PhMeta::Description, "How far round: 360 closes it.")
      .property("rise", &Spin::rise, &Spin::setRise)
      .meta(PhMeta::Step, 0.01)
      .meta(PhMeta::Unit, "m")
      .meta(PhMeta::Description,
            "How far it moves along the axis meanwhile, as a screw does.")
      .property("crease", &Spin::crease, &Spin::setCrease)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 180)
      .meta(PhMeta::Unit, "deg")
      .meta(PhMeta::Description,
            "What bends more than this shows an edge; the rest is round.");

  PhType<PhGeometryFillNode>("GeometryFillNode")
      .module("Geometry")
      .constructor<>()
      .base<PhGeometryNode>()
      .typeMeta(PhMeta::Label, "Lines to Faces")
      .typeMeta(PhMeta::Category, "Geometry")
      .typeMeta(PhMeta::Description, "A face within each line.");

  using Edges = PhGeometryEdgesNode;
  PhType<Edges>("GeometryEdgesNode")
      .module("Geometry")
      .constructor<>()
      .base<PhGeometryNode>()
      .typeMeta(PhMeta::Label, "Faces to Lines")
      .typeMeta(PhMeta::Category, "Geometry")
      .typeMeta(PhMeta::Description,
                "The edges of its faces as lines: with a Sweep, a wire frame.")
      .property("kind", &Edges::kind, &Edges::setKind)
      .meta(PhMeta::Description,
            "All, the ones that bend, or the border, where there is a face on "
            "one side alone.")
      .property("over", &Edges::over, &Edges::setOver)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 180)
      .meta(PhMeta::Unit, "deg")
      .meta(PhMeta::EditorVisibleWhen, "kind")
      .meta(PhMeta::EditorVisibleEquals, "Sharp")
      .meta(PhMeta::Description, "Those that bend more than this.");

  using Path = PhGeometryPathNode;
  PhType<Path>("GeometryPathNode")
      .module("Geometry")
      .constructor<>()
      .base<PhGeometryNode>()
      .typeMeta(PhMeta::Label, "Shortest Path")
      .typeMeta(PhMeta::Category, "Geometry")
      .typeMeta(PhMeta::Description,
                "Lines along the edges, from some points each the shortest "
                "way to the nearest of some others: cracks, veins, roads.")
      .property("from", &Path::from, &Path::setFrom)
      .meta(PhMeta::Description,
            "A formula for each point; a line begins where it is true: "
            "\"random(index) > 0.9\".")
      .property("to", &Path::to, &Path::setTo)
      .meta(PhMeta::Description, "And where they may end.");

  using Grow = PhGeometryGrowNode;
  PhType<Grow>("GeometryGrowNode")
      .module("Geometry")
      .constructor<>()
      .base<PhGeometryNode>()
      .typeMeta(PhMeta::Label, "L-System")
      .typeMeta(PhMeta::Category, "Geometry")
      .typeMeta(PhMeta::Description,
                "Lines that branch, of a text that grows by rules: trees, "
                "weeds, cracks. A Sweep makes them thick, as their points' "
                "value \"size\" says; the points where \"leaf > 0.5\" are "
                "for a Copy to Points.")
      .property("start", &Grow::start, &Grow::setStart)
      .meta(PhMeta::Description,
            "The text it begins with. F is a step, + - & ^ turn, / \\ roll, | "
            "turns back, [ ] is a branch, ! is thinner, \" shorter, L a leaf, "
            "f a step without a line. Other letters are for the rules alone.")
      .property("rules", &Grow::rules, &Grow::setRules)
      .meta(PhMeta::Widget, "multiline")
      .meta(PhMeta::Description,
            "One on each line, as in \"F = F[+F]F\": what becomes of a "
            "letter. Of several for the same letter any one is taken.")
      .property("times", &Grow::times, &Grow::setTimes)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 30)
      .meta(PhMeta::Description, "How often the rules are applied.")
      .property("length", &Grow::length, &Grow::setLength)
      .meta(PhMeta::Step, 0.01)
      .meta(PhMeta::Unit, "m")
      .meta(PhMeta::Description, "Of a step.")
      .property("angle", &Grow::angle, &Grow::setAngle)
      .meta(PhMeta::Unit, "deg")
      .meta(PhMeta::Description, "Of a turn.")
      .property("thinner", &Grow::thinner, &Grow::setThinner)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Step, 0.01)
      .meta(PhMeta::Description, "How large it is after a !, of before.")
      .property("shorter", &Grow::shorter, &Grow::setShorter)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Step, 0.01)
      .meta(PhMeta::Description, "How long a step is after a \", of before.")
      .property("spread", &Grow::spread, &Grow::setSpread)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 1)
      .meta(PhMeta::Widget, "slider")
      .meta(PhMeta::Description, "How much each turn and step differs.")
      .property("seed", &Grow::seed, &Grow::setSeed)
      .meta(PhMeta::Description, "Another number is another one of its kind.");
}
