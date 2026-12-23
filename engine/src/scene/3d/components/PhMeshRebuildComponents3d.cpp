#include "scene/3d/components/PhMeshRebuildComponents3d.hpp"

#include "core/PhMesh3d.hpp"
#include "core/PhMeshRebuild.hpp"
#include "reflection/PhReflection.hpp"
#include "scene/3d/PhNode3d.hpp"
#include "scene/3d/PhScene3d.hpp"
#include "scene/PhSceneMeta.hpp"

#include <algorithm>
#include <cmath>
#include <format>
#include <utility>

namespace {

PhDiagnostic counted(const PhMesh3d &mesh) {
  return PhDiagnostic::ok(std::format("{} triangles.", mesh.indexCount() / 3));
}
PhDiagnostic noLines() {
  return PhDiagnostic::warning(
      "The mesh is lines, which have no surface to do this to.");
}
bool isLines(const PhMesh3d &mesh) {
  return mesh.topology() == PhMesh3d::Topology::Lines;
}
PhDiagnostic coarser(float used, const PhMesh3d &mesh) {
  return PhDiagnostic::warning(std::format(
      "Made at {:.3f} m, which is as fine as one this large can be: {} "
      "triangles.",
      used, mesh.indexCount() / 3));
}

} // namespace

// ── Cut ──────────────────────────────────────────────────────────────────────

void PhMeshCutComponent3d::setFrom(float share) {
  change(_from, std::clamp(share, 0.0f, 1.0f), "from");
}
void PhMeshCutComponent3d::setTo(float share) {
  change(_to, std::clamp(share, 0.0f, 1.0f), "to");
}
void PhMeshCutComponent3d::setFaceSlot(int slot) {
  change(_faceSlot, std::max(slot, 0), "faceSlot");
}

PhMeshModifierComponent3d::Mesh PhMeshCutComponent3d::modify(const Mesh &mesh) {
  if (isLines(*mesh)) {
    report(noLines());
    return mesh;
  }
  const float length = _direction.length();
  if (!(length > 1e-6f)) {
    report(PhDiagnostic::warning("The direction is 0: it says no way."));
    return mesh;
  }
  const PhVector3f way = _direction / length;
  float low = PhMeshRebuild::kNowhere, high = -low;
  for (const PhMesh3d::Vertex &vertex : mesh->vertices()) {
    const float at = vertex.position.dot(way);
    low = std::min(low, at);
    high = std::max(high, at);
  }
  // At an end there is nothing to cut off.
  PhMeshRebuild::Slab slab{.way = way};
  if (_from > 0.0f)
    slab.from = std::lerp(low, high, _from);
  if (_to < 1.0f)
    slab.to = std::lerp(low, high, _to);
  int left = 0;
  const Mesh made = PhMeshRebuild::cut(mesh, slab, _closes,
                                       static_cast<uint32_t>(_faceSlot), &left);
  if (!made->isValid())
    report(PhDiagnostic::ok("Nothing of it is left."));
  else if (_closes && left > 0)
    report(PhDiagnostic::warning(
        "It could not be closed everywhere: the mesh has holes there. Put a "
        "Close Holes before it."));
  else
    report(counted(*made));
  return made;
}

// ── Close holes ──────────────────────────────────────────────────────────────

void PhMeshCloseHolesComponent3d::setMostEdges(int edges) {
  change(_mostEdges, std::max(edges, 0), "mostEdges");
}

PhMeshModifierComponent3d::Mesh
PhMeshCloseHolesComponent3d::modify(const Mesh &mesh) {
  if (isLines(*mesh)) {
    report(noLines());
    return mesh;
  }
  PhMeshRebuild::Holes holes;
  const Mesh made = PhMeshRebuild::closeHoles(mesh, _mostEdges, &holes);
  report(PhDiagnostic::ok(
      holes.found == 0
          ? std::string("It has no holes.")
          : std::format("{} of {} holes closed.", holes.closed, holes.found)));
  return made;
}

// ── Remesh ───────────────────────────────────────────────────────────────────

void PhMeshRemeshComponent3d::setCell(float metres) {
  change(_cell, std::max(metres, 0.001f), "cell");
}
void PhMeshRemeshComponent3d::setGrow(float metres) {
  change(_grow, std::max(metres, 0.0f), "grow");
}

PhMeshModifierComponent3d::Mesh
PhMeshRemeshComponent3d::modify(const Mesh &mesh) {
  if (isLines(*mesh)) {
    report(noLines());
    return mesh;
  }
  float used = _cell;
  const Mesh made = PhMeshRebuild::remesh(mesh, _cell, _grow, 160, &used);
  if (!made->isValid()) {
    report(PhDiagnostic::warning(
        "There is no inside to it, or it is thinner than a cell. Close Holes "
        "before it, or Grow, gives it one."));
    return mesh;
  }
  report(used > _cell * 1.001f ? coarser(used, *made) : counted(*made));
  return made;
}

// ── Join ─────────────────────────────────────────────────────────────────────

bool PhMeshJoinComponent3d::takes(const PhNode3d &node) {
  const PhNode3d *above = node.parent();
  const auto *join =
      above ? above->getComponent<PhMeshJoinComponent3d>() : nullptr;
  return join && join->isEnabled();
}

bool PhMeshJoinComponent3d::lookAround() {
  std::vector<Under> parts;
  for (size_t i = 0; node() && i < node()->childCount(); ++i) {
    const PhNode3d *child = node()->getChild(i);
    if (!child || !child->isActiveInHierarchy())
      continue;
    if (Mesh mesh = meshNow(*child); mesh && mesh->isValid())
      parts.push_back({std::move(mesh), child->transform().toMatrix()});
  }
  if (parts == _parts)
    return false;
  _parts = std::move(parts);
  return true;
}

PhMeshModifierComponent3d::Mesh
PhMeshJoinComponent3d::modify(const Mesh &mesh) {
  if (_parts.empty()) {
    report(PhDiagnostic::info(
        "Add nodes with a mesh right under this one, to be parts of it."));
    return mesh;
  }
  std::vector<PhMeshRebuild::Part> parts;
  uint32_t slots = 0;
  bool hasLines = false;
  const auto add = [&](const Mesh &one, const PhMatrix4f &place) {
    if (isLines(*one)) {
      hasLines = true;
      return;
    }
    parts.push_back({one, place, _ownSlots ? slots : 0});
    uint32_t most = 0;
    for (const auto &sub : one->subMeshes())
      most = std::max(most, sub.materialSlotIndex);
    slots += most + 1;
  };
  if (mesh)
    add(mesh, PhMatrix4f::Identity());
  for (const Under &part : _parts)
    add(part.mesh, part.place);
  const Mesh made = PhMeshRebuild::join(parts);
  if (hasLines)
    report(PhDiagnostic::warning(
        "Some of the meshes are lines, which are left out."));
  else
    report(PhDiagnostic::ok(std::format("{} meshes, {} triangles.",
                                        parts.size(), made->indexCount() / 3)));
  return made;
}

// ── Formula ──────────────────────────────────────────────────────────────────

namespace {
constexpr std::array kPlace = {"x", "y", "z"};
constexpr std::array kValues = {"a", "b", "c", "d"};
} // namespace

PhFormulaSurfaceComponent3d::PhFormulaSurfaceComponent3d()
    : _formula("a - sqrt(x**2 + y**2 + z**2)") {
  read();
}

void PhFormulaSurfaceComponent3d::read() {
  _expression = PhExpression(_formula);
  _why = _expression.error();
  if (!_why.empty())
    return;
  if (!_expression.references().empty()) {
    _why = "A formula of a surface reads no other objects. Link a, b, c or d "
           "to them, and use that.";
    return;
  }
  for (const std::string &name : _expression.names())
    if (std::ranges::find(kPlace, name) == kPlace.end() &&
        std::ranges::find(kValues, name) == kValues.end() && name != "time") {
      _why = std::format("There is no {} here: x, y, z, time, a, b, c and d "
                         "there are.",
                         name);
      return;
    }
  if (!_expression.numbersNeeded(&_why))
    return;
  _why.clear();
}

void PhFormulaSurfaceComponent3d::setFormula(const std::string &formula) {
  if (_formula == formula)
    return;
  change(_formula, formula, "formula");
  read();
}
void PhFormulaSurfaceComponent3d::setSize(const PhVector3f &metres) {
  change(_size,
         PhVector3f(std::max(metres.x(), 0.001f), std::max(metres.y(), 0.001f),
                    std::max(metres.z(), 0.001f)),
         "size");
}
void PhFormulaSurfaceComponent3d::setCell(float metres) {
  change(_cell, std::max(metres, 0.001f), "cell");
}
void PhFormulaSurfaceComponent3d::setValue(size_t which, float value,
                                           const char *property) {
  change(_values[which], value, property);
}

bool PhFormulaSurfaceComponent3d::usesTime() const {
  const auto &names = _expression.names();
  return _why.empty() && std::ranges::find(names, "time") != names.end();
}
bool PhFormulaSurfaceComponent3d::hasLiveContent() const { return usesTime(); }

bool PhFormulaSurfaceComponent3d::lookAround() {
  const PhScene *scene = node() ? node()->scene() : nullptr;
  const double time = scene && usesTime() ? scene->contentTime() : 0.0;
  return std::exchange(_time, time) != time;
}

PhMeshModifierComponent3d::Mesh
PhFormulaSurfaceComponent3d::modify(const Mesh &) {
  if (!_why.empty()) {
    report(PhDiagnostic::error(_why));
    return nullptr;
  }
  const auto &names = _expression.names();
  std::vector<double> given(names.size());
  std::vector<double> room(_expression.numbersNeeded().value_or(0));
  std::array<double *, 3> place{};
  for (size_t i = 0; i < names.size(); ++i) {
    if (names[i] == "time")
      given[i] = _time;
    for (size_t k = 0; k < kPlace.size(); ++k)
      if (names[i] == kPlace[k])
        place[k] = &given[i];
    for (size_t k = 0; k < kValues.size(); ++k)
      if (names[i] == kValues[k])
        given[i] = _values[k];
  }
  float used = _cell;
  const Mesh made = PhMeshRebuild::surfaceOf(
      [&](const PhVector3f &at) {
        for (int k = 0; k < 3; ++k)
          if (place[static_cast<size_t>(k)])
            *place[static_cast<size_t>(k)] = at[k];
        return _expression.evaluateNumbers(given.data(), room.data());
      },
      _size, _cell, 96, &used);
  if (!made->isValid())
    report(PhDiagnostic::warning(
        "The formula is nowhere above 0 in the box, or only in places smaller "
        "than a cell."));
  else
    report(used > _cell * 1.001f ? coarser(used, *made) : counted(*made));
  return made;
}

// ── Layout ───────────────────────────────────────────────────────────────────

void PhMeshLayoutComponent3d::setKind(PhMeshLayoutKind kind) {
  if (_kind == kind)
    return;
  change(_kind, kind, "kind");
  notifyPropertyChanged("hasAxis");
}

PhMeshModifierComponent3d::Mesh
PhMeshLayoutComponent3d::modify(const Mesh &mesh) {
  if (isLines(*mesh)) {
    report(noLines());
    return mesh;
  }
  report(PhDiagnostic::ok("Done."));
  return PhMeshRebuild::layOut(mesh, static_cast<PhMeshRebuild::Layout>(_kind),
                               static_cast<int>(_axis), _fits, _repeat);
}

PH_REGISTRATION {
  using Cut = PhMeshCutComponent3d;
  PhType<Cut>("MeshCutComponent3d")
      .module("Scene3d")
      .constructor<>()
      .base<PhMeshModifierComponent3d>()
      .typeMeta(PhMeta::PresetCategory, "Geometry")
      .typeMeta(PhMeta::RequiresComponents, "MeshComponent3d")
      .typeMeta(PhMeta::Label, "Cut")
      .property("direction", &Cut::direction, &Cut::setDirection)
      .meta(PhMeta::Step, 0.1)
      .meta(PhMeta::Description,
            "Which way the cut goes across, in the node's own directions: 0, "
            "1, 0 cuts it level.")
      .property("from", &Cut::from, &Cut::setFrom)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 1)
      .meta(PhMeta::Widget, "slider")
      .meta(PhMeta::Description,
            "Where along the mesh what stays begins: 0 at its low end, 1 at "
            "the high one.")
      .property("to", &Cut::to, &Cut::setTo)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 1)
      .meta(PhMeta::Widget, "slider")
      .meta(PhMeta::Description,
            "Where it ends. Moved from 0 to 1, the mesh comes up.")
      .property("close", &Cut::closes, &Cut::setCloses)
      .meta(PhMeta::Description,
            "A face where it is cut, as of something solid. Off, one looks "
            "into it.")
      .property("faceSlot", &Cut::faceSlot, &Cut::setFaceSlot)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::EditorVisibleWhen, "close")
      .meta(PhMeta::EditorVisibleEquals, "true")
      .meta(PhMeta::Description,
            "Which of the renderer's materials that face has, from 0.");

  using Close = PhMeshCloseHolesComponent3d;
  PhType<Close>("MeshCloseHolesComponent3d")
      .module("Scene3d")
      .constructor<>()
      .base<PhMeshModifierComponent3d>()
      .typeMeta(PhMeta::PresetCategory, "Geometry")
      .typeMeta(PhMeta::RequiresComponents, "MeshComponent3d")
      .typeMeta(PhMeta::Label, "Close Holes")
      .property("mostEdges", &Close::mostEdges, &Close::setMostEdges)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Description,
            "Leaves holes with more edges around them than this open: the edge "
            "of a sheet is one, too. 0 closes all.");

  using Remesh = PhMeshRemeshComponent3d;
  PhType<Remesh>("MeshRemeshComponent3d")
      .module("Scene3d")
      .constructor<>()
      .base<PhMeshModifierComponent3d>()
      .typeMeta(PhMeta::PresetCategory, "Geometry")
      .typeMeta(PhMeta::RequiresComponents, "MeshComponent3d")
      .typeMeta(PhMeta::Label, "Remesh")
      .typeMeta(PhMeta::Description,
                "Triangles of one size all over, for Displace, Twist and the "
                "like to work on, and parts that go through one another as "
                "one. Edges get a little round, and texture coordinates are "
                "lost: Texture Layout gives new ones.")
      .property("cell", &Remesh::cell, &Remesh::setCell)
      .meta(PhMeta::Min, 0.001)
      .meta(PhMeta::Step, 0.01)
      .meta(PhMeta::Unit, "m")
      .meta(PhMeta::Description,
            "How large the triangles are. What is thinner is lost, and half as "
            "large is about eight times the work.")
      .property("grow", &Remesh::grow, &Remesh::setGrow)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Step, 0.01)
      .meta(PhMeta::Unit, "m")
      .meta(PhMeta::Description,
            "How much thicker it gets all over, its edges round. A sheet gets "
            "a thickness.");

  using Join = PhMeshJoinComponent3d;
  PhType<Join>("MeshJoinComponent3d")
      .module("Scene3d")
      .constructor<>()
      .base<PhMeshModifierComponent3d>()
      .typeMeta(PhMeta::PresetCategory, "Geometry")
      .typeMeta(PhMeta::CompanionComponents, "MeshComponent3d")
      .typeMeta(PhMeta::Unique)
      .typeMeta(PhMeta::Label, "Join")
      .typeMeta(PhMeta::Description,
                "The meshes of the nodes right under this one become one with "
                "this one's, for what comes after it to work on them all. They "
                "are drawn with this node's materials.")
      .property("ownSlots", &Join::ownSlots, &Join::setOwnSlots)
      .meta(PhMeta::Description,
            "Each mesh has materials of its own, in the order of the nodes. "
            "Off, the first material of each is this node's first.");

  using Formula = PhFormulaSurfaceComponent3d;
  PhType<Formula>("FormulaSurfaceComponent3d")
      .module("Scene3d")
      .constructor<>()
      .base<PhMeshModifierComponent3d>()
      .typeMeta(PhMeta::NodePreset, "Formula Surface")
      .typeMeta(PhMeta::PresetCategory, "Geometry")
      .typeMeta(PhMeta::CompanionComponents, "MeshComponent3d")
      .typeMeta(PhMeta::Unique)
      .typeMeta(PhMeta::Label, "Formula Surface")
      .property("formula", &Formula::formula, &Formula::setFormula)
      .meta(PhMeta::Description,
            "Solid where it is above 0, with x, y and z in metres, time in "
            "seconds, and a, b, c and d. A ball: a - sqrt(x**2 + y**2 + z**2). "
            "A gyroid: sin(x*a)*cos(y*a) + sin(y*a)*cos(z*a) + "
            "sin(z*a)*cos(x*a).")
      .property("size", &Formula::size, &Formula::setSize)
      .meta(PhMeta::Min, 0.001)
      .meta(PhMeta::Step, 0.1)
      .meta(PhMeta::Unit, "m")
      .meta(PhMeta::Description,
            "The box it is looked for in, about the node. It is closed at its "
            "sides.")
      .property("cell", &Formula::cell, &Formula::setCell)
      .meta(PhMeta::Min, 0.001)
      .meta(PhMeta::Step, 0.01)
      .meta(PhMeta::Unit, "m")
      .meta(PhMeta::Description,
            "How finely it is drawn. Half as large is about eight times the "
            "work, in every frame when the formula uses time.")
      .property("a", &Formula::a, &Formula::setA)
      .meta(PhMeta::Step, 0.05)
      .meta(PhMeta::Description,
            "A number for the formula, to be keyed, linked or turned.")
      .property("b", &Formula::b, &Formula::setB)
      .meta(PhMeta::Step, 0.05)
      .meta(PhMeta::Description, "Another.")
      .property("c", &Formula::c, &Formula::setC)
      .meta(PhMeta::Step, 0.05)
      .meta(PhMeta::Description, "Another.")
      .property("d", &Formula::d, &Formula::setD)
      .meta(PhMeta::Step, 0.05)
      .meta(PhMeta::Description, "Another.");

  PhEnum<PhMeshLayoutKind>("MeshLayoutKind")
      .module("Scene3d")
      .value("Flat", PhMeshLayoutKind::Flat)
      .value("Box", PhMeshLayoutKind::Box)
      .value("Cylinder", PhMeshLayoutKind::Cylinder)
      .value("Sphere", PhMeshLayoutKind::Sphere);
  using Layout = PhMeshLayoutComponent3d;
  PhType<Layout>("MeshLayoutComponent3d")
      .module("Scene3d")
      .constructor<>()
      .base<PhMeshModifierComponent3d>()
      .typeMeta(PhMeta::PresetCategory, "Geometry")
      .typeMeta(PhMeta::RequiresComponents, "MeshComponent3d")
      .typeMeta(PhMeta::Label, "Texture Layout")
      .property("kind", &Layout::kind, &Layout::setKind)
      .meta(PhMeta::Description,
            "How a picture lies on the mesh: thrown on along the axis, from "
            "all six sides, or rolled around the axis as a label or a globe "
            "is.")
      .readOnlyProperty("hasAxis", &Layout::hasAxis)
      .meta(PhMeta::EditorVisible, false)
      .meta(PhMeta::Transient)
      .property("axis", &Layout::axis, &Layout::setAxis)
      .meta(PhMeta::EditorVisibleWhen, "hasAxis")
      .meta(PhMeta::EditorVisibleEquals, "true")
      .meta(PhMeta::Description, "In the node's own directions.")
      .property("fit", &Layout::fits, &Layout::setFits)
      .meta(PhMeta::Description,
            "The picture lies once over the whole mesh. Off, once a metre.")
      .property("repeat", &Layout::repeat, &Layout::setRepeat)
      .meta(PhMeta::Step, 0.1)
      .meta(PhMeta::Description,
            "How many times that, across and down. Below 0 it is mirrored.");
}
