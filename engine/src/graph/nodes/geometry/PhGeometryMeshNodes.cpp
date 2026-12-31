#include "graph/nodes/geometry/PhGeometryMeshNodes.hpp"

#include "core/PhGeometryModify.hpp"
#include "core/PhGeometryRebuild.hpp"
#include "core/PhMesh3d.hpp"
#include "core/PhMeshModify.hpp"
#include "core/PhMeshRebuild.hpp"
#include "core/PhMeshSimplify.hpp"
#include "core/PhString.hpp"
#include "graph/PhGraphMeta.hpp"
#include "graph/PhGraphPort.hpp"
#include "math/PhAABB.hpp"
#include "os/PhThread.hpp"
#include "reflection/PhReflection.hpp"

#include <format>
#include <memory>
#include <span>
#include <utility>
#include <vector>

namespace {

using Geometry = PhGeometry::Ref;
using Part = PhGeometryPart;
using Mesh = std::shared_ptr<PhMesh3d>;
using Shares = std::span<const float>;

PhAABB boundsOf(const PhGeometry &geometry) {
  PhAABB bounds;
  for (const PhVector3f &at : geometry.positions())
    bounds.expand(at);
  return bounds;
}

// Of what is there of a solid: the holes in it are what a cut leaves open.
PhDiagnostic openThere(const std::string &what) {
  return PhDiagnostic::warning(
      what + "It could not be closed everywhere: there are holes in it. Put a "
             "Close Holes before it.");
}

} // namespace

// ── Subdivide ────────────────────────────────────────────────────────────────

PhGeometrySubdivideNode::PhGeometrySubdivideNode()
    : PhGeometryNode("Subdivide") {
  addInput("geometry", "geometry");
}

PhGeometryNode::Geometry
PhGeometrySubdivideNode::make(PhGeometryMaking &making) const {
  int reached = 0;
  const Geometry made = PhGeometryRebuild::subdivide(
      making.input("geometry"),
      {.levels = _levels, .round = _round, .crease = _crease}, &reached);
  if (reached < _levels)
    making.report(PhDiagnostic::warning(std::format(
        "Done {} times of {}: once more would be over two million faces.",
        reached, _levels)));
  return made;
}

// ── Smooth ───────────────────────────────────────────────────────────────────

PhGeometrySmoothNode::PhGeometrySmoothNode() : PhGeometryWhereNode("Smooth") {}

PhGeometryNode::Geometry
PhGeometrySmoothNode::make(PhGeometryMaking &making) const {
  const Geometry from = making.input("geometry");
  const auto much = making.where(*from, Part::Points, where());
  if (!much)
    return nullptr;
  return PhGeometryRebuild::smooth(from, {.times = _times,
                                          .strength = _strength,
                                          .keepVolume = _keepsVolume,
                                          .much = *much});
}

// ── Normals ──────────────────────────────────────────────────────────────────

PhGeometryNormalsNode::PhGeometryNormalsNode() : PhGeometryNode("Normals") {
  addInput("geometry", "geometry");
}

PhGeometryNode::Geometry
PhGeometryNormalsNode::make(PhGeometryMaking &making) const {
  PhGeometryRebuild::Shading shading;
  const Geometry made = PhGeometryRebuild::shade(
      making.input("geometry"), _crease,
      static_cast<PhGeometryRebuild::Facing>(_facing), &shading);
  making.report(PhDiagnostic::ok(
      shading.turned > 0
          ? std::format("{} hard edges; {} of {} faces turned.", shading.hard,
                        shading.turned, made->faceCount())
          : std::format("{} hard edges.", shading.hard)));
  return made;
}

// ── Twist, bend, taper ───────────────────────────────────────────────────────

PhGeometryDeformNode::PhGeometryDeformNode()
    : PhGeometryWhereNode("Twist, Bend, Taper") {}

void PhGeometryDeformNode::setKind(PhGeometryDeform kind) {
  if (_kind == kind)
    return;
  change(_kind, kind, "kind");
  notifyPropertyChanged("turns");
}

PhGeometryNode::Geometry
PhGeometryDeformNode::make(PhGeometryMaking &making) const {
  const Geometry from = PhGeometryModify::written(making.input("geometry"));
  const auto much = making.where(*from, Part::Points, where());
  if (!much)
    return nullptr;
  if (from->pointCount() == 0)
    return from;
  const auto to = PhMeshModify::deforming(
      {.kind = static_cast<PhMeshModify::DeformKind>(_kind),
       .axis = static_cast<int>(_axis),
       .angle = _angle,
       .direction = _direction,
       .width = _endWidth,
       .from = _from,
       .to = _to},
      boundsOf(*from));
  if (!to)
    making.report(PhDiagnostic::info(
        "It is flat along that axis: there is nothing to do."));
  return PhGeometryRebuild::move(from, to, *much);
}

// ── Bevel ────────────────────────────────────────────────────────────────────

PhGeometryBevelNode::PhGeometryBevelNode() : PhGeometryWhereNode("Bevel") {}

PhGeometryNode::Geometry
PhGeometryBevelNode::make(PhGeometryMaking &making) const {
  const Geometry from = PhGeometryModify::written(making.input("geometry"));
  const auto much = making.where(*from, Part::Points, where());
  if (!much)
    return nullptr;
  int count = 0;
  const Geometry made = PhGeometryRebuild::throughMesh(
      from,
      [&](const Mesh &mesh, Shares shares) {
        return PhMeshRebuild::bevel(mesh,
                                    {.width = _size,
                                     .steps = _steps,
                                     .over = _over,
                                     .slot = static_cast<uint32_t>(_material),
                                     .much = shares},
                                    &count);
      },
      where().empty() ? Shares() : Shares(*much));
  making.report(PhDiagnostic::ok(
      std::format("{} edges, {} faces.", count, made->faceCount())));
  return made;
}

// ── Close Holes ──────────────────────────────────────────────────────────────

PhGeometryCloseHolesNode::PhGeometryCloseHolesNode()
    : PhGeometryNode("Close Holes") {
  addInput("geometry", "geometry");
}

PhGeometryNode::Geometry
PhGeometryCloseHolesNode::make(PhGeometryMaking &making) const {
  PhMeshRebuild::Holes holes;
  const Geometry made = PhGeometryRebuild::throughMesh(
      making.input("geometry"), [&](const Mesh &mesh, Shares) {
        return PhMeshRebuild::closeHoles(mesh, _mostEdges, &holes);
      });
  making.report(PhDiagnostic::ok(
      holes.found == 0
          ? std::string("It has no holes.")
          : std::format("{} of {} holes closed.", holes.closed, holes.found)));
  return made;
}

// ── Decimate ─────────────────────────────────────────────────────────────────

PhGeometryDecimateNode::PhGeometryDecimateNode() : PhGeometryNode("Decimate") {
  addInput("geometry", "geometry");
}

PhGeometryNode::Geometry
PhGeometryDecimateNode::make(PhGeometryMaking &making) const {
  size_t before = 0, after = 0;
  const Geometry made = PhGeometryRebuild::throughMesh(
      making.input("geometry"), [&](const Mesh &mesh, Shares) {
        const PhAABB &bounds = mesh->localBounds();
        // Without a limit, as far as it is large.
        const float error =
            _error > 0.0f ? _error : (bounds.max - bounds.min).length();
        const Mesh less =
            _keep >= 1.0f ? mesh
                          : phSimplifyRenderMesh(mesh, error, _crease, _keep);
        before = mesh->indexCount() / 3;
        after = less->indexCount() / 3;
        return less;
      });
  making.report(
      PhDiagnostic::ok(std::format("{} triangles of {}.", after, before)));
  return made;
}

// ── Remesh ───────────────────────────────────────────────────────────────────

PhGeometryRemeshNode::PhGeometryRemeshNode() : PhGeometryNode("Remesh") {
  addInput("geometry", "geometry");
}

PhGeometryNode::Geometry
PhGeometryRemeshNode::make(PhGeometryMaking &making) const {
  float used = _cell;
  bool isThin = false;
  const Geometry made = PhGeometryRebuild::throughMesh(
      making.input("geometry"), [&](const Mesh &mesh, Shares) {
        Mesh even = PhMeshRebuild::remesh(mesh, _cell, _grow, 160, &used);
        isThin = !even->isValid();
        return isThin ? mesh : even;
      });
  if (isThin)
    making.report(PhDiagnostic::warning(
        "There is no inside to it, or it is thinner than a cell. Close Holes "
        "before it, or Grow, gives it one."));
  else if (used > _cell * 1.001f)
    making.report(PhDiagnostic::warning(std::format(
        "Made at {:.3f} m, which is as fine as one this large can be: {} "
        "faces.",
        used, made->faceCount())));
  return made;
}

// ── Mirror ───────────────────────────────────────────────────────────────────

PhGeometryMirrorNode::PhGeometryMirrorNode() : PhGeometryNode("Mirror") {
  addInput("geometry", "geometry");
}

PhGeometryNode::Geometry
PhGeometryMirrorNode::make(PhGeometryMaking &making) const {
  const Geometry from = making.input("geometry");
  const Geometry made = PhGeometryRebuild::mirror(from, static_cast<int>(_axis),
                                                  _at, _cut, _below);
  if (made->isEmpty() && !from->isEmpty())
    making.report(
        PhDiagnostic::warning("None of it is on that side of the plane."));
  return made;
}

// ── Cut ──────────────────────────────────────────────────────────────────────

PhGeometryCutNode::PhGeometryCutNode() : PhGeometryNode("Cut") {
  addInput("geometry", "geometry");
}

PhGeometryNode::Geometry
PhGeometryCutNode::make(PhGeometryMaking &making) const {
  if (!(_direction.length() > 1e-6f)) {
    making.report(PhDiagnostic::warning("The direction is 0: it says no way."));
    return making.input("geometry");
  }
  int left = 0;
  const Geometry made = PhGeometryRebuild::cut(making.input("geometry"),
                                               {.way = _direction,
                                                .from = _from,
                                                .to = _to,
                                                .close = _closes,
                                                .slot = _material},
                                               &left);
  if (_closes && left > 0)
    making.report(openThere(""));
  return made;
}

// ── Fracture ─────────────────────────────────────────────────────────────────

PhGeometryFractureNode::PhGeometryFractureNode() : PhGeometryNode("Fracture") {
  addInput("geometry", "geometry");
  addInput("points", "geometry");
}

PhGeometryNode::Geometry
PhGeometryFractureNode::make(PhGeometryMaking &making) const {
  const Geometry from = PhGeometryModify::written(making.input("geometry"));
  const Geometry points = PhGeometryModify::written(making.input("points"));
  PhGeometryRebuild::Break how{
      .gap = _gap,
      .slot = _material,
      .apart = _apart,
      .threads = static_cast<int>(PhThread::backgroundComputeThreads())};
  bool isMore = false;
  if (points->pointCount() > 0) {
    isMore = points->pointCount() > size_t(MostPieces);
    how.seeds.assign(points->positions().begin(),
                     points->positions().begin() +
                         static_cast<std::ptrdiff_t>(std::min(
                             points->pointCount(), size_t(MostPieces))));
  } else if (from->faceCount() > 0) {
    how.seeds = PhMeshRebuild::scatter(PhGeometryModify::toMesh(from), _count,
                                       static_cast<uint32_t>(_seed));
  }
  PhGeometryRebuild::Broken broken;
  const Geometry made = PhGeometryRebuild::fracture(from, how, &broken);
  const std::string pieces = std::format("{} pieces. ", broken.pieces);
  if (from->isEmpty())
    return made;
  if (broken.pieces == 0)
    making.report(PhDiagnostic::warning(
        "Nothing of it is left: it has no faces, or the gap is too wide."));
  else if (broken.left > 0)
    making.report(openThere(pieces));
  else if (isMore)
    making.report(PhDiagnostic::warning(std::format(
        "{}Points after the first {} are left out.", pieces, MostPieces)));
  else
    making.report(PhDiagnostic::ok(
        std::format("{} pieces, {} faces.", broken.pieces, made->faceCount())));
  return made;
}

// ── Number Pieces ────────────────────────────────────────────────────────────

PhGeometryPiecesNode::PhGeometryPiecesNode() : PhGeometryNode("Number Pieces") {
  addInput("geometry", "geometry");
}

PhGeometryNode::Geometry
PhGeometryPiecesNode::make(PhGeometryMaking &making) const {
  if (!isName(_column)) {
    making.report(
        PhDiagnostic::error("Give it a name of letters, digits and _."));
    return nullptr;
  }
  int count = 0;
  const Geometry made = PhGeometryRebuild::number(
      PhGeometryModify::written(making.input("geometry")), _column, &count);
  making.report(PhDiagnostic::ok(std::format("{} pieces.", count)));
  return made;
}

// ── Texture Layout ───────────────────────────────────────────────────────────

PhGeometryLayoutNode::PhGeometryLayoutNode()
    : PhGeometryNode("Texture Layout") {
  addInput("geometry", "geometry");
}

void PhGeometryLayoutNode::setKind(PhGeometryLayout kind) {
  if (_kind == kind)
    return;
  change(_kind, kind, "kind");
  notifyPropertyChanged("hasAxis");
}

PhGeometryNode::Geometry
PhGeometryLayoutNode::make(PhGeometryMaking &making) const {
  return PhGeometryRebuild::layOut(
      making.input("geometry"), static_cast<PhGeometryRebuild::Layout>(_kind),
      static_cast<int>(_axis), _fits, _repeat);
}

// ── Copy Values ──────────────────────────────────────────────────────────────

PhGeometryCopyValuesNode::PhGeometryCopyValuesNode()
    : PhGeometryNode("Copy Values") {
  addInput("geometry", "geometry");
  addInput("from", "geometry");
}

PhGeometryNode::Geometry
PhGeometryCopyValuesNode::make(PhGeometryMaking &making) const {
  PhGeometryRebuild::Copying how{.part = _part};
  std::string name;
  for (const char c : _names + ",") {
    if (PhString::isAsciiAlnum(c) || c == '_') {
      name += c;
      continue;
    }
    if (c != ',' && c != ' ') {
      making.report(PhDiagnostic::error(
          "Names are of letters, digits and _, with commas between them."));
      return nullptr;
    }
    if (!name.empty())
      how.names.push_back(std::exchange(name, {}));
  }
  if (_within > 0.0f)
    how.within = _within;
  const Geometry from = making.input("from");
  if (from->isEmpty()) {
    making.report(PhDiagnostic::info("Nothing is wired into \"from\"."));
    return making.input("geometry");
  }
  std::vector<std::string> missing;
  const Geometry made = PhGeometryRebuild::copyValues(making.input("geometry"),
                                                      from, how, &missing);
  if (!missing.empty())
    making.report(PhDiagnostic::warning(
        std::format("\"from\" has no value called {}.", missing.front())));
  return made;
}

// ── Distance ─────────────────────────────────────────────────────────────────

PhGeometryDistanceNode::PhGeometryDistanceNode() : PhGeometryNode("Distance") {
  addInput("geometry", "geometry");
  addInput("to", "geometry");
}

PhGeometryNode::Geometry
PhGeometryDistanceNode::make(PhGeometryMaking &making) const {
  if (!isName(_column)) {
    making.report(PhDiagnostic::error(
        "A value has a name of letters, digits and _, as in \"distance\"."));
    return nullptr;
  }
  const Geometry to = making.input("to");
  if (to->isEmpty())
    making.report(PhDiagnostic::info("Nothing is wired into \"to\"."));
  return PhGeometryRebuild::measure(making.input("geometry"), to, _column,
                                    _most);
}

// ── Stick to Surface ─────────────────────────────────────────────────────────

PhGeometryStickNode::PhGeometryStickNode()
    : PhGeometryWhereNode("Stick to Surface") {
  addInput("onto", "geometry");
}

PhGeometryNode::Geometry
PhGeometryStickNode::make(PhGeometryMaking &making) const {
  const Geometry from = making.input("geometry"), onto = making.input("onto");
  const auto much = making.where(*from, Part::Points, where());
  if (!much)
    return nullptr;
  if (onto->isEmpty())
    making.report(PhDiagnostic::info("Nothing is wired into \"onto\"."));
  PhGeometryRebuild::Sticking how{
      .above = _above, .turn = _turns, .much = *much};
  if (_within > 0.0f)
    how.within = _within;
  return PhGeometryRebuild::stick(from, onto, how);
}

// ── Registration ─────────────────────────────────────────────────────────────

PH_REGISTRATION {
  PhEnum<PhGeometryAxis>("GeometryAxis")
      .module("Geometry")
      .value("X", PhGeometryAxis::X)
      .value("Y", PhGeometryAxis::Y)
      .value("Z", PhGeometryAxis::Z);
  PhEnum<PhGeometryFacing>("GeometryFacing")
      .module("Geometry")
      .value("Keep", PhGeometryFacing::Keep)
      .value("Outward", PhGeometryFacing::Outward)
      .value("Inward", PhGeometryFacing::Inward);
  PhEnum<PhGeometryDeform>("GeometryDeform")
      .module("Geometry")
      .value("Twist", PhGeometryDeform::Twist)
      .value("Bend", PhGeometryDeform::Bend)
      .value("Taper", PhGeometryDeform::Taper);
  PhEnum<PhGeometryLayout>("GeometryLayout")
      .module("Geometry")
      .value("Flat", PhGeometryLayout::Flat)
      .value("Box", PhGeometryLayout::Box)
      .value("Cylinder", PhGeometryLayout::Cylinder)
      .value("Sphere", PhGeometryLayout::Sphere);

  using Subdivide = PhGeometrySubdivideNode;
  PhType<Subdivide>("GeometrySubdivideNode")
      .module("Geometry")
      .constructor<>()
      .base<PhGeometryNode>()
      .typeMeta(PhMeta::Label, "Subdivide")
      .typeMeta(PhMeta::Category, "Geometry")
      .typeMeta(PhMeta::Description,
                "Every face in as many as it has corners, all of four.")
      .property("levels", &Subdivide::levels, &Subdivide::setLevels)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 7)
      .meta(PhMeta::Description,
            "How often: a face of four is 4, 16, 64 and so on.")
      .property("round", &Subdivide::round, &Subdivide::setRound)
      .meta(PhMeta::Description,
            "Draws the surface smooth between its points: a cube comes near a "
            "ball. Off, it keeps its shape and only has more points to move.")
      .property("crease", &Subdivide::crease, &Subdivide::setCrease)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 180)
      .meta(PhMeta::Unit, "deg")
      .meta(PhMeta::EditorVisibleWhen, "round")
      .meta(PhMeta::EditorVisibleEquals, "true")
      .meta(PhMeta::Description,
            "An edge that bends more than this stays one. 180 rounds all of "
            "them.");

  using Smooth = PhGeometrySmoothNode;
  PhType<Smooth>("GeometrySmoothNode")
      .module("Geometry")
      .constructor<>()
      .base<PhGeometryWhereNode>()
      .typeMeta(PhMeta::Label, "Smooth")
      .typeMeta(PhMeta::Category, "Geometry")
      .typeMeta(PhMeta::Description,
                "Points towards the middle of the ones they are joined to, "
                "on faces and on lines. The border of a sheet stays, and so "
                "do the ends of a line.")
      .property("times", &Smooth::times, &Smooth::setTimes)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 200)
      .property("strength", &Smooth::strength, &Smooth::setStrength)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 1)
      .meta(PhMeta::Widget, "slider")
      .meta(PhMeta::Description, "How far each time.")
      .property("keepVolume", &Smooth::keepsVolume, &Smooth::setKeepsVolume)
      .meta(PhMeta::Description,
            "Only what is small goes. Off, all of it shrinks as well.");

  using Normals = PhGeometryNormalsNode;
  PhType<Normals>("GeometryNormalsNode")
      .module("Geometry")
      .constructor<>()
      .base<PhGeometryNode>()
      .typeMeta(PhMeta::Label, "Normals")
      .typeMeta(PhMeta::Category, "Geometry")
      .typeMeta(PhMeta::Description,
                "Shades it anew from its faces: round where they bend a "
                "little, and with an edge where they bend more. Put it after "
                "what changes the shape.")
      .property("crease", &Normals::crease, &Normals::setCrease)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 180)
      .meta(PhMeta::Unit, "deg")
      .meta(PhMeta::Description,
            "An edge that bends more than this is drawn as one. 0 shows every "
            "face flat, 180 none.")
      .property("facing", &Normals::facing, &Normals::setFacing)
      .meta(PhMeta::Description,
            "Keep leaves the faces as they are. Outward turns those that are "
            "inside out, each part of it by itself. Inward is for a room or a "
            "dome that is looked at from within.");

  using Deform = PhGeometryDeformNode;
  PhType<Deform>("GeometryDeformNode")
      .module("Geometry")
      .constructor<>()
      .base<PhGeometryWhereNode>()
      .typeMeta(PhMeta::Label, "Twist, Bend, Taper")
      .typeMeta(PhMeta::Category, "Geometry")
      .typeMeta(PhMeta::Description,
                "Turned along an axis, bent into an arc, or thinner or wider "
                "towards its end. It takes points to bend at: Subdivide first "
                "where there are few.")
      .property("kind", &Deform::kind, &Deform::setKind)
      .property("axis", &Deform::axis, &Deform::setAxis)
      .meta(PhMeta::Description, "Through the origin.")
      .readOnlyProperty("turns", &Deform::turns)
      .meta(PhMeta::EditorVisible, false)
      .meta(PhMeta::Transient)
      .property("angle", &Deform::angle, &Deform::setAngle)
      .meta(PhMeta::Unit, "deg")
      .meta(PhMeta::EditorVisibleWhen, "turns")
      .meta(PhMeta::Description,
            "How far one end is turned against the other. Bent by 360, it "
            "closes to a ring.")
      .property("direction", &Deform::direction, &Deform::setDirection)
      .meta(PhMeta::Unit, "deg")
      .meta(PhMeta::EditorVisibleWhen, "kind")
      .meta(PhMeta::EditorVisibleEquals, "Bend")
      .meta(PhMeta::Description, "Which way it bends, about the axis.")
      .property("endWidth", &Deform::endWidth, &Deform::setEndWidth)
      .meta(PhMeta::Step, 0.05)
      .meta(PhMeta::EditorVisibleWhen, "kind")
      .meta(PhMeta::EditorVisibleEquals, "Taper")
      .meta(PhMeta::Description,
            "How wide its far end is: 0 is a point, and 2 twice as wide.")
      .property("from", &Deform::from, &Deform::setFrom)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 1)
      .meta(PhMeta::Widget, "slider")
      .meta(PhMeta::Description,
            "Where along it that begins: 0 at its low end, 1 at the high one. "
            "What is before stays as it is.")
      .property("to", &Deform::to, &Deform::setTo)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 1)
      .meta(PhMeta::Widget, "slider")
      .meta(PhMeta::Description,
            "Where it ends. What is after goes along, and no further.");

  using Bevel = PhGeometryBevelNode;
  PhType<Bevel>("GeometryBevelNode")
      .module("Geometry")
      .constructor<>()
      .base<PhGeometryWhereNode>()
      .typeMeta(PhMeta::Label, "Bevel")
      .typeMeta(PhMeta::Category, "Geometry")
      .typeMeta(PhMeta::Description,
                "Takes the edges off, straight or rounded, so that they catch "
                "the light.")
      .property("size", &Bevel::size, &Bevel::setSize)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Step, 0.01)
      .meta(PhMeta::Unit, "m")
      .meta(PhMeta::Description,
            "How far from the edge each face ends. Less is taken off where "
            "there is no room for it.")
      .property("steps", &Bevel::steps, &Bevel::setSteps)
      .meta(PhMeta::Min, 1)
      .meta(PhMeta::Max, 16)
      .meta(PhMeta::Description,
            "1 cuts the edges off straight, more round them.")
      .property("over", &Bevel::over, &Bevel::setOver)
      .meta(PhMeta::Min, 1)
      .meta(PhMeta::Max, 179)
      .meta(PhMeta::Unit, "deg")
      .meta(PhMeta::Description, "Edges that bend more than this lose theirs.")
      .property("material", &Bevel::material, &Bevel::setMaterial)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Description,
            "The number of the one that is where the edges were.");

  using Close = PhGeometryCloseHolesNode;
  PhType<Close>("GeometryCloseHolesNode")
      .module("Geometry")
      .constructor<>()
      .base<PhGeometryNode>()
      .typeMeta(PhMeta::Label, "Close Holes")
      .typeMeta(PhMeta::Category, "Geometry")
      .typeMeta(PhMeta::Description, "A face over every hole in it.")
      .property("mostEdges", &Close::mostEdges, &Close::setMostEdges)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Description,
            "Leaves holes with more edges around them than this open: the "
            "edge of a sheet is one, too. 0 closes all.");

  using Decimate = PhGeometryDecimateNode;
  PhType<Decimate>("GeometryDecimateNode")
      .module("Geometry")
      .constructor<>()
      .base<PhGeometryNode>()
      .typeMeta(PhMeta::Label, "Decimate")
      .typeMeta(PhMeta::Category, "Geometry")
      .typeMeta(PhMeta::Description, "Fewer triangles of the same shape.")
      .property("keep", &Decimate::keep, &Decimate::setKeep)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 1)
      .meta(PhMeta::Widget, "slider")
      .meta(PhMeta::Description,
            "The share of its triangles that stays. More do where the shape "
            "would be lost.")
      .property("error", &Decimate::error, &Decimate::setError)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Step, 0.001)
      .meta(PhMeta::Unit, "m")
      .meta(PhMeta::Description,
            "No part of the surface moves further than this, however many "
            "triangles that leaves. 0 is no limit.")
      .property("crease", &Decimate::crease, &Decimate::setCrease)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 180)
      .meta(PhMeta::Unit, "deg")
      .meta(PhMeta::Description,
            "An edge that bends more than this is drawn as one; the rest is "
            "shaded smooth.");

  using Remesh = PhGeometryRemeshNode;
  PhType<Remesh>("GeometryRemeshNode")
      .module("Geometry")
      .constructor<>()
      .base<PhGeometryNode>()
      .typeMeta(PhMeta::Label, "Remesh")
      .typeMeta(PhMeta::Category, "Geometry")
      .typeMeta(PhMeta::Description,
                "Triangles of one size all over, and parts that go through "
                "one another as one. Edges get a little round, and texture "
                "coordinates are lost: Texture Layout gives new ones.")
      .property("cell", &Remesh::cell, &Remesh::setCell)
      .meta(PhMeta::Min, 0.001)
      .meta(PhMeta::Step, 0.01)
      .meta(PhMeta::Unit, "m")
      .meta(PhMeta::Description,
            "How large the triangles are. What is thinner is lost, and half "
            "as large is about eight times the work.")
      .property("grow", &Remesh::grow, &Remesh::setGrow)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Step, 0.01)
      .meta(PhMeta::Unit, "m")
      .meta(PhMeta::Description,
            "How much thicker it gets all over, its edges round. A sheet gets "
            "a thickness.");

  using Mirror = PhGeometryMirrorNode;
  PhType<Mirror>("GeometryMirrorNode")
      .module("Geometry")
      .constructor<>()
      .base<PhGeometryNode>()
      .typeMeta(PhMeta::Label, "Mirror")
      .typeMeta(PhMeta::Category, "Geometry")
      .typeMeta(PhMeta::Description,
                "It and its image in a plane, as one geometry.")
      .property("axis", &Mirror::axis, &Mirror::setAxis)
      .property("at", &Mirror::at, &Mirror::setAt)
      .meta(PhMeta::Step, 0.01)
      .meta(PhMeta::Unit, "m")
      .meta(PhMeta::Description, "Where along the axis the plane is.")
      .property("cut", &Mirror::cut, &Mirror::setCut)
      .meta(PhMeta::Description,
            "Only what is on one side counts, and the halves meet in the "
            "plane. Off, all of it is there twice.")
      .property("below", &Mirror::below, &Mirror::setBelow)
      .meta(PhMeta::EditorVisibleWhen, "cut")
      .meta(PhMeta::Description,
            "Keeps the side before the plane instead of the one behind it.");

  using Cut = PhGeometryCutNode;
  PhType<Cut>("GeometryCutNode")
      .module("Geometry")
      .constructor<>()
      .base<PhGeometryNode>()
      .typeMeta(PhMeta::Label, "Cut")
      .typeMeta(PhMeta::Category, "Geometry")
      .typeMeta(PhMeta::Description,
                "Cuts it off, straight through. The faces that close it have a "
                "value \"inside\" that is 1.")
      .property("direction", &Cut::direction, &Cut::setDirection)
      .meta(PhMeta::Step, 0.1)
      .meta(PhMeta::Description,
            "Which way the cut goes across: 0, 1, 0 cuts it level.")
      .property("from", &Cut::from, &Cut::setFrom)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 1)
      .meta(PhMeta::Widget, "slider")
      .meta(PhMeta::Description,
            "Where along it what stays begins: 0 at its low end, 1 at the "
            "high one.")
      .property("to", &Cut::to, &Cut::setTo)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 1)
      .meta(PhMeta::Widget, "slider")
      .meta(PhMeta::Description, "Where it ends.")
      .property("close", &Cut::closes, &Cut::setCloses)
      .meta(PhMeta::Description,
            "A face where it is cut, as of something solid. Off, one looks "
            "into it.")
      .property("material", &Cut::material, &Cut::setMaterial)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::EditorVisibleWhen, "close")
      .meta(PhMeta::Description, "The number of that face's.");

  using Fracture = PhGeometryFractureNode;
  PhType<Fracture>("GeometryFractureNode")
      .module("Geometry")
      .constructor<>()
      .base<PhGeometryNode>()
      .typeMeta(PhMeta::Label, "Fracture")
      .typeMeta(PhMeta::Category, "Geometry")
      .typeMeta(PhMeta::Description,
                "Breaks it into pieces: around each of the points wired into "
                "\"points\", or without them, around ones all over it. More "
                "points in one place make smaller pieces there. Each face has "
                "the number of its \"piece\", and those within an \"inside\" "
                "that is 1.")
      .property("count", &Fracture::count, &Fracture::setCount)
      .meta(PhMeta::Min, 1)
      .meta(PhMeta::Max, Fracture::MostPieces)
      .meta(PhMeta::Description,
            "How many pieces, about, where no points are wired in.")
      .property("seed", &Fracture::seed, &Fracture::setSeed)
      .meta(PhMeta::Description, "Another number breaks it another way.")
      .property("gap", &Fracture::gap, &Fracture::setGap)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Step, 0.001)
      .meta(PhMeta::Unit, "m")
      .meta(PhMeta::Description, "How wide the cracks between them are.")
      .property("apart", &Fracture::apart, &Fracture::setApart)
      .meta(PhMeta::Step, 0.05)
      .meta(PhMeta::Description,
            "Moves each away from the middle of it all, by that much of how "
            "far it is.")
      .property("material", &Fracture::material, &Fracture::setMaterial)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Description,
            "The number of the one the faces within have.");

  using Pieces = PhGeometryPiecesNode;
  PhType<Pieces>("GeometryPiecesNode")
      .module("Geometry")
      .constructor<>()
      .base<PhGeometryNode>()
      .typeMeta(PhMeta::Label, "Number Pieces")
      .typeMeta(PhMeta::Category, "Geometry")
      .typeMeta(PhMeta::Description,
                "Gives each part of it that hangs together a number, as a "
                "value of its points and faces: random(piece) is then one "
                "for the whole part.")
      .property("column", &Pieces::column, &Pieces::setColumn)
      .meta(PhMeta::Label, "Name")
      .meta(PhMeta::Description, "What the value is called.");

  using Layout = PhGeometryLayoutNode;
  PhType<Layout>("GeometryLayoutNode")
      .module("Geometry")
      .constructor<>()
      .base<PhGeometryNode>()
      .typeMeta(PhMeta::Label, "Texture Layout")
      .typeMeta(PhMeta::Category, "Geometry")
      .typeMeta(PhMeta::Description, "How a picture lies on it.")
      .property("kind", &Layout::kind, &Layout::setKind)
      .meta(PhMeta::Description,
            "Thrown on along the axis, from all six sides, or rolled around "
            "the axis as a label or a globe is.")
      .readOnlyProperty("hasAxis", &Layout::hasAxis)
      .meta(PhMeta::EditorVisible, false)
      .meta(PhMeta::Transient)
      .property("axis", &Layout::axis, &Layout::setAxis)
      .meta(PhMeta::EditorVisibleWhen, "hasAxis")
      .property("fit", &Layout::fits, &Layout::setFits)
      .meta(PhMeta::Description,
            "The picture lies once over all of it. Off, once a metre.")
      .property("repeat", &Layout::repeat, &Layout::setRepeat)
      .meta(PhMeta::Step, 0.1)
      .meta(PhMeta::Description,
            "How many times that, across and down. Below 0 it is mirrored.");

  using Values = PhGeometryCopyValuesNode;
  PhType<Values>("GeometryCopyValuesNode")
      .module("Geometry")
      .constructor<>()
      .base<PhGeometryNode>()
      .typeMeta(PhMeta::Label, "Copy Values")
      .typeMeta(PhMeta::Category, "Geometry")
      .typeMeta(PhMeta::Description,
                "Gives it the values another geometry has at the nearest "
                "place: a colour from a coarse shape to a fine one, or how "
                "hot it is near some points.")
      .property("names", &Values::names, &Values::setNames)
      .meta(PhMeta::Description,
            "Which, with commas between them: \"color, heat\". Empty is all "
            "but normals. \"position\" puts its points onto the other one.")
      .property("part", &Values::part, &Values::setPart)
      .meta(PhMeta::Description, "What gets them.")
      .property("within", &Values::within, &Values::setWithin)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Unit, "m")
      .meta(PhMeta::Description,
            "What is further away than this keeps what it has. 0 is any "
            "distance.");

  using Distance = PhGeometryDistanceNode;
  PhType<Distance>("GeometryDistanceNode")
      .module("Geometry")
      .constructor<>()
      .base<PhGeometryNode>()
      .typeMeta(PhMeta::Label, "Distance")
      .typeMeta(PhMeta::Category, "Geometry")
      .typeMeta(PhMeta::Description,
                "How far each point is from the geometry wired into \"to\", as "
                "a value: \"distance < 0.2\" is what is near it.")
      .property("column", &Distance::column, &Distance::setColumn)
      .meta(PhMeta::Label, "Name")
      .meta(PhMeta::Description, "What the value is called.")
      .property("most", &Distance::most, &Distance::setMost)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Unit, "m")
      .meta(PhMeta::Description,
            "What is further away has this: the less it is, the faster.");

  using Stick = PhGeometryStickNode;
  PhType<Stick>("GeometryStickNode")
      .module("Geometry")
      .constructor<>()
      .base<PhGeometryWhereNode>()
      .typeMeta(PhMeta::Label, "Stick to Surface")
      .typeMeta(PhMeta::Category, "Geometry")
      .typeMeta(PhMeta::Description,
                "Each point goes to the nearest place on the geometry wired "
                "into \"onto\": lines lie on it, a sheet wraps it.")
      .property("above", &Stick::above, &Stick::setAbove)
      .meta(PhMeta::Step, 0.01)
      .meta(PhMeta::Unit, "m")
      .meta(PhMeta::Description, "How far out of the surface.")
      .property("within", &Stick::within, &Stick::setWithin)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Unit, "m")
      .meta(PhMeta::Description,
            "Points further away stay where they are. 0 takes all of them.")
      .property("turn", &Stick::turns, &Stick::setTurns)
      .meta(PhMeta::Description, "The points face as the surface does there.");
}
