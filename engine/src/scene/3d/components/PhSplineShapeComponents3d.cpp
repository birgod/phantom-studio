#include "scene/3d/components/PhSplineShapeComponents3d.hpp"

#include "core/PhMeshExtrude.hpp"
#include "core/PhOutlines.hpp"
#include "reflection/PhReflection.hpp"
#include "scene/3d/PhNode3d.hpp"
#include "scene/3d/components/PhSplineComponent3d.hpp"
#include "scene/PhSceneMeta.hpp"

#include <algorithm>
#include <format>
#include <utility>

namespace {

// From the space of `from` to that of `to`; its own stays as it is wherever
// the node goes.
PhMatrix4f between(const PhNode3d &from, const PhNode3d &to) {
  return &from == &to ? PhMatrix4f::Identity()
                      : to.worldMatrix().inverse() * from.worldMatrix();
}

PhDiagnostic noSpline(bool chosen) {
  return PhDiagnostic::info(
      chosen ? "That node has no Spline."
             : "Choose the node with the spline, or add a Spline beside this.");
}

} // namespace

// ── Extrude ──────────────────────────────────────────────────────────────────

void PhExtrudeComponent3d::setSpline(PhRef<PhNode3d> spline) {
  if (_spline.get() == spline.get())
    return;
  // Looked at in the next step, which finds another path.
  _spline = std::move(spline);
  notifyPropertyChanged("spline");
}
void PhExtrudeComponent3d::setDepth(float metres) {
  change(_depth, std::max(metres, 0.0f), "depth");
}
void PhExtrudeComponent3d::setLineWidth(float metres) {
  change(_lineWidth, std::max(metres, 0.0f), "lineWidth");
}
void PhExtrudeComponent3d::setBevel(float metres) {
  change(_bevel, std::max(metres, 0.0f), "bevel");
}
void PhExtrudeComponent3d::setBevelSteps(int steps) {
  change(_bevelSteps, std::clamp(steps, 1, 16), "bevelSteps");
}

bool PhExtrudeComponent3d::lookAround() {
  const PhNode3d *owner = node();
  const PhNode3d *on = _spline.get() ? _spline.get() : owner;
  std::vector<PhSplineShape3d> shapes;
  const bool found = PhSplineComponent3d::on(on) != nullptr;
  if (found) {
    shapes.push_back(PhSplineComponent3d::on(on)->shape(between(*on, *owner)));
    for (size_t i = 0; i < on->childCount(); ++i) {
      const PhNode3d *child = on->getChild(i);
      if (!child || !child->isActive())
        continue;
      if (const auto *inner = PhSplineComponent3d::on(child))
        shapes.push_back(
            inner->shape(between(*on, *owner) * child->transform().toMatrix()));
    }
  }
  const bool ownSides = hasMaterial(1);
  bool changed = std::exchange(_found, found) != found;
  changed |= std::exchange(_ownSides, ownSides) != ownSides;
  // It is told apart in what it says.
  const bool chosen = _spline.get() != nullptr;
  changed |= std::exchange(_chosen, chosen) != chosen;
  changed |= _paths.size() != shapes.size();
  _paths.resize(shapes.size());
  for (size_t i = 0; i < shapes.size(); ++i)
    changed |= PhSplineComponent3d::update(_paths[i], std::move(shapes[i]));
  return changed;
}

PhMeshModifierComponent3d::Mesh PhExtrudeComponent3d::modify(const Mesh &) {
  if (!_found) {
    report(noSpline(_chosen));
    return nullptr;
  }
  std::vector<PhOutlines::Outline> outlines;
  for (const auto &path : _paths) {
    if (!path->isValid())
      continue;
    PhOutlines::Outline line;
    for (const PhVector3f &point : path->polyline())
      line.push_back({point.x(), point.y()});
    if (_lineWidth <= 0.0f) {
      outlines.push_back(std::move(line));
      continue;
    }
    PhOutlines::Pen pen;
    pen.width = _lineWidth;
    pen.join = PhOutlines::Pen::Join::Round;
    pen.cap = PhOutlines::Pen::Cap::Round;
    pen.tolerance = _lineWidth * 0.002f;
    const auto drawn = PhOutlines::stroke(line, path->isClosed(), pen);
    outlines.insert(outlines.end(), drawn.begin(), drawn.end());
  }
  outlines = PhOutlines::enclosed(outlines, _lineWidth > 0.0f
                                                ? PhOutlines::Rule::NonZero
                                                : PhOutlines::Rule::EvenOdd);
  PhMeshExtrude::Settings settings;
  settings.depth = _depth;
  settings.bevel = _bevel;
  settings.bevelSteps = _bevelSteps;
  PhVector2f least(1e30f, 1e30f), most(-1e30f, -1e30f);
  for (const auto &outline : outlines)
    for (const PhVector2f &p : outline) {
      least = {std::min(least.x(), p.x()), std::min(least.y(), p.y())};
      most = {std::max(most.x(), p.x()), std::max(most.y(), p.y())};
    }
  const float width = most.x() - least.x(), height = most.y() - least.y();
  // Nobody sees it, and half of the points are gone.
  settings.tolerance = std::max(width, height) * 0.0002f;
  PhMeshExtrude::Solid solid;
  if (!outlines.empty())
    solid = PhMeshExtrude::extrude(outlines, settings);
  if (solid.faces.empty()) {
    report(PhDiagnostic::info(
        "The spline goes round nothing: it takes three or more points that "
        "are not in one line, or a Line Width."));
    return nullptr;
  }
  // A picture on the faces covers all of them; on the sides it lies by the
  // metre.
  std::vector<bool> ofFace(solid.vertices.size());
  for (const uint32_t index : solid.faces)
    ofFace[index] = true;
  for (size_t i = 0; i < solid.vertices.size(); ++i)
    if (PhMesh3d::Vertex &vertex = solid.vertices[i]; ofFace[i])
      vertex.texCoord = {(vertex.position.x() - least.x()) / width,
                         (most.y() - vertex.position.y()) / height};
  report(PhDiagnostic::ok(std::format(
      "{} triangles.", (solid.faces.size() + solid.sides.size()) / 3)));
  return PhMeshExtrude::meshOf(solid, _ownSides ? 1 : 0);
}

// ── Lathe ────────────────────────────────────────────────────────────────────

void PhLatheComponent3d::setSpline(PhRef<PhNode3d> spline) {
  if (_spline.get() == spline.get())
    return;
  _spline = std::move(spline);
  notifyPropertyChanged("spline");
}
void PhLatheComponent3d::setTurn(float degrees) {
  change(_lathe.turn, std::clamp(degrees, 0.0f, 360.0f), "turn");
}
void PhLatheComponent3d::setSides(int sides) {
  change(_lathe.sides, std::clamp(sides, 3, 1024), "sides");
}
void PhLatheComponent3d::setStep(float metres) {
  change(_lathe.step, std::max(metres, 0.001f), "step");
}

bool PhLatheComponent3d::lookAround() {
  const PhNode3d *owner = node();
  const PhNode3d *on = _spline.get() ? _spline.get() : owner;
  const PhSplineComponent3d *spline = PhSplineComponent3d::on(on);
  PhSplineShape3d shape;
  if (spline)
    shape = spline->shape(between(*on, *owner));
  const bool found = spline != nullptr, ownCuts = hasMaterial(1);
  bool changed = std::exchange(_found, found) != found;
  changed |= std::exchange(_ownCuts, ownCuts) != ownCuts;
  // It is told apart in what it says.
  const bool chosen = _spline.get() != nullptr;
  changed |= std::exchange(_chosen, chosen) != chosen;
  changed |= PhSplineComponent3d::update(_path, std::move(shape));
  return changed;
}

PhMeshModifierComponent3d::Mesh PhLatheComponent3d::modify(const Mesh &) {
  if (!_found) {
    report(noSpline(_chosen));
    return nullptr;
  }
  if (!_path->isValid()) {
    report(PhDiagnostic::info(
        "The spline has fewer than two points in different places."));
    return nullptr;
  }
  float used = _lathe.step;
  const Mesh made = phLatheMesh(*_path, _lathe, _ownCuts ? 1 : 0, &used);
  if (!made->isValid())
    report(PhDiagnostic::info(
        "None of it is there: Turn is 0, or the spline lies on the axis."));
  else if (used > _lathe.step * 1.001f)
    report(PhDiagnostic::warning(std::format(
        "Drawn with a ring every {:.3f} m: more would be over two million "
        "triangles.",
        used)));
  else
    report(
        PhDiagnostic::ok(std::format("{} triangles.", made->indexCount() / 3)));
  return made;
}

PH_REGISTRATION {
  using Extrude = PhExtrudeComponent3d;
  PhType<Extrude>("ExtrudeComponent3d")
      .module("Scene3d")
      .constructor<>()
      .base<PhMeshModifierComponent3d>()
      .typeMeta(PhMeta::NodePreset, "Extrude")
      .typeMeta(PhMeta::PresetCategory, "Geometry")
      .typeMeta(PhMeta::PresetCompanions, "SplineComponent3d")
      .typeMeta(PhMeta::CompanionComponents, "MeshComponent3d")
      .typeMeta(PhMeta::Unique)
      .typeMeta(PhMeta::Label, "Extrude")
      .typeMeta(PhMeta::Description,
                "What a Spline goes round, given a thickness. Splines on nodes "
                "right under it make holes in it, or further parts beside it.")
      .property("spline", &Extrude::spline, &Extrude::setSpline)
      .meta(PhMeta::Description,
            "The node with the Spline to fill. Empty: this node's own.")
      .property("depth", &Extrude::depth, &Extrude::setDepth)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Step, 0.01)
      .meta(PhMeta::Unit, "m")
      .meta(PhMeta::Description,
            "How thick it is. The sides have the renderer's second material, "
            "or the first where there is no other.")
      .property("lineWidth", &Extrude::lineWidth, &Extrude::setLineWidth)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Step, 0.01)
      .meta(PhMeta::Unit, "m")
      .meta(PhMeta::Description,
            "Above 0, the line itself is what is there, this wide. At 0, what "
            "is within it.")
      .property("bevel", &Extrude::bevel, &Extrude::setBevel)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Step, 0.002)
      .meta(PhMeta::Unit, "m")
      .meta(PhMeta::Description,
            "How much of its edges is taken off, at most half the depth.")
      .readOnlyProperty("bevelled", &Extrude::bevelled)
      .meta(PhMeta::EditorVisible, false)
      .meta(PhMeta::Transient)
      .property("bevelSteps", &Extrude::bevelSteps, &Extrude::setBevelSteps)
      .meta(PhMeta::Min, 1)
      .meta(PhMeta::Max, 16)
      .meta(PhMeta::EditorVisibleWhen, "bevelled")
      .meta(PhMeta::EditorVisibleEquals, "true")
      .meta(PhMeta::Description,
            "In how many steps the edges are rounded. 1 cuts them off "
            "straight.");

  using Lathe = PhLatheComponent3d;
  PhType<Lathe>("LatheComponent3d")
      .module("Scene3d")
      .constructor<>()
      .base<PhMeshModifierComponent3d>()
      .typeMeta(PhMeta::NodePreset, "Lathe")
      .typeMeta(PhMeta::PresetCategory, "Geometry")
      .typeMeta(PhMeta::PresetCompanions, "SplineComponent3d")
      .typeMeta(PhMeta::CompanionComponents, "MeshComponent3d")
      .typeMeta(PhMeta::Unique)
      .typeMeta(PhMeta::Label, "Lathe")
      .typeMeta(PhMeta::Description,
                "A Spline turned round this node's Y axis: bottles, bowls, "
                "columns.")
      .property("spline", &Lathe::spline, &Lathe::setSpline)
      .meta(PhMeta::Description,
            "The node with the Spline to turn. Empty: this node's own.")
      .property("turn", &Lathe::turn, &Lathe::setTurn)
      .meta(PhMeta::Widget, "slider")
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 360)
      .meta(PhMeta::Unit, "deg")
      .meta(PhMeta::Description,
            "How far it is turned. Move it from 0 to 360 and the shape comes "
            "round. Its cut faces have the renderer's second material, or the "
            "first where there is no other.")
      .property("start", &Lathe::start, &Lathe::setStart)
      .meta(PhMeta::Step, 1)
      .meta(PhMeta::Unit, "deg")
      .meta(PhMeta::Description, "Where the turn begins; 0 is at +X.")
      .property("sides", &Lathe::sides, &Lathe::setSides)
      .meta(PhMeta::Min, 3)
      .meta(PhMeta::Max, 1024)
      .meta(PhMeta::Description, "How round a whole turn is.")
      .property("step", &Lathe::step, &Lathe::setStep)
      .meta(PhMeta::Min, 0.001)
      .meta(PhMeta::Step, 0.01)
      .meta(PhMeta::Unit, "m")
      .meta(PhMeta::Description,
            "How finely it follows the spline: from each ring to the next.")
      .property("solid", &Lathe::isSolid, &Lathe::setSolid)
      .meta(PhMeta::Description,
            "The ends of a spline that is not closed go on to the axis, which "
            "makes a body of it. Off, it is a thin sheet, open like a cup.");
}
