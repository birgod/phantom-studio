#include "scene/3d/components/PhMeshRebuildComponents3d.hpp"

#include "core/PhMesh3d.hpp"
#include "core/PhMeshBoolean.hpp"
#include "core/PhMeshRebuild.hpp"
#include "os/PhThread.hpp"
#include "reflection/PhReflection.hpp"
#include "resource/3d/PhMesh3dResource.hpp"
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
PhDiagnostic noParts() {
  return PhDiagnostic::info(
      "Add nodes with a mesh right under this one, to be parts of it.");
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

// ── Fracture ─────────────────────────────────────────────────────────────────

void PhMeshFractureComponent3d::setCount(int count) {
  change(_count, std::clamp(count, 1, MostPieces), "count");
}
void PhMeshFractureComponent3d::setGap(float metres) {
  change(_gap, std::max(metres, 0.0f), "gap");
}
void PhMeshFractureComponent3d::setFaceSlot(int slot) {
  change(_faceSlot, std::max(slot, 0), "faceSlot");
}

PhMeshModifierComponent3d::Mesh
PhMeshFractureComponent3d::modify(const Mesh &mesh) {
  _pieces.clear();
  _apart.reset();
  if (isLines(*mesh)) {
    report(noLines());
    return mesh;
  }
  PhMeshRebuild::Break how{
      .gap = _gap,
      .slot = static_cast<uint32_t>(_faceSlot),
      .threads = static_cast<int>(PhThread::backgroundComputeThreads())};
  const auto seeds =
      PhMeshRebuild::scatter(mesh, _count, static_cast<uint32_t>(_seed));
  _pieces = PhMeshRebuild::fracture(mesh, seeds, how);
  if (_pieces.empty()) {
    report(
        PhDiagnostic::warning("Nothing of it is left: the gap is too wide."));
    return std::make_shared<PhMesh3d>();
  }
  // By slot, not by piece: each lot is drawn by itself.
  std::vector<PhMeshRebuild::Part> parts;
  for (const Mesh &piece : _pieces)
    parts.push_back({piece, PhMatrix4f::Identity()});
  const Mesh made = PhMeshRebuild::bySlot(PhMeshRebuild::join(parts));
  if (how.left > 0)
    report(PhDiagnostic::warning(std::format(
        "{} pieces. Some are open: the mesh has holes there. Put a Close Holes "
        "before it.",
        _pieces.size())));
  else
    report(PhDiagnostic::ok(std::format(
        "{} pieces, {} triangles.", _pieces.size(), made->indexCount() / 3)));
  return made;
}

std::shared_ptr<const PhMeshModifierComponent3d::Pieces>
PhMeshFractureComponent3d::pieces() {
  if (_apart || _pieces.empty())
    return _apart;
  auto apart = std::make_shared<Pieces>();
  for (const Mesh &piece : _pieces) {
    const PhAABB &box = piece->localBounds();
    const PhVector3f middle = (box.min + box.max) * 0.5f;
    std::vector<PhMesh3d::Vertex> vertices(piece->vertices().begin(),
                                           piece->vertices().end());
    for (PhMesh3d::Vertex &vertex : vertices)
      vertex.position = vertex.position - middle;
    auto own = std::make_shared<PhMesh3d>(*piece);
    own->setVertexData(
        PhByteArray(reinterpret_cast<const uint8_t *>(vertices.data()),
                    vertices.size() * sizeof(vertices[0])),
        static_cast<uint32_t>(vertices.size()));
    apart->shapeOf.push_back(static_cast<uint32_t>(apart->shapes.size()));
    apart->shapes.push_back(std::make_shared<PhMesh3dResource>(std::move(own)));
    apart->places.push_back(middle);
  }
  _apart = std::move(apart);
  return _apart;
}

void PhMeshFractureComponent3d::onUnload() {
  _pieces.clear();
  _apart.reset();
  PhMeshModifierComponent3d::onUnload();
}

// ── Extrude Faces ────────────────────────────────────────────────────────────

void PhMeshExtrudeComponent3d::setWithin(float degrees) {
  change(_within, std::clamp(degrees, 0.0f, 180.0f), "within");
}
void PhMeshExtrudeComponent3d::setInset(float share) {
  change(_inset, std::clamp(share, 0.0f, 1.0f), "inset");
}
void PhMeshExtrudeComponent3d::setShare(float share) {
  change(_share, std::clamp(share, 0.0f, 1.0f), "share");
}
void PhMeshExtrudeComponent3d::setSpread(float share) {
  change(_spread, std::clamp(share, 0.0f, 1.0f), "spread");
}
void PhMeshExtrudeComponent3d::setSideSlot(int slot) {
  change(_sideSlot, std::max(slot, 0), "sideSlot");
}

PhMeshModifierComponent3d::Mesh
PhMeshExtrudeComponent3d::modify(const Mesh &mesh) {
  if (isLines(*mesh)) {
    report(noLines());
    return mesh;
  }
  PhMeshRebuild::Push push{.distance = _distance,
                           .inset = _inset,
                           .within =
                               _faces == PhMeshFaces::Flat ? _within : -1.0f,
                           .share = _share,
                           .spread = _spread,
                           .seed = static_cast<uint32_t>(_seed),
                           .slot = static_cast<uint32_t>(_sideSlot)};
  if (weights())
    push.much = *weights();
  int count = 0;
  Mesh made = PhMeshRebuild::extrude(mesh, push, &count);
  report(PhDiagnostic::ok(
      std::format("{} faces, {} triangles.", count, made->indexCount() / 3)));
  return made;
}

// ── Bevel ────────────────────────────────────────────────────────────────────

void PhMeshBevelComponent3d::setWidth(float metres) {
  change(_width, std::max(metres, 0.0f), "width");
}
void PhMeshBevelComponent3d::setSteps(int steps) {
  change(_steps, std::clamp(steps, 1, 16), "steps");
}
void PhMeshBevelComponent3d::setOver(float degrees) {
  change(_over, std::clamp(degrees, 1.0f, 179.0f), "over");
}
void PhMeshBevelComponent3d::setEdgeSlot(int slot) {
  change(_edgeSlot, std::max(slot, 0), "edgeSlot");
}

PhMeshModifierComponent3d::Mesh
PhMeshBevelComponent3d::modify(const Mesh &mesh) {
  if (isLines(*mesh)) {
    report(noLines());
    return mesh;
  }
  PhMeshRebuild::Bevel how{.width = _width,
                           .steps = _steps,
                           .over = _over,
                           .slot = static_cast<uint32_t>(_edgeSlot)};
  if (weights())
    how.much = *weights();
  int count = 0;
  Mesh made = PhMeshRebuild::bevel(mesh, how, &count);
  report(PhDiagnostic::ok(
      std::format("{} edges, {} triangles.", count, made->indexCount() / 3)));
  return made;
}

// ── Mirror ───────────────────────────────────────────────────────────────────

PhMeshModifierComponent3d::Mesh
PhMeshMirrorComponent3d::modify(const Mesh &mesh) {
  if (isLines(*mesh)) {
    report(noLines());
    return mesh;
  }
  Mesh made =
      PhMeshRebuild::mirror(mesh, static_cast<int>(_axis), _at, _cut, _below);
  report(made->isValid()
             ? counted(*made)
             : PhDiagnostic::warning("None of it is on that side of the "
                                     "plane."));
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

// ── Of several ───────────────────────────────────────────────────────────────

bool PhMeshPartsComponent3d::takes(const PhNode3d &node) {
  const PhNode3d *above = node.parent();
  // Asked of every mesh in every draw, and few are under one.
  if (!above || !above->getComponent<PhMeshPartsComponent3d>())
    return false;
  return std::ranges::any_of(above->getComponents<PhMeshPartsComponent3d>(),
                             [](const auto *each) {
                               return each->isEnabled() && !each->leavesParts();
                             });
}

bool PhMeshPartsComponent3d::lookAround() {
  std::vector<Part> parts;
  for (size_t i = 0; node() && i < node()->childCount(); ++i) {
    const PhNode3d *child = node()->getChild(i);
    if (!child || !child->isActiveInHierarchy())
      continue;
    if (Mesh mesh = meshNow(*child); mesh && mesh->isValid())
      parts.push_back(
          {std::move(mesh), child->transform().toMatrix(), child->name()});
  }
  if (parts == _parts)
    return false;
  _parts = std::move(parts);
  return true;
}

std::vector<uint32_t>
PhMeshPartsComponent3d::slotsOf(const std::vector<Part> &parts) const {
  std::vector<uint32_t> added(parts.size(), 0);
  uint32_t slots = 0;
  for (size_t i = 0; _ownSlots && i < parts.size(); ++i) {
    added[i] = slots;
    uint32_t most = 0;
    for (const auto &sub : parts[i].mesh->subMeshes())
      most = std::max(most, sub.materialSlotIndex);
    slots += most + 1;
  }
  return added;
}

// ── Join ─────────────────────────────────────────────────────────────────────

PhMeshModifierComponent3d::Mesh
PhMeshJoinComponent3d::modify(const Mesh &mesh) {
  if (partsUnder().empty()) {
    report(noParts());
    return mesh;
  }
  std::vector<Part> all = partsUnder();
  if (mesh)
    all.insert(all.begin(), {mesh, PhMatrix4f::Identity(), {}});
  const size_t lines =
      std::erase_if(all, [](const Part &part) { return isLines(*part.mesh); });
  const std::vector<uint32_t> slots = slotsOf(all);
  std::vector<PhMeshRebuild::Part> parts;
  for (size_t i = 0; i < all.size(); ++i)
    parts.push_back({all[i].mesh, all[i].place, slots[i]});
  const Mesh made = PhMeshRebuild::join(parts);
  if (lines > 0)
    report(PhDiagnostic::warning(
        "Some of the meshes are lines, which are left out."));
  else
    report(PhDiagnostic::ok(std::format("{} meshes, {} triangles.",
                                        parts.size(), made->indexCount() / 3)));
  return made;
}

// ── Boolean ──────────────────────────────────────────────────────────────────

// Kept while the mesh is the same: one that only moves is not made again.
struct PhMeshBooleanComponent3d::Ready {
  Mesh mesh;
  PhMeshBoolean::Solid solid;
};

PhMeshBooleanComponent3d::PhMeshBooleanComponent3d() = default;
PhMeshBooleanComponent3d::~PhMeshBooleanComponent3d() = default;

void PhMeshBooleanComponent3d::onUnload() {
  _ready.clear();
  PhMeshPartsComponent3d::onUnload();
}

PhMeshModifierComponent3d::Mesh
PhMeshBooleanComponent3d::modify(const Mesh &mesh) {
  if (partsUnder().empty()) {
    _ready.clear();
    report(noParts());
    return mesh;
  }
  std::vector<Part> all = partsUnder();
  if (mesh)
    all.insert(all.begin(), {mesh, PhMatrix4f::Identity(), node()->name()});
  std::vector<Ready> ready;
  ready.reserve(all.size());
  for (const Part &part : all) {
    // Each has a solid of its own, two of the same mesh as well: the materials
    // are told apart by it.
    const auto held = std::ranges::find(_ready, part.mesh, &Ready::mesh);
    if (held != _ready.end()) {
      ready.push_back(std::move(*held));
      _ready.erase(held);
    } else {
      ready.push_back({part.mesh, PhMeshBoolean::Solid(part.mesh)});
    }
  }
  _ready = std::move(ready);

  const std::vector<uint32_t> slots = slotsOf(all);
  std::vector<PhMeshBoolean::Operand> operands;
  std::string open;
  int holes = 0;
  for (size_t i = 0; i < all.size(); ++i) {
    const PhMeshBoolean::Solid &solid = _ready[i].solid;
    operands.push_back({&solid, all[i].place, slots[i]});
    holes += solid.holes();
    if (!solid.isSolid())
      open += (open.empty() ? "" : ", ") + all[i].name;
  }
  // Without the one the others are taken out of there is nothing to do.
  const bool stays = mesh && !_ready.front().solid.isSolid();
  const Mesh made =
      stays ? mesh
            : PhMeshBoolean::combine(
                  operands, static_cast<PhMeshBoolean::Operation>(_operation));
  if (!open.empty())
    report(PhDiagnostic::warning(std::format(
        "There is no inside to {}, or its triangles do not agree on it, so {}. "
        "A Remesh there gives it one.",
        open, stays ? "nothing is done" : "it is left out")));
  else if (!made->isValid())
    report(PhDiagnostic::ok("Nothing of it is left."));
  else if (holes > 0)
    report(PhDiagnostic::ok(
        std::format("{} meshes, {} triangles. {} holes were closed for it.",
                    all.size(), made->indexCount() / 3, holes)));
  else
    report(PhDiagnostic::ok(std::format("{} meshes, {} triangles.", all.size(),
                                        made->indexCount() / 3)));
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

  using Fracture = PhMeshFractureComponent3d;
  PhType<Fracture>("MeshFractureComponent3d")
      .module("Scene3d")
      .constructor<>()
      .base<PhMeshModifierComponent3d>()
      .typeMeta(PhMeta::PresetCategory, "Geometry")
      .typeMeta(PhMeta::RequiresComponents, "MeshComponent3d")
      .typeMeta(PhMeta::Label, "Fracture")
      .typeMeta(PhMeta::Description,
                "Breaks the mesh into pieces. To move them, add Mesh Copies "
                "with the layout Pieces and switch the renderer off; with Copy "
                "Bodies and a Rigid Body they fall apart.")
      .property("count", &Fracture::count, &Fracture::setCount)
      .meta(PhMeta::Min, 1)
      .meta(PhMeta::Max, Fracture::MostPieces)
      .meta(PhMeta::Description,
            "How many pieces, about: one that would be in two parts is two.")
      .property("seed", &Fracture::seed, &Fracture::setSeed)
      .meta(PhMeta::Description, "Another number breaks it another way.")
      .property("gap", &Fracture::gap, &Fracture::setGap)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Step, 0.001)
      .meta(PhMeta::Unit, "m")
      .meta(PhMeta::Description, "How wide the cracks between them are.")
      .property("faceSlot", &Fracture::faceSlot, &Fracture::setFaceSlot)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Description,
            "Which of the renderer's materials the faces inside have, from 0.");

  PhEnum<PhMeshFaces>("MeshFaces")
      .module("Scene3d")
      .value("Triangles", PhMeshFaces::Triangles)
      .value("Flat", PhMeshFaces::Flat);

  using Extrude = PhMeshExtrudeComponent3d;
  PhType<Extrude>("MeshExtrudeComponent3d")
      .module("Scene3d")
      .constructor<>()
      .base<PhMeshModifierComponent3d>()
      .typeMeta(PhMeta::PresetCategory, "Geometry")
      .typeMeta(PhMeta::RequiresComponents, "MeshComponent3d")
      .typeMeta(PhMeta::Label, "Extrude Faces")
      .typeMeta(PhMeta::Description,
                "Pushes the faces of the mesh out, on sides of their own. Put "
                "a Mesh Weight before it for some to go further than others.")
      .property("faces", &Extrude::faces, &Extrude::setFaces)
      .meta(PhMeta::Description,
            "Triangles: each by itself. Flat: those that are in one plane, or "
            "nearly, as one.")
      .property("within", &Extrude::within, &Extrude::setWithin)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 180)
      .meta(PhMeta::Unit, "deg")
      .meta(PhMeta::EditorVisibleWhen, "faces")
      .meta(PhMeta::EditorVisibleEquals, "Flat")
      .meta(PhMeta::Description,
            "Triangles that bend less than this against one another go as one.")
      .property("distance", &Extrude::distance, &Extrude::setDistance)
      .meta(PhMeta::Step, 0.01)
      .meta(PhMeta::Unit, "m")
      .meta(PhMeta::Description, "How far out they go; below 0, into it.")
      .property("inset", &Extrude::inset, &Extrude::setInset)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 1)
      .meta(PhMeta::Widget, "slider")
      .meta(PhMeta::Description,
            "How much smaller they get: 1 brings each to a point.")
      .property("share", &Extrude::share, &Extrude::setShare)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 1)
      .meta(PhMeta::Widget, "slider")
      .meta(PhMeta::Description, "How many of them go at all.")
      .property("spread", &Extrude::spread, &Extrude::setSpread)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 1)
      .meta(PhMeta::Widget, "slider")
      .meta(PhMeta::Description,
            "0 pushes all of them as far, 1 each by a random part of it.")
      .property("seed", &Extrude::seed, &Extrude::setSeed)
      .meta(PhMeta::Description, "Another number chooses others.")
      .property("sideSlot", &Extrude::sideSlot, &Extrude::setSideSlot)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Description,
            "Which of the renderer's materials the sides have, from 0.");

  using Bevel = PhMeshBevelComponent3d;
  PhType<Bevel>("MeshBevelComponent3d")
      .module("Scene3d")
      .constructor<>()
      .base<PhMeshModifierComponent3d>()
      .typeMeta(PhMeta::PresetCategory, "Geometry")
      .typeMeta(PhMeta::RequiresComponents, "MeshComponent3d")
      .typeMeta(PhMeta::Label, "Bevel")
      .typeMeta(PhMeta::Description,
                "Takes the edges off the mesh, straight or rounded, so that "
                "they catch the light. Put a Mesh Weight before it for some "
                "to lose more than others.")
      .property("width", &Bevel::width, &Bevel::setWidth)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Step, 0.01)
      .meta(PhMeta::Unit, "m")
      .meta(PhMeta::Description,
            "How far from the edge each face ends. Less is taken off where "
            "there is no room for it.")
      .property("steps", &Bevel::steps, &Bevel::setSteps)
      .meta(PhMeta::Min, 1)
      .meta(PhMeta::Max, 16)
      .meta(PhMeta::Description, "1 cuts the edges off straight, more round "
                                 "them.")
      .property("over", &Bevel::over, &Bevel::setOver)
      .meta(PhMeta::Min, 1)
      .meta(PhMeta::Max, 179)
      .meta(PhMeta::Unit, "deg")
      .meta(PhMeta::Description, "Edges that bend more than this lose theirs.")
      .property("edgeSlot", &Bevel::edgeSlot, &Bevel::setEdgeSlot)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Description,
            "Which of the renderer's materials is where the edges were, from "
            "0.");

  using Mirror = PhMeshMirrorComponent3d;
  PhType<Mirror>("MeshMirrorComponent3d")
      .module("Scene3d")
      .constructor<>()
      .base<PhMeshModifierComponent3d>()
      .typeMeta(PhMeta::PresetCategory, "Geometry")
      .typeMeta(PhMeta::RequiresComponents, "MeshComponent3d")
      .typeMeta(PhMeta::Label, "Mirror")
      .typeMeta(PhMeta::Description,
                "Adds the image of the mesh in a plane, as one mesh with it.")
      .property("axis", &Mirror::axis, &Mirror::setAxis)
      .meta(PhMeta::Description,
            "Which way it is mirrored, in the node's own directions.")
      .property("at", &Mirror::at, &Mirror::setAt)
      .meta(PhMeta::Step, 0.01)
      .meta(PhMeta::Unit, "m")
      .meta(PhMeta::Description, "Where along that the plane is.")
      .property("cut", &Mirror::cut, &Mirror::setCut)
      .meta(PhMeta::Description,
            "Only what is on one side counts, and the halves meet in the "
            "plane. Off, all of it is there twice.")
      .property("below", &Mirror::below, &Mirror::setBelow)
      .meta(PhMeta::EditorVisibleWhen, "cut")
      .meta(PhMeta::EditorVisibleEquals, "true")
      .meta(PhMeta::Description,
            "Keeps the side before the plane instead of the one behind it.");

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

  PhEnum<PhMeshBooleanOperation>("MeshBooleanOperation")
      .module("Scene3d")
      .value("Union", PhMeshBooleanOperation::Union)
      .value("Subtract", PhMeshBooleanOperation::Subtract)
      .value("Intersect", PhMeshBooleanOperation::Intersect);
  using Boolean = PhMeshBooleanComponent3d;
  PhType<Boolean>("MeshBooleanComponent3d")
      .module("Scene3d")
      .constructor<>()
      .base<PhMeshModifierComponent3d>()
      .typeMeta(PhMeta::PresetCategory, "Geometry")
      .typeMeta(PhMeta::CompanionComponents, "MeshComponent3d")
      .typeMeta(PhMeta::Unique)
      .typeMeta(PhMeta::Label, "Boolean")
      .typeMeta(PhMeta::Description,
                "Cuts the meshes of the nodes right under this one out of this "
                "one's, puts them together or leaves what they have in common, "
                "as the solids they are. Move those nodes, and the hole moves. "
                "A node under it may have a Boolean of its own.")
      .property("operation", &Boolean::operation, &Boolean::setOperation)
      .meta(PhMeta::Description,
            "Subtract takes them out of this node's mesh, or out of the first "
            "of them when it has none. Union is what is in any of them, "
            "Intersect what is in all.")
      .property("ownSlots", &Boolean::ownSlots, &Boolean::setOwnSlots)
      .meta(PhMeta::Description,
            "Each mesh has materials of its own, in the order of the nodes, so "
            "that a cut may look different inside. Off, the first material of "
            "each is this node's first.")
      .property("showParts", &Boolean::showsParts, &Boolean::setShowsParts)
      .meta(PhMeta::Description,
            "Draws the meshes under it as well, to see where they are. Give "
            "them a see-through material.");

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
