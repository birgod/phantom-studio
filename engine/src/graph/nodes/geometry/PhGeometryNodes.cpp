#include "graph/nodes/geometry/PhGeometryNodes.hpp"

#include "core/PhGeometryModify.hpp"
#include "core/PhMesh3d.hpp"
#include "core/PhMeshBoolean.hpp"
#include "core/PhPrimitiveMesh3d.hpp"
#include "core/PhString.hpp"
#include "graph/PhGraphMeta.hpp"
#include "graph/PhGraphPort.hpp"
#include "math/PhNoise.hpp"
#include "math/PhQuaternion.hpp"
#include "reflection/PhReflection.hpp"

#include <array>
#include <cmath>
#include <deque>
#include <format>
#include <map>
#include <numbers>
#include <utility>

namespace {

using Geometry = PhGeometry::Ref;
using Part = PhGeometryPart;

// Beyond this a shape is one of too many corners to look at while it is made.
constexpr int kMostSegments = 2048;

const Geometry &nothing() {
  static const Geometry empty = std::make_shared<const PhGeometry>();
  return empty;
}

// What a name that means something has to be (PhGeometryColumn), and 0 for one
// that may be anything.
std::pair<int, int> widthsOf(const std::string &column) {
  static const std::map<std::string, std::pair<int, int>, std::less<>> known = {
      {"position", {3, 3}}, {"normal", {3, 3}},   {"color", {4, 4}},
      {"uv", {2, 2}},       {"size", {1, 3}},     {"rotation", {3, 3}},
      {"velocity", {3, 3}}, {"material", {1, 1}},
  };
  const auto found = known.find(column);
  return found == known.end() ? std::pair{0, 0} : found->second;
}

// As many of these numbers for each as `width` says.
PhGeometry::Values valuesOf(const std::vector<std::array<float, 4>> &numbers,
                            int width) {
  const auto all = [&]<typename T>(auto &&one) {
    std::vector<T> list;
    list.reserve(numbers.size());
    for (const auto &each : numbers)
      list.push_back(one(each));
    return PhGeometry::Values(std::move(list));
  };
  switch (width) {
  case 1:
    return all.operator()<float>([](const auto &n) { return n[0]; });
  case 2:
    return all.operator()<PhVector2f>(
        [](const auto &n) { return PhVector2f(n[0], n[1]); });
  case 3:
    return all.operator()<PhVector3f>(
        [](const auto &n) { return PhVector3f(n[0], n[1], n[2]); });
  default:
    return all.operator()<PhVector4f>(
        [](const auto &n) { return PhVector4f(n[0], n[1], n[2], n[3]); });
  }
}

// Its points and faces by themselves.
Geometry withoutCopies(const Geometry &geometry) {
  if (geometry->copyCount() == 0)
    return geometry;
  auto alone = std::make_shared<PhGeometry>(*geometry);
  alone->setCopies({}, {});
  return alone;
}

} // namespace

// ── Mesh Input ───────────────────────────────────────────────────────────────

PhGeometryMeshNode::PhGeometryMeshNode() : PhGeometryNode("Mesh Input") {}

PhGeometryNode::Geometry
PhGeometryMeshNode::make(PhGeometryMaking &making) const {
  if (!making.mesh()) {
    making.report(PhDiagnostic::info(
        "Empty here: it is the mesh of the node the graph is used on."));
    return nothing();
  }
  return PhGeometryModify::fromMesh(*making.mesh(), _joinsFlat);
}

// ── Shape ────────────────────────────────────────────────────────────────────

PhGeometryShapeNode::PhGeometryShapeNode() : PhGeometryNode("Shape") {}

void PhGeometryShapeNode::setShape(PhGeometryShape shape) {
  change(_shape, shape, "shape");
}
void PhGeometryShapeNode::setRadius(float metres) {
  change(_radius, std::max(metres, 0.0f), "radius");
}
void PhGeometryShapeNode::setTube(float metres) {
  change(_tube, std::max(metres, 0.0f), "tube");
}
void PhGeometryShapeNode::setSegments(int count) {
  change(_segments, std::clamp(count, 1, kMostSegments), "segments");
}
void PhGeometryShapeNode::setRows(int count) {
  change(_rows, std::clamp(count, 1, kMostSegments), "rows");
}

bool PhGeometryShapeNode::hasSize() const {
  return _shape == PhGeometryShape::Box || _shape == PhGeometryShape::Grid;
}
bool PhGeometryShapeNode::hasRadius() const {
  return !hasSize() && _shape != PhGeometryShape::Line;
}
bool PhGeometryShapeNode::hasHeight() const {
  return _shape == PhGeometryShape::Cylinder ||
         _shape == PhGeometryShape::Cone ||
         _shape == PhGeometryShape::Capsule || _shape == PhGeometryShape::Line;
}
bool PhGeometryShapeNode::hasSegments() const {
  return _shape != PhGeometryShape::Box;
}
bool PhGeometryShapeNode::hasRows() const {
  return _shape == PhGeometryShape::Sphere ||
         _shape == PhGeometryShape::Torus ||
         _shape == PhGeometryShape::Capsule || _shape == PhGeometryShape::Grid;
}

PhGeometryNode::Geometry PhGeometryShapeNode::make(PhGeometryMaking &) const {
  namespace Mesh = PhPrimitiveMesh3d;
  // Fewer than these are no shape of the kind.
  const int around = std::max(_segments, 3);
  const auto of = [](const std::shared_ptr<PhMesh3d> &mesh) {
    return PhGeometryModify::fromMesh(*mesh, true);
  };
  switch (_shape) {
  case PhGeometryShape::Box:
    return of(Mesh::makeBoxGeometry(_size.x(), _size.y(), _size.z()));
  case PhGeometryShape::Sphere:
    return of(Mesh::makeSphereGeometry(_radius, around, std::max(_rows, 2)));
  case PhGeometryShape::Cylinder:
    return of(Mesh::makeCylinderGeometry(_radius, _height, around));
  case PhGeometryShape::Cone:
    return of(Mesh::makeConeGeometry(_radius, _height, around));
  case PhGeometryShape::Torus:
    return of(
        Mesh::makeTorusGeometry(_radius, _tube, around, std::max(_rows, 3)));
  case PhGeometryShape::Capsule:
    return of(Mesh::makeCapsuleGeometry(_radius, _height, around,
                                        std::max(_rows, 2)));
  case PhGeometryShape::Grid:
    return PhGeometryModify::grid(_size.x(), _size.z(), _segments, _rows);
  case PhGeometryShape::Circle:
    return PhGeometryModify::circle(_radius, around, _closedLine);
  case PhGeometryShape::Line:
    return PhGeometryModify::line({0.0f, 0.0f, 0.0f}, {0.0f, _height, 0.0f},
                                  _segments + 1);
  }
  return nothing();
}

// ── Transform ────────────────────────────────────────────────────────────────

PhGeometryTransformNode::PhGeometryTransformNode()
    : PhGeometryNode("Transform") {
  addInput("geometry", "geometry");
}

PhGeometryNode::Geometry
PhGeometryTransformNode::make(PhGeometryMaking &making) const {
  PhMatrix4f by = PhMatrix4f::Identity();
  constexpr float radians = std::numbers::pi_v<float> / 180.0f;
  const Eigen::Matrix3f turn = PhQuaternionf::fromEulerYXZ(_rotation * radians)
                                   .toEigen()
                                   .toRotationMatrix();
  for (int column = 0; column < 3; ++column)
    for (int row = 0; row < 3; ++row)
      by(row, column) = turn(row, column) * _scale[column];
  for (int row = 0; row < 3; ++row)
    by(row, 3) = _translation[row];
  return PhGeometryModify::transform(making.input("geometry"), by);
}

// ── Merge ────────────────────────────────────────────────────────────────────

PhGeometryMergeNode::PhGeometryMergeNode() : PhGeometryNode("Merge") {
  addInput("geometry", "geometry")->setAllowsMultipleConnections(true);
}

PhGeometryNode::Geometry
PhGeometryMergeNode::make(PhGeometryMaking &making) const {
  return making.input("geometry");
}

// ── Boolean ──────────────────────────────────────────────────────────────────

PhGeometryBooleanNode::PhGeometryBooleanNode() : PhGeometryNode("Boolean") {
  addInput("geometry", "geometry");
  addInput("other", "geometry")->setAllowsMultipleConnections(true);
}

PhGeometryNode::Geometry
PhGeometryBooleanNode::make(PhGeometryMaking &making) const {
  const Geometry first = making.input("geometry");
  std::deque<PhMeshBoolean::Solid> solids; // operands point into it
  std::vector<PhMeshBoolean::Operand> operands;
  bool cutShort = false;
  int open = 0;
  const auto solidOf = [&](const Geometry &geometry) {
    solids.emplace_back(PhGeometryModify::toMesh(geometry, &cutShort));
    open += solids.back().isSolid() ? 0 : 1;
    return &solids.back();
  };
  if (first->isEmpty()) {
    making.report(PhDiagnostic::info("Nothing is wired into \"geometry\"."));
    return first;
  }
  const PhMeshBoolean::Solid *base = solidOf(first);
  if (!base->isSolid()) {
    making.report(PhDiagnostic::error(
        "There is no inside to what comes into \"geometry\": it is open, or "
        "its faces do not agree on it."));
    return nullptr;
  }
  operands.push_back({.solid = base});
  for (const Geometry &other : making.inputs("other")) {
    if (const Geometry alone = withoutCopies(other); !alone->isEmpty())
      operands.push_back({.solid = solidOf(alone)});
    // Of a shape there are many copies of there is one solid.
    std::vector<const PhMeshBoolean::Solid *> shapes;
    for (const Geometry &shape : other->shapes())
      shapes.push_back(solidOf(shape));
    for (const PhGeometry::Copy &copy : other->copies())
      operands.push_back({.solid = shapes[copy.shape], .place = copy.place});
  }
  if (operands.size() == 1 && _operation != PhGeometryCombine::Intersect)
    return first;
  const auto mesh = PhMeshBoolean::combine(
      operands, static_cast<PhMeshBoolean::Operation>(_operation));
  if (open > 0)
    making.report(PhDiagnostic::warning(std::format(
        "{} of what comes into \"other\" has no inside, and is left out.",
        open)));
  else if (cutShort)
    making.report(PhDiagnostic::warning("There is too much of it: some is "
                                        "left out."));
  return PhGeometryModify::fromMesh(*mesh, true);
}

// ── Where ────────────────────────────────────────────────────────────────────

PhGeometryWhereNode::PhGeometryWhereNode(const char *name)
    : PhGeometryNode(name) {
  addInput("geometry", "geometry");
}

// ── Extrude ──────────────────────────────────────────────────────────────────

PhGeometryExtrudeNode::PhGeometryExtrudeNode()
    : PhGeometryWhereNode("Extrude") {}

PhGeometryNode::Geometry
PhGeometryExtrudeNode::make(PhGeometryMaking &making) const {
  const Geometry from = making.input("geometry");
  const auto much = making.where(*from, Part::Faces, where());
  if (!much)
    return nullptr;
  return PhGeometryModify::extrude(from, {.distance = _distance,
                                          .inset = _inset,
                                          .together = _together,
                                          .much = *much});
}

// ── Noise ────────────────────────────────────────────────────────────────────

PhGeometryNoiseNode::PhGeometryNoiseNode() : PhGeometryWhereNode("Noise") {}

PhGeometryNode::Geometry
PhGeometryNoiseNode::make(PhGeometryMaking &making) const {
  const Geometry from = making.input("geometry");
  const auto much = making.where(*from, Part::Points, where());
  if (!much)
    return nullptr;
  if (_amount == 0.0f || from->pointCount() == 0)
    return from;
  const auto noise = [&](const PhVector3f &at, uint64_t seed) {
    double sum = 0.0, share = 1.0, whole = 0.0, scale = 1.0 / _size;
    for (int i = 0; i < _detail; ++i) {
      sum += share * PhNoise::smooth(at.x() * scale, at.y() * scale,
                                     at.z() * scale, _flow, seed + i);
      whole += share;
      share *= 0.5;
      scale *= 2.0;
    }
    return static_cast<float>(sum / whole) * _amount;
  };
  const auto seed = static_cast<uint64_t>(static_cast<uint32_t>(_seed));
  const std::vector<PhVector3f> normals =
      _way == PhGeometryNoiseWay::Normal ? PhGeometryModify::pointNormals(*from)
                                         : std::vector<PhVector3f>();
  std::vector<PhVector3f> places(from->positions().begin(),
                                 from->positions().end());
  for (size_t i = 0; i < places.size(); ++i) {
    if ((*much)[i] == 0.0f)
      continue;
    const PhVector3f at = places[i];
    if (_way == PhGeometryNoiseWay::Normal)
      places[i] += normals[i] * (noise(at, seed) * (*much)[i]);
    else
      places[i] += PhVector3f(noise(at, seed), noise(at, seed + 101),
                              noise(at, seed + 202)) *
                   (*much)[i];
  }
  return PhGeometryModify::moved(from, std::move(places));
}

// ── Set Value ────────────────────────────────────────────────────────────────

PhGeometrySetValueNode::PhGeometrySetValueNode()
    : PhGeometryWhereNode("Set Value") {}

PhGeometryNode::Geometry
PhGeometrySetValueNode::make(PhGeometryMaking &making) const {
  const Geometry from = making.input("geometry");
  const auto fail = [&](std::string why) {
    making.report(PhDiagnostic::error(std::move(why)));
    return nullptr;
  };
  if (!isName(_column))
    return fail("Give it a name of letters, digits and _.");
  if (_column == "index" || _column == "count" || _column == "area")
    return fail(std::format("\"{}\" is what a formula reads: choose another "
                            "name.",
                            _column));
  if (_column == "position" && _part != Part::Points)
    return fail("Only points have a position to set.");
  const size_t count = from->count(_part);
  const auto much = making.where(*from, _part, where());
  if (!much)
    return nullptr;
  std::string error;
  const auto worked =
      PhGeometryFormula(_value).values(*from, _part, making.given(), &error);
  if (!worked)
    return fail(std::format("Value: {}", error));
  if (count == 0)
    return from;

  const PhGeometryColumn made{
      _column, std::make_shared<const PhGeometry::Values>(*worked)};
  const auto [least, most] = widthsOf(_column);
  const bool isColor = _column == "color";
  int width = made.width();
  if (most > 0 && width != least && width != most && width != 1 &&
      !(isColor && width == 3))
    return fail(std::format("\"{}\" is {} numbers, and that is {}.", _column,
                            most, width));

  const PhGeometryColumn *before = from->column(_part, _column);
  const auto places = from->positions();
  const int whole = most > 0 && width != least ? most : width;
  if (before && before->width() != whole)
    before = nullptr;
  const float otherwise = isColor || _column == "size" ? 1.0f : 0.0f;
  std::vector<std::array<float, 4>> numbers(count);
  for (size_t i = 0; i < count; ++i) {
    float to[4], was[4] = {otherwise, otherwise, otherwise, otherwise};
    made.read(i, to);
    if (width < whole) {
      if (width == 1)
        to[1] = to[2] = to[0];
      to[3] = isColor ? 1.0f : to[0];
    }
    if (_column == "position")
      for (int k = 0; k < 3; ++k)
        was[k] = places[i][k];
    else if (before)
      before->read(i, was);
    for (int k = 0; k < 4; ++k)
      numbers[i][k] =
          (*much)[i] == 1.0f ? to[k] : was[k] + (to[k] - was[k]) * (*much)[i];
  }
  if (_column == "position") {
    std::vector<PhVector3f> moved;
    moved.reserve(count);
    for (const auto &each : numbers)
      moved.emplace_back(each[0], each[1], each[2]);
    return PhGeometryModify::moved(from, std::move(moved));
  }
  auto to = std::make_shared<PhGeometry>(*from);
  to->setColumn(_part, _column, valuesOf(numbers, whole));
  return to;
}

// ── Delete ───────────────────────────────────────────────────────────────────

PhGeometryDeleteNode::PhGeometryDeleteNode() : PhGeometryWhereNode("Delete") {}

PhGeometryNode::Geometry
PhGeometryDeleteNode::make(PhGeometryMaking &making) const {
  const Geometry from = making.input("geometry");
  if (where().empty()) {
    making.report(PhDiagnostic::info(
        "Say which in \"where\": nothing is deleted until then."));
    return from;
  }
  const auto goes = making.where(*from, _part, where());
  if (!goes)
    return nullptr;
  std::vector<char> stays(goes->size());
  std::ranges::transform(*goes, stays.begin(),
                         [](float share) { return share == 0.0f; });
  return PhGeometryModify::keep(from, _part, stays);
}

// ── Scatter ──────────────────────────────────────────────────────────────────

PhGeometryScatterNode::PhGeometryScatterNode()
    : PhGeometryWhereNode("Scatter") {}

PhGeometryNode::Geometry
PhGeometryScatterNode::make(PhGeometryMaking &making) const {
  const Geometry from = making.input("geometry");
  const auto much = making.where(*from, Part::Faces, where());
  if (!much)
    return nullptr;
  return PhGeometryModify::scatter(from, {.count = _count,
                                          .perSquareMetre = _perSquareMetre,
                                          .seed = static_cast<uint32_t>(_seed),
                                          .much = *much,
                                          .spacing = _spacing});
}

// ── Copy to Points ───────────────────────────────────────────────────────────

PhGeometryCopyNode::PhGeometryCopyNode() : PhGeometryNode("Copy to Points") {
  addInput("points", "geometry");
  addInput("shape", "geometry");
}

PhGeometryNode::Geometry
PhGeometryCopyNode::make(PhGeometryMaking &making) const {
  return PhGeometryModify::copyTo(making.input("points"), making.input("shape"),
                                  {.facesOut = _facesOut,
                                   .size = _size,
                                   .sizeSpread = _sizeSpread,
                                   .turnSpread = _turnSpread,
                                   .seed = static_cast<uint32_t>(_seed)});
}

// ── Output ───────────────────────────────────────────────────────────────────

PhGeometryOutputNode::PhGeometryOutputNode()
    : PhGeometryNode("Geometry Output", false) {
  addInput("geometry", "geometry");
}

PhGeometryNode::Geometry
PhGeometryOutputNode::make(PhGeometryMaking &making) const {
  return making.input("geometry");
}

PH_REGISTRATION {
  PhEnum<PhGeometryPart>("GeometryPart")
      .module("Geometry")
      .value("Points", PhGeometryPart::Points)
      .value("Corners", PhGeometryPart::Corners)
      .value("Faces", PhGeometryPart::Faces)
      .value("Copies", PhGeometryPart::Copies);
  PhEnum<PhGeometryShape>("GeometryShape")
      .module("Geometry")
      .value("Box", PhGeometryShape::Box)
      .value("Sphere", PhGeometryShape::Sphere)
      .value("Cylinder", PhGeometryShape::Cylinder)
      .value("Cone", PhGeometryShape::Cone)
      .value("Torus", PhGeometryShape::Torus)
      .value("Capsule", PhGeometryShape::Capsule)
      .value("Grid", PhGeometryShape::Grid)
      .value("Circle", PhGeometryShape::Circle)
      .value("Line", PhGeometryShape::Line);
  PhEnum<PhGeometryCombine>("GeometryCombine")
      .module("Geometry")
      .value("Union", PhGeometryCombine::Union)
      .value("Subtract", PhGeometryCombine::Subtract)
      .value("Intersect", PhGeometryCombine::Intersect);
  PhEnum<PhGeometryNoiseWay>("GeometryNoiseWay")
      .module("Geometry")
      .value("Normal", PhGeometryNoiseWay::Normal)
      .value("Any", PhGeometryNoiseWay::Any);

  using Input = PhGeometryMeshNode;
  PhType<Input>("GeometryMeshNode")
      .module("Geometry")
      .constructor<>()
      .base<PhGeometryNode>()
      .typeMeta(PhMeta::Label, "Mesh Input")
      .typeMeta(PhMeta::Category, "Geometry")
      .typeMeta(PhMeta::Description,
                "The mesh of the node the graph is used on, to make something "
                "else of.")
      .property("joinFlat", &Input::joinsFlat, &Input::setJoinsFlat)
      .meta(PhMeta::Description,
            "Triangles that lie in one plane are one face: a box has six.");

  using Shape = PhGeometryShapeNode;
  PhType<Shape>("GeometryShapeNode")
      .module("Geometry")
      .constructor<>()
      .base<PhGeometryNode>()
      .typeMeta(PhMeta::Label, "Shape")
      .typeMeta(PhMeta::Category, "Geometry")
      .typeMeta(PhMeta::Description,
                "A box, a ball, a grid and the like, to start from.")
      .property("shape", &Shape::shape, &Shape::setShape)
      .property("size", &Shape::size, &Shape::setSize)
      .meta(PhMeta::EditorVisibleWhen, "hasSize")
      .meta(PhMeta::Unit, "m")
      .meta(PhMeta::Description, "Of a Grid only X and Z.")
      .property("radius", &Shape::radius, &Shape::setRadius)
      .meta(PhMeta::EditorVisibleWhen, "hasRadius")
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Unit, "m")
      .property("height", &Shape::height, &Shape::setHeight)
      .meta(PhMeta::EditorVisibleWhen, "hasHeight")
      .meta(PhMeta::Unit, "m")
      .meta(PhMeta::Description, "How far up it goes, a Line too.")
      .property("tube", &Shape::tube, &Shape::setTube)
      .meta(PhMeta::EditorVisibleWhen, "shape")
      .meta(PhMeta::EditorVisibleEquals, "Torus")
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Unit, "m")
      .meta(PhMeta::Description, "The radius of what goes round.")
      .property("segments", &Shape::segments, &Shape::setSegments)
      .meta(PhMeta::EditorVisibleWhen, "hasSegments")
      .meta(PhMeta::Min, 1)
      .meta(PhMeta::Max, kMostSegments)
      .meta(PhMeta::Description, "In how many parts it goes round, or across.")
      .property("rows", &Shape::rows, &Shape::setRows)
      .meta(PhMeta::EditorVisibleWhen, "hasRows")
      .meta(PhMeta::Min, 1)
      .meta(PhMeta::Max, kMostSegments)
      .meta(PhMeta::Description, "In how many the other way.")
      .property("closedLine", &Shape::closedLine, &Shape::setClosedLine)
      .meta(PhMeta::Label, "As a Line")
      .meta(PhMeta::EditorVisibleWhen, "shape")
      .meta(PhMeta::EditorVisibleEquals, "Circle")
      .meta(PhMeta::Description, "The line round it alone, with no face.")
      .readOnlyProperty("hasSize", &Shape::hasSize)
      .meta(PhMeta::EditorVisible, false)
      .meta(PhMeta::Transient)
      .readOnlyProperty("hasRadius", &Shape::hasRadius)
      .meta(PhMeta::EditorVisible, false)
      .meta(PhMeta::Transient)
      .readOnlyProperty("hasHeight", &Shape::hasHeight)
      .meta(PhMeta::EditorVisible, false)
      .meta(PhMeta::Transient)
      .readOnlyProperty("hasSegments", &Shape::hasSegments)
      .meta(PhMeta::EditorVisible, false)
      .meta(PhMeta::Transient)
      .readOnlyProperty("hasRows", &Shape::hasRows)
      .meta(PhMeta::EditorVisible, false)
      .meta(PhMeta::Transient);

  using Transform = PhGeometryTransformNode;
  PhType<Transform>("GeometryTransformNode")
      .module("Geometry")
      .constructor<>()
      .base<PhGeometryNode>()
      .typeMeta(PhMeta::Label, "Transform")
      .typeMeta(PhMeta::Category, "Geometry")
      .typeMeta(PhMeta::Description, "All of it moved, turned and scaled.")
      .property("translation", &Transform::translation,
                &Transform::setTranslation)
      .meta(PhMeta::Unit, "m")
      .property("rotation", &Transform::rotation, &Transform::setRotation)
      .meta(PhMeta::Unit, "deg")
      .property("scale", &Transform::scale, &Transform::setScale);

  PhType<PhGeometryMergeNode>("GeometryMergeNode")
      .module("Geometry")
      .constructor<>()
      .base<PhGeometryNode>()
      .typeMeta(PhMeta::Label, "Merge")
      .typeMeta(PhMeta::Category, "Geometry")
      .typeMeta(PhMeta::Description,
                "All that is wired into it as one: its pin takes any number "
                "of wires.");

  using Boolean = PhGeometryBooleanNode;
  PhType<Boolean>("GeometryBooleanNode")
      .module("Geometry")
      .constructor<>()
      .base<PhGeometryNode>()
      .typeMeta(PhMeta::Label, "Boolean")
      .typeMeta(PhMeta::Category, "Geometry")
      .typeMeta(PhMeta::Description,
                "Solids put together, cut out of one another, or what is in "
                "all of them. It keeps their normals, colours, texture "
                "coordinates and materials, and no other values.")
      .property("operation", &Boolean::operation, &Boolean::setOperation)
      .meta(PhMeta::Description,
            "Subtract takes all that is wired into \"other\" out of the "
            "first.");

  PhType<PhGeometryWhereNode>("GeometryWhereNode")
      .module("Geometry")
      .base<PhGeometryNode>()
      .typeMeta(PhMeta::Description, "Does something to a part of it.")
      .property("where", &PhGeometryWhereNode::where,
                &PhGeometryWhereNode::setWhere)
      .meta(PhMeta::Description,
            "A formula that says which: \"normal.y > 0.5\", "
            "\"random(index) < 0.3\", \"position.y > height\"; a number "
            "between 0 and 1 is a part of it. It reads position, normal, "
            "index, count, a face's area, the values there are, and what the "
            "Graph Input declares. Empty is all of them.");

  using Extrude = PhGeometryExtrudeNode;
  PhType<Extrude>("GeometryExtrudeNode")
      .module("Geometry")
      .constructor<>()
      .base<PhGeometryWhereNode>()
      .typeMeta(PhMeta::Label, "Extrude")
      .typeMeta(PhMeta::Category, "Geometry")
      .typeMeta(PhMeta::Description,
                "Faces pushed out, with sides of their own. After it the "
                "pushed ones have a value \"top\" that is 1, and the new "
                "ones \"side\".")
      .property("distance", &Extrude::distance, &Extrude::setDistance)
      .meta(PhMeta::Unit, "m")
      .meta(PhMeta::Description, "How far out; below 0, into it.")
      .property("inset", &Extrude::inset, &Extrude::setInset)
      .meta(PhMeta::Widget, "slider")
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Max, 1.0)
      .meta(PhMeta::Description,
            "How much smaller they get: 0 as large as they were, 1 a point.")
      .property("together", &Extrude::isTogether, &Extrude::setTogether)
      .meta(PhMeta::Description,
            "Faces beside each other go as one, without sides between them.");

  using Noise = PhGeometryNoiseNode;
  PhType<Noise>("GeometryNoiseNode")
      .module("Geometry")
      .constructor<>()
      .base<PhGeometryWhereNode>()
      .typeMeta(PhMeta::Label, "Noise")
      .typeMeta(PhMeta::Category, "Geometry")
      .typeMeta(PhMeta::Description, "Points moved by a smooth noise.")
      .property("way", &Noise::way, &Noise::setWay)
      .meta(PhMeta::Description, "Normal moves them out and in, Any every way.")
      .property("amount", &Noise::amount, &Noise::setAmount)
      .meta(PhMeta::Unit, "m")
      .meta(PhMeta::Description, "How far they go at most.")
      .property("size", &Noise::size, &Noise::setSize)
      .meta(PhMeta::Min, 0.0001)
      .meta(PhMeta::Unit, "m")
      .meta(PhMeta::Description, "How large its bumps are.")
      .property("detail", &Noise::detail, &Noise::setDetail)
      .meta(PhMeta::Min, 1)
      .meta(PhMeta::Max, 8)
      .meta(PhMeta::Description,
            "How many layers of it, each half as large as the one before.")
      .property("flow", &Noise::flow, &Noise::setFlow)
      .meta(PhMeta::Description,
            "As it grows the noise changes: give it time on a pin.")
      .property("seed", &Noise::seed, &Noise::setSeed)
      .meta(PhMeta::Description, "Another number gives another noise.");

  using Set = PhGeometrySetValueNode;
  PhType<Set>("GeometrySetValueNode")
      .module("Geometry")
      .constructor<>()
      .base<PhGeometryWhereNode>()
      .typeMeta(PhMeta::Label, "Set Value")
      .typeMeta(PhMeta::Category, "Geometry")
      .typeMeta(PhMeta::Description,
                "A value for each point, face, corner or copy, worked out by "
                "a formula: its colour, its size, where it is, or one of any "
                "name for the nodes after it to read.")
      .property("part", &Set::part, &Set::setPart)
      .property("column", &Set::column, &Set::setColumn)
      .meta(PhMeta::Label, "Name")
      .meta(PhMeta::Description,
            "What it is called. These mean something: position, normal, "
            "color, uv, size and rotation (of what is copied to a point), "
            "velocity, material (the number of a face's).")
      .property("value", &Set::value, &Set::setValue)
      .meta(PhMeta::Description,
            "\"vec3(1, 0.5, 0)\", \"position * 1.2\", "
            "\"random(index)\"; it reads what \"where\" does.");

  using Delete = PhGeometryDeleteNode;
  PhType<Delete>("GeometryDeleteNode")
      .module("Geometry")
      .constructor<>()
      .base<PhGeometryWhereNode>()
      .typeMeta(PhMeta::Label, "Delete")
      .typeMeta(PhMeta::Category, "Geometry")
      .typeMeta(PhMeta::Description,
                "Takes away the points, faces or copies \"where\" says.")
      .property("part", &Delete::part, &Delete::setPart);

  using Scatter = PhGeometryScatterNode;
  PhType<Scatter>("GeometryScatterNode")
      .module("Geometry")
      .constructor<>()
      .base<PhGeometryWhereNode>()
      .typeMeta(PhMeta::Label, "Scatter")
      .typeMeta(PhMeta::Category, "Geometry")
      .typeMeta(PhMeta::Description,
                "Points all over its faces, facing as those do, for Copy to "
                "Points. Where \"where\" is less there are fewer.")
      .property("count", &Scatter::count, &Scatter::setCount)
      .meta(PhMeta::Min, 0.0)
      .property("perSquareMetre", &Scatter::perSquareMetre,
                &Scatter::setPerSquareMetre)
      .meta(PhMeta::Description,
            "That many on each square metre, rather than in all.")
      .property("spacing", &Scatter::spacing, &Scatter::setSpacing)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Step, 0.01)
      .meta(PhMeta::Unit, "m")
      .meta(PhMeta::Description,
            "No two points are nearer to each other: where there is no room "
            "for them there are fewer.")
      .property("seed", &Scatter::seed, &Scatter::setSeed)
      .meta(PhMeta::Description, "Another number puts them elsewhere.");

  using Copy = PhGeometryCopyNode;
  PhType<Copy>("GeometryCopyNode")
      .module("Geometry")
      .constructor<>()
      .base<PhGeometryNode>()
      .typeMeta(PhMeta::Label, "Copy to Points")
      .typeMeta(PhMeta::Category, "Geometry")
      .typeMeta(PhMeta::Description,
                "The shape once on every point, as large and turned as the "
                "point's size and rotation say.")
      .property("facesOut", &Copy::facesOut, &Copy::setFacesOut)
      .meta(PhMeta::Description,
            "Upright along the way each point faces, rather than along Y.")
      .property("size", &Copy::size, &Copy::setSize)
      .property("sizeSpread", &Copy::sizeSpread, &Copy::setSizeSpread)
      .meta(PhMeta::Widget, "slider")
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Max, 1.0)
      .meta(PhMeta::Description, "How much smaller some of them are.")
      .property("turnSpread", &Copy::turnSpread, &Copy::setTurnSpread)
      .meta(PhMeta::Widget, "slider")
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Max, 360.0)
      .meta(PhMeta::Unit, "deg")
      .meta(PhMeta::Description,
            "How differently they are turned about their upright.")
      .property("seed", &Copy::seed, &Copy::setSeed)
      .meta(PhMeta::Description, "Another number does so differently.");

  PhType<PhGeometryOutputNode>("GeometryOutputNode")
      .module("Geometry")
      .constructor<>()
      .base<PhGeometryNode>()
      .typeMeta(PhMeta::Label, "Geometry Output")
      .typeMeta(PhMeta::Category, "Geometry")
      .typeMeta(PhMeta::Description,
                "What the graph comes to: the shape it gives the node it is "
                "used on.");
}
