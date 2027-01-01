#include "scene/3d/PhDrawList3d.hpp"

#include "core/PhHash.hpp"
#include "core/PhObjectChanges.hpp"
#include "core/PhRef.hpp"
#include "core/PhViewOccluders.hpp"
#include "math/PhBoxTree.hpp"
#include "math/PhMatrix.hpp"
#include "math/PhViewSides.hpp"
#include "render/PhMeshDepth.hpp"
#include "resource/3d/PhLitMaterial3dResource.hpp"
#include "resource/3d/PhMaterial3dResource.hpp"
#include "resource/3d/PhMesh3dResource.hpp"
#include "resource/3d/PhPbrMaterial3dResource.hpp"
#include "resource/3d/PhSurfaceMaterial3dResource.hpp"
#include "resource/3d/PhUnlitMaterial3dResource.hpp"
#include "scene/3d/PhComponent3d.hpp"
#include "scene/3d/PhNode3d.hpp"
#include "scene/3d/PhScene3d.hpp"
#include "scene/3d/components/PhMeshComponent3d.hpp"
#include "scene/3d/components/PhMeshRendererComponent3d.hpp"
#include "scene/3d/components/PhVisibleRangeComponent3d.hpp"
#include "scene/PhSerialPlaces.hpp"
#include "scene/PhTreeChanges.hpp"

#include <algorithm>
#include <cmath>
#include <functional>
#include <limits>
#include <memory>
#include <mutex>
#include <numeric>
#include <optional>
#include <typeinfo>
#include <unordered_map>
#include <utility>

namespace {

constexpr uint32_t kNone = ~0u;

// What draws a mesh as it is on its node, and in no other way.
struct Drawn {
  PhComponent3d *component = nullptr;
  uint64_t serial = 0; // PhObject::serial, of a mesh renderer
  uint32_t layers = 0;
  uint32_t look = kNone;
  uint32_t range = kNone; // the innermost it is in
  bool isEditorOnly = false;
  bool hasContent = false; // it is loaded, and so is all above it
  PhDrawList3d::Step step; // while it is not known
  // One of those: the rest here holds. Else it is to be asked itself.
  bool isKnown = false;
  // Of one that is not: it may, by its class.
  bool draws = true;
  bool hasGizmo = true;
  bool hasMesh = false;
  bool casts = false;
  float shadowStrength = 1.0f;
  uint64_t mesh = 0; // PhObject::serial
  PhMesh3dResource *resource = nullptr; // while it lives
  std::weak_ptr<PhMesh3dResource> lives;
  uint32_t node = 0;
  uint32_t triangles = 0;
  // Of the mesh itself, and with where its node is.
  PhAABB local;
  uint64_t shape = 0; // which mesh it is, as of when
  PhAABB bounds;
  uint64_t placed = 0;

  void place(const PhMatrix4f &world) {
    if (!hasMesh)
      return;
    bounds = local.transformed(world);
    placed = shape;
    PhHash::combineFloats(placed, world.data(), 16);
  }
};

struct Mesh {
  const PhMeshComponent3d *component = nullptr;
  uint64_t serial = 0;
  bool isJust = false; // of no class derived from it, and draws nothing
  bool isKnown = false;
  bool hasMesh = false;
  bool isLines = false; // hit from beside it, too
  uint64_t mesh = 0;
  PhAABB local; // as of Drawn
  PhAABB bounds;

  void place(const PhMatrix4f &world) {
    if (hasMesh)
      bounds = local.transformed(world);
  }
};

struct Node {
  PhNode3d *node = nullptr;
  uint64_t serial = 0;
  // What is on it, by place in the lists of those.
  uint32_t firstDrawn = 0, endDrawn = 0;
  uint32_t firstMesh = 0, endMesh = 0;
  // As it is for those under it.
  uint32_t layers = 0;
  uint32_t range = kNone;
  bool isEditorOnly = false;
  bool hasContent = false;
  PhDrawList3d::Step step; // where it is more than a node
  bool hasOthers = false;  // among what is drawn: one that is not known
  PhMatrix4f world;
};

// Distances at which what is on a node and under it shows.
struct Range {
  const PhVisibleRangeComponent3d *component = nullptr;
  uint32_t node = 0;
  uint32_t above = kNone; // the one it is in, which is before it
};

// The materials something is drawn with, by slot, and what they come to.
struct Look {
  std::vector<std::weak_ptr<PhMaterial3dResource>> materials;
  uint32_t users = 0;
  // What follows is as they are, until one of them tells that it changed;
  // never so where one does not tell.
  bool isKnown = false;
  bool isOpaque = false;
  bool isTransparent = false;
  bool scatters = false;
  bool staysOnMesh = true;
  bool isSolid = false; // the only one is
  float reach = 0.0f;
  // As of PhMeshRendererComponent3d.
  bool replacesWhatIsBehind = false;
  bool readsSceneDepth = false;
  bool readsSceneColor = false;
  int transparentOrder = 0;
  PhSurfaceMaterial3dResource *only = nullptr; // PhPlacedMesh3d::material
};
struct LookHash {
  size_t operator()(const std::vector<const void *> &key) const {
    uint64_t seed = key.size();
    for (const void *each : key)
      PhHash::combine(seed, reinterpret_cast<uintptr_t>(each));
    return static_cast<size_t>(seed);
  }
};

// A script may do anything in place of what is known here.
template <typename T> bool isJust(const PhObject &object) {
  return typeid(object) == typeid(T) && !object.script();
}

// No less than shareOf() of the same box, for less: by how far the nearest and
// the farthest of it is.
class RoughShare {
public:
  explicit RoughShare(const PhMatrix4f &viewProjection)
      : _matrix(viewProjection.toEigen()), _size(_matrix.cwiseAbs()) {}

  float of(const PhAABB &box) const {
    const Eigen::Vector3f middle =
        (box.min.toEigen() + box.max.toEigen()) * 0.5f;
    const Eigen::Vector3f half = (box.max.toEigen() - box.min.toEigen()) * 0.5f;
    const Eigen::Vector4f at = _matrix.leftCols<3>() * middle + _matrix.col(3);
    const Eigen::Vector4f reach = _size.leftCols<3>() * half;
    const float nearest = at(3) - reach(3), farthest = at(3) + reach(3);
    if (!(nearest > 1e-6f) || at(2) - reach(2) < 0.0f)
      return 1.0f;
    const auto across = [&](int axis) {
      const float low = at(axis) - reach(axis), high = at(axis) + reach(axis);
      return std::max(
          std::min(high / (high > 0.0f ? nearest : farthest), 1.0f) -
              std::max(low / (low < 0.0f ? nearest : farthest), -1.0f),
          0.0f);
    };
    // The corners are rounded otherwise.
    return across(0) * across(1) * 0.25f * 1.001f + 1e-5f;
  }

private:
  Eigen::Matrix4f _matrix, _size;
};

// How much of the picture `box` takes up at most, by its corners.
float shareOf(const PhAABB &box, const PhMatrix4f &viewProjection) {
  float left = std::numeric_limits<float>::infinity(), low = left;
  float right = -left, high = -left;
  for (int corner = 0; corner < 8; ++corner) {
    const auto at = viewProjection *
                    PhVector4f((corner & 1) ? box.max.x() : box.min.x(),
                               (corner & 2) ? box.max.y() : box.min.y(),
                               (corner & 4) ? box.max.z() : box.min.z(), 1.0f);
    if (!(at(3) > 1e-6f) || at(2) < 0.0f)
      return 1.0f;
    left = std::min(left, at(0) / at(3));
    right = std::max(right, at(0) / at(3));
    low = std::min(low, at(1) / at(3));
    high = std::max(high, at(1) / at(3));
  }
  return std::max(std::min(right, 1.0f) - std::max(left, -1.0f), 0.0f) *
         std::max(std::min(high, 1.0f) - std::max(low, -1.0f), 0.0f) * 0.25f;
}

} // namespace

struct PhDrawList3d::Impl {
  std::mutex mutex;

  bool isMade = false;
  uint64_t of = 0; // the scene, by PhObject::serial
  uint64_t changesUntil = 0;
  uint64_t treeUntil = 0;
  uint64_t stateUntil = 0;
  uint64_t moves = 0;

  std::vector<Drawn> drawn;
  std::vector<Mesh> meshes;
  std::vector<Node> nodes;
  PhTreeSpans spans; // of those
  std::vector<Range> ranges;
  std::vector<char> isShowing; // by range, as of the last lookFrom()
  std::vector<char> seen;
  std::shared_ptr<const std::vector<Step>> steps;
  std::vector<uint32_t> gizmos; // those that may have one, by place in `drawn`
  // Likewise all that may draw, and of those the ones that are not known.
  bool isDrawingFound = false;
  std::vector<uint32_t> drawing, asked;
  std::vector<Look> looks;
  std::unordered_map<std::vector<const void *>, uint32_t, LookHash> lookOf;
  // By PhObject::serial of a material: those that it is in, or was.
  std::unordered_map<uint64_t, std::vector<uint32_t>> looksWith;
  // Round those of `meshes` that are known, while nothing of them changed.
  bool isBoundsMade = false;
  PhAABB bounds;

  // By PhObject::serial, sorted; made once something is looked for.
  struct Place {
    enum Kind : uint8_t { OfNode, OfDrawn, OfMesh };
    uint64_t serial = 0;
    uint32_t at = 0;
    Kind kind = OfNode;
  };
  std::vector<Place> places;
  // The same places, for many at once: worth it for those alone.
  bool hasPlacesBySerial = false;
  PhSerialPlaces placesBySerial;
  // And of a mesh, the nodes it is on, or was.
  std::unordered_map<uint64_t, std::vector<uint32_t>> nodesOf;

  std::vector<uint64_t> changed;
  std::vector<uint64_t> changedOthers; // of those, what is no node
  std::vector<PhTreeChange> redone; // nodes to be put in the list anew
  std::vector<std::shared_ptr<PhMaterial3dResource>> slots;
  std::vector<const void *> key;
  std::vector<uint32_t> found; // by place in `drawn`
  std::vector<std::pair<float, uint32_t>> byDistance; // of those

  // The nodes in a tree, by place in `nodes`, for what looks for some of them
  // only: made once something does. The box of one is round its meshes that are
  // known, or where it is when there is no mesh on it or under it; it has none
  // when only those under it have.
  bool isTreeMade = false;
  PhBoxTree tree;
  std::vector<PhAABB> boxes;
  std::vector<char> isMoved;
  std::vector<uint32_t> moved;
  // Those a ray is to be tried on whatever their box, in order: with a mesh
  // that is not known, or is hit from beside it; and with anything but meshes.
  std::vector<uint32_t> rayMeshes, rayOthers;
  // And those that are to be asked how large they are.
  struct Extent {
    uint32_t node = 0;
    std::vector<uint32_t> of; // by place in `drawn`
  };
  std::vector<Extent> extents;

  // ---------------------------------------------------------------------------

  void takeLook(Drawn &each) {
    static_cast<const PhMeshRendererComponent3d &>(*each.component)
        .drawnMaterials(slots);
    key.assign(slots.size(), nullptr);
    std::ranges::transform(slots, key.begin(),
                           [](const auto &material) { return material.get(); });
    const auto [found, isNew] =
        lookOf.try_emplace(key, static_cast<uint32_t>(looks.size()));
    if (isNew)
      looks.emplace_back();
    Look &look = looks[found->second];
    // ⚠️ Where nobody had them since, others may be at the same addresses.
    if (look.users++ == 0) {
      look.materials.assign(slots.begin(), slots.end());
      look.isKnown = false;
      for (const auto &material : slots)
        if (material)
          if (auto &with = looksWith[material->serial()];
              std::ranges::find(with, found->second) == with.end())
            with.push_back(found->second);
    }
    letGoOfLook(each);
    each.look = found->second;
  }
  void letGoOfLook(Drawn &each) {
    if (each.look != kNone)
      --looks[each.look].users;
    each.look = kNone;
  }

  static bool isKnowable(const Drawn &each) {
    if (!each.hasContent || !isJust<PhMeshRendererComponent3d>(*each.component))
      return false;
    const auto *on = each.component->node()->getComponent<PhMeshComponent3d>();
    return !on || on->isDrawnAsItIs();
  }

  void look(Drawn &each, uint32_t node) {
    if (!each.isKnown)
      return;
    takeLook(each);
    const auto &renderer =
        static_cast<const PhMeshRendererComponent3d &>(*each.component);
    const auto *on = nodes[node].node->getComponent<PhMeshComponent3d>();
    const PhMesh3dResource *mesh = on ? on->renderMesh() : nullptr;
    each.hasMesh = mesh != nullptr;
    const auto resource = mesh ? on->mesh().shared() : nullptr;
    each.resource = resource.get();
    each.lives = resource;
    each.node = node;
    each.casts = mesh && renderer.castShadows() &&
                 mesh->topology() == PhMesh3d::Topology::Triangles;
    each.shadowStrength = renderer.shadowStrengthTaken();
    each.bounds = {};
    each.triangles = 0;
    each.shape = each.placed = 0;
    if (!mesh)
      return;
    noteUse(each.mesh, *mesh, node);
    each.triangles = mesh->indexCount() / 3;
    each.local = mesh->localBounds();
    PhHash::combine(each.shape, reinterpret_cast<uintptr_t>(mesh));
    PhHash::combine(each.shape, mesh->version());
    each.place(nodes[node].world);
  }

  void look(Mesh &each, uint32_t node) {
    isBoundsMade = false;
    each.hasMesh = each.isLines = false;
    each.bounds = {};
    if (!each.isKnown)
      return;
    if (const PhMesh3dResource *mesh = each.component->renderMesh()) {
      noteUse(each.mesh, *mesh, node);
      each.hasMesh = true;
      each.isLines = mesh->topology() == PhMesh3d::Topology::Lines;
      each.local = mesh->localBounds();
      each.place(nodes[node].world);
    }
  }

  void noteUse(uint64_t &before, const PhMesh3dResource &mesh, uint32_t node) {
    const uint64_t now = mesh.serial();
    if (std::exchange(before, now) == now)
      return;
    std::vector<uint32_t> &on = nodesOf[now];
    // It may have been this one's before.
    if (!isMade || std::ranges::find(on, node) == on.end())
      on.push_back(node);
  }
  // ---------------------------------------------------------------------------

  // `node` with all under it, at the end of the lists.
  void add(PhNode3d &node, uint32_t above, uint32_t layersAbove, uint32_t range,
           bool isEditorOnly, bool hasContent) {
    const uint32_t layers = node.layer() ? node.layer() : layersAbove;
    isEditorOnly = isEditorOnly || node.hasFlag(PhNodeFlag::EditorOnly);
    hasContent = hasContent && node.isEnabled() && node.isLoaded();
    const auto at = static_cast<uint32_t>(nodes.size());
    if (const auto *own = node.getComponent<PhVisibleRangeComponent3d>();
        own && own->isEnabled()) {
      ranges.push_back({own, at, range});
      range = static_cast<uint32_t>(ranges.size() - 1);
    }
    {
      Node &own = nodes.emplace_back();
      own.node = &node;
      own.serial = node.serial();
      own.layers = layers;
      own.range = range;
      own.world = node.worldMatrix();
      own.isEditorOnly = isEditorOnly;
      own.hasContent = hasContent;
      if (!isJust<PhNode3d>(node))
        own.step = Step::of(node, hasContent);
      own.firstDrawn = static_cast<uint32_t>(drawn.size());
      own.firstMesh = static_cast<uint32_t>(meshes.size());
      spans.above.push_back(above);
    }
    for (size_t i = 0; i < node.componentCount(); ++i) {
      PhComponent3d *component = node.getComponentAt(i);
      if (!component->isEnabled())
        continue;
      if (const auto *mesh =
              dynamic_cast<const PhMeshComponent3d *>(component)) {
        const bool isJustMesh = isJust<PhMeshComponent3d>(*component);
        meshes.push_back({.component = mesh,
                          .serial = component->serial(),
                          .isJust = isJustMesh,
                          .isKnown = mesh->isDrawnAsItIs()});
        if (isJustMesh)
          continue;
      }
      Drawn &each = drawn.emplace_back();
      each.component = component;
      if (dynamic_cast<const PhMeshRendererComponent3d *>(component))
        each.serial = component->serial();
      each.layers = layers;
      each.range = range;
      each.isEditorOnly =
          isEditorOnly || component->hasFlag(PhComponentFlag::EditorOnly);
      each.hasContent = hasContent && component->isLoaded();
      each.isKnown = isKnowable(each);
      if (!each.isKnown) {
        each.step = Step::of(*component, each.hasContent);
        each.draws = component->answersTo(PhNode::Pass::Draw);
        each.hasGizmo = component->answersTo(PhNode::Pass::Gizmo);
      }
      nodes[at].hasOthers = nodes[at].hasOthers || !each.isKnown;
    }
    nodes[at].endDrawn = static_cast<uint32_t>(drawn.size());
    nodes[at].endMesh = static_cast<uint32_t>(meshes.size());
    for (size_t i = 0; i < node.childCount(); ++i)
      if (PhNode3d *child = node.getChild(i); child->isShown())
        add(*child, at, layers, range, isEditorOnly, hasContent);
  }

  // What does something as a step goes by, and `gizmos`.
  void noteSteps() {
    auto does = std::make_shared<std::vector<Step>>();
    isDrawingFound = false;
    gizmos.clear();
    for (const Node &node : nodes) {
      if (node.step.isAny())
        does->push_back(node.step);
      if (node.hasOthers)
        for (uint32_t i = node.firstDrawn; i < node.endDrawn; ++i)
          if (const Drawn &each = drawn[i]; !each.isKnown) {
            if (each.hasGizmo)
              gizmos.push_back(i);
            if (each.step.isAny())
              does->push_back(each.step);
          }
    }
    steps = std::move(does);
  }

  void make(const PhScene3d &scene) {
    drawn.clear();
    meshes.clear();
    nodes.clear();
    spans.clear();
    ranges.clear();
    looks.clear();
    lookOf.clear();
    looksWith.clear();
    places.clear();
    hasPlacesBySerial = false;
    nodesOf.clear();
    isBoundsMade = false;
    isTreeMade = false;
    if (auto *root = const_cast<PhNode3d *>(scene.rootNode());
        root && root->isActiveInHierarchy())
      add(*root, kNone, root->shownLayers(), kNone, false, true);
    spans.close(0);
    noteSteps();
    isMade = false;
    for (uint32_t i = 0; i < nodes.size(); ++i)
      lookOn(i);
    isMade = true;
  }

  void lookOn(uint32_t at) {
    const Node &node = nodes[at];
    noteMoved(at);
    for (uint32_t i = node.firstDrawn; i < node.endDrawn; ++i)
      look(drawn[i], at);
    for (uint32_t i = node.firstMesh; i < node.endMesh; ++i)
      look(meshes[i], at);
  }
  void noteMoved(uint32_t at) {
    if (isTreeMade && !std::exchange(isMoved[at], 1))
      moved.push_back(at);
  }

  // It is elsewhere, and else as it was: thousands may be, in every step.
  void place(uint32_t at, const PhMatrix4f &world) {
    Node &node = nodes[at];
    node.world = world;
    noteMoved(at);
    for (uint32_t i = node.firstDrawn; i < node.endDrawn; ++i)
      drawn[i].place(world);
    for (uint32_t i = node.firstMesh; i < node.endMesh; ++i)
      meshes[i].place(world);
    isBoundsMade = isBoundsMade && node.firstMesh == node.endMesh;
  }

  // ---------------------------------------------------------------------------

  // False where it is no longer known, or is now: then the list is another.
  bool isStillSo(const Drawn &each) const {
    return isKnowable(each) == each.isKnown;
  }

  // It is to be put in the list anew.
  void redo(uint32_t node) { redone.emplace_back(*nodes[node].node); }

  // What told of a change, once or more.
  void takeChanged() {
    if (places.empty())
      findPlaces();
    // The serials of a scene are nearly a row of numbers, so that making the
    // table costs far less for each than a search for one does.
    if (!hasPlacesBySerial && changed.size() > places.size() / 16) {
      hasPlacesBySerial = true;
      placesBySerial.keep(0, places.size());
      for (const Place &place : places)
        placesBySerial.add(place.serial);
    }
    changedOthers.clear();
    for (const uint64_t serial : changed) {
      const Place *place = find(serial);
      if (place && place->kind == Place::OfNode)
        take(place->at);
      else if (place || nodesOf.contains(serial))
        changedOthers.push_back(serial);
      else if (const auto with = looksWith.find(serial);
               with != looksWith.end())
        for (const uint32_t at : with->second)
          looks[at].isKnown = false;
    }
    std::ranges::sort(changedOthers);
    const auto same = std::ranges::unique(changedOthers);
    changedOthers.erase(same.begin(), same.end());
    for (const uint64_t serial : changedOthers)
      takeOther(serial);
  }

  const Place *find(uint64_t serial) const {
    if (hasPlacesBySerial) {
      const uint32_t at = placesBySerial.find(serial);
      return at != PhSerialPlaces::kNone ? &places[at] : nullptr;
    }
    const auto found =
        std::ranges::lower_bound(places, serial, {}, &Place::serial);
    return found != places.end() && found->serial == serial ? &*found : nullptr;
  }

  // Of a node only where it is: what is on it tells by itself, and what comes
  // to it, leaves it or is switched on or off is among what is `redone`.
  void take(uint32_t at) {
    const PhMatrix4f world = nodes[at].node->worldMatrix();
    if (world.toEigen() == nodes[at].world.toEigen())
      return;
    ++moves;
    place(at, world);
    // It takes all under it along, and those do not tell.
    for (uint32_t i = at + 1; i < spans.end[at]; ++i)
      place(i, nodes[i].node->worldMatrix());
  }

  void takeOther(uint64_t serial) {
    if (const auto uses = nodesOf.find(serial); uses != nodesOf.end()) {
      // None adds itself: they have it.
      const std::vector<uint32_t> &on = uses->second;
      for (size_t i = 0; i < on.size(); ++i)
        lookOn(on[i]);
      return;
    }
    const Place place = *find(serial);
    const bool isMesh = place.kind == Place::OfMesh;
    const auto node = static_cast<uint32_t>(
        std::ranges::upper_bound(nodes, place.at, {},
                                 isMesh ? &Node::endMesh : &Node::endDrawn) -
        nodes.begin());
    const bool isSame =
        isMesh ? isJust<PhMeshComponent3d>(*meshes[place.at].component) ==
                     meshes[place.at].isJust
               : isStillSo(drawn[place.at]);
    return isSame ? lookOn(node) : redo(node);
  }

  void findPlaces() {
    places.reserve(nodes.size() + drawn.size() + meshes.size());
    for (uint32_t at = 0; at < nodes.size(); ++at)
      addPlaces(at);
    std::ranges::sort(places, {}, &Place::serial);
  }
  // ⚠️ Without asking any of them: they may be gone by the time.
  void addPlaces(uint32_t at) {
    const Node &node = nodes[at];
    places.push_back({node.serial, at, Place::OfNode});
    for (uint32_t i = node.firstDrawn; i < node.endDrawn; ++i)
      if (drawn[i].serial)
        places.push_back({drawn[i].serial, i, Place::OfDrawn});
    for (uint32_t i = node.firstMesh; i < node.endMesh; ++i)
      places.push_back({meshes[i].serial, i, Place::OfMesh});
  }

  // ---------------------------------------------------------------------------

  // The list as PhTreePlan asks it.
  struct Listed {
    const Impl &list;
    uint32_t find(uint64_t serial) const {
      const Place *place = list.find(serial);
      return place && place->kind == Place::OfNode ? place->at : kNone;
    }
    uint32_t endOf(uint32_t at) const { return list.spans.end[at]; }
    bool isIn(const PhSceneNode &node) const { return node.isShown(); }
    uint32_t firstUnder(uint32_t at) const { return at + 1; }
    uint32_t startOfAll() const { return kNone; } // the root is in it
  };

  // Takes `redone` out of the list, with all under them, and puts in those that
  // are to be in it, so that it is as one made anew. False where it is not
  // worth it, or cannot be done.
  bool putAnew(const PhScene3d &scene) {
    if (redone.empty())
      return true;
    const PhNode3d *root = scene.rootNode();
    // Those that are no more use the looks up.
    if (!root || redone.size() > 64 + nodes.size() / 4 ||
        (looks.size() > 64 &&
         looks.size() > 2 * static_cast<size_t>(std::ranges::count_if(
                                looks, [](uint32_t users) { return users > 0; },
                                &Look::users))))
      return false;
    if (places.empty())
      findPlaces();
    const auto plan = phPlanTree(*root, redone, Listed{*this});
    redone.clear();
    if (!plan || plan->cutCount() > nodes.size() / 2)
      return false;
    if (!plan->isEmpty())
      follow(*plan);
    return true;
  }

  template <typename T>
  static std::vector<T> takeFrom(std::vector<T> &all, size_t first) {
    const auto from = all.begin() + static_cast<ptrdiff_t>(first);
    std::vector<T> taken(std::make_move_iterator(from),
                         std::make_move_iterator(all.end()));
    all.erase(from, all.end());
    return taken;
  }
  static std::vector<uint32_t> placesUpTo(size_t first, size_t size) {
    std::vector<uint32_t> now(size, kNone);
    std::iota(now.begin(), now.begin() + static_cast<ptrdiff_t>(first), 0u);
    return now;
  }

  void follow(const PhTreePlan &plan) {
    const uint32_t first = plan.first();
    const auto size = static_cast<uint32_t>(nodes.size());
    const uint32_t firstDrawn =
        first < size ? nodes[first].firstDrawn : nodes.back().endDrawn;
    const uint32_t firstMesh =
        first < size ? nodes[first].firstMesh : nodes.back().endMesh;
    // Where each is now, by where it was.
    std::vector<uint32_t> nodeNow = placesUpTo(first, size);
    std::vector<uint32_t> drawnNow = placesUpTo(firstDrawn, drawn.size());
    std::vector<uint32_t> meshNow = placesUpTo(firstMesh, meshes.size());
    // What is above something that came or went, by where it was.
    std::vector<uint32_t> above;
    for (const PhTreePlan::Cut &cut : plan.cuts) {
      above.push_back(spans.above[cut.from]);
      for (uint32_t i = nodes[cut.from].firstDrawn;
           i < nodes[cut.to - 1].endDrawn; ++i)
        letGoOfLook(drawn[i]);
    }

    std::vector<Node> nodesWere = takeFrom(nodes, first);
    std::vector<uint32_t> aboveWere = takeFrom(spans.above, first);
    std::vector<Drawn> drawnWere = takeFrom(drawn, firstDrawn);
    std::vector<Mesh> meshesWere = takeFrom(meshes, firstMesh);
    const size_t rangesWere = ranges.size();
    std::vector<uint32_t> isNew;

    const auto keep = [&](uint32_t from, uint32_t to) {
      for (uint32_t i = from; i < to; ++i) {
        Node node = std::move(nodesWere[i - first]);
        const auto at = static_cast<uint32_t>(nodes.size());
        nodeNow[i] = at;
        const auto drawnAt = static_cast<uint32_t>(drawn.size());
        for (uint32_t each = node.firstDrawn; each < node.endDrawn; ++each) {
          drawnNow[each] = static_cast<uint32_t>(drawn.size());
          drawn.push_back(std::move(drawnWere[each - firstDrawn]));
          drawn.back().node = at;
        }
        const auto meshAt = static_cast<uint32_t>(meshes.size());
        for (uint32_t each = node.firstMesh; each < node.endMesh; ++each) {
          meshNow[each] = static_cast<uint32_t>(meshes.size());
          meshes.push_back(std::move(meshesWere[each - firstMesh]));
        }
        node.firstDrawn = drawnAt;
        node.endDrawn = static_cast<uint32_t>(drawn.size());
        node.firstMesh = meshAt;
        node.endMesh = static_cast<uint32_t>(meshes.size());
        nodes.push_back(std::move(node));
        spans.above.push_back(nodeNow[aboveWere[i - first]]);
      }
    };
    const auto come = [&](const PhTreePlan::Put &put) {
      auto &node = static_cast<PhNode3d &>(*put.node);
      const uint32_t was = Listed{*this}.find(node.parent()->serial());
      above.push_back(was);
      const uint32_t under = nodeNow[was];
      const Node &on = nodes[under];
      const auto from = static_cast<uint32_t>(nodes.size());
      add(node, under, on.layers, on.range, on.isEditorOnly, on.hasContent);
      for (uint32_t at = from; at < nodes.size(); ++at)
        isNew.push_back(at);
    };
    plan.follow(size, keep, come);
    spans.close(first);
    keepRanges(rangesWere, nodeNow);
    noteSteps();

    std::erase_if(nodesOf, [&](auto &uses) {
      renumber(uses.second, nodeNow);
      return uses.second.empty();
    });
    hasPlacesBySerial = false;
    std::erase_if(places, [&](Place &place) {
      place.at = (place.kind == Place::OfNode    ? nodeNow
                  : place.kind == Place::OfDrawn ? drawnNow
                                                 : meshNow)[place.at];
      return place.at == kNone;
    });
    const auto known = static_cast<ptrdiff_t>(places.size());
    for (const uint32_t at : isNew)
      addPlaces(at);
    std::sort(places.begin() + known, places.end(), isEarlier);
    std::inplace_merge(places.begin(), places.begin() + known, places.end(),
                       isEarlier);

    if (isTreeMade)
      keepTree(nodeNow, drawnNow);
    isBoundsMade = false;
    for (const uint32_t at : isNew)
      lookOn(at);
    if (!isTreeMade)
      return;
    for (const uint32_t at : isNew)
      noteInTree(at);
    std::ranges::sort(rayMeshes);
    std::ranges::sort(rayOthers);
    std::ranges::sort(extents, {}, &Extent::node);
    // Whether one is where it is or where what is under it is.
    for (const uint32_t was : above)
      for (uint32_t at = nodeNow[was]; at != kNone; at = spans.above[at])
        if (!std::exchange(isMoved[at], 1))
          moved.push_back(at);
  }

  static bool isEarlier(const Place &one, const Place &other) {
    return one.serial < other.serial;
  }
  static void renumber(std::vector<uint32_t> &places,
                       const std::vector<uint32_t> &now) {
    for (uint32_t &at : places)
      at = now[at];
    std::erase(places, kNone);
  }

  // Lets go of those of the first `count` whose node is no more.
  void keepRanges(size_t count, const std::vector<uint32_t> &nodeNow) {
    bool isAnyGone = false;
    for (size_t i = 0; i < count; ++i) {
      ranges[i].node = nodeNow[ranges[i].node];
      isAnyGone = isAnyGone || ranges[i].node == kNone;
    }
    if (!isAnyGone)
      return;
    std::vector<uint32_t> now(ranges.size(), kNone);
    uint32_t kept = 0;
    for (size_t i = 0; i < ranges.size(); ++i) {
      if (ranges[i].node == kNone)
        continue;
      Range each = ranges[i];
      if (each.above != kNone)
        each.above = now[each.above];
      now[i] = kept;
      ranges[kept++] = each;
    }
    ranges.resize(kept);
    for (Node &node : nodes)
      if (node.range != kNone)
        node.range = now[node.range];
    for (Drawn &each : drawn)
      if (each.range != kNone)
        each.range = now[each.range];
  }

  void keepTree(const std::vector<uint32_t> &nodeNow,
                const std::vector<uint32_t> &drawnNow) {
    tree.renumber(nodeNow, nodes.size());
    std::vector<PhAABB> were = std::exchange(boxes, {});
    boxes.resize(nodes.size());
    for (size_t i = 0; i < were.size(); ++i)
      if (nodeNow[i] != kNone)
        boxes[nodeNow[i]] = were[i];
    renumber(moved, nodeNow);
    isMoved.assign(nodes.size(), 0);
    for (const uint32_t at : moved)
      isMoved[at] = 1;
    renumber(rayMeshes, nodeNow);
    renumber(rayOthers, nodeNow);
    std::erase_if(extents, [&](Extent &extent) {
      extent.node = nodeNow[extent.node];
      if (extent.node != kNone)
        renumber(extent.of, drawnNow);
      return extent.node == kNone;
    });
  }

  // ---------------------------------------------------------------------------

  static void take(PhAABB &box, const PhAABB &other) {
    if (!other.isValid())
      return;
    box.expand(other.min);
    box.expand(other.max);
  }

  static bool isFinite(const PhAABB &box) {
    return !box.isValid() ||
           (box.min.toEigen().allFinite() && box.max.toEigen().allFinite());
  }

  bool isTriedAlways(const Node &node) const {
    for (uint32_t i = node.firstMesh; i < node.endMesh; ++i)
      if (const Mesh &each = meshes[i];
          !each.isKnown || each.isLines || !isFinite(each.bounds))
        return true;
    return false;
  }

  PhAABB placeOf(uint32_t at) const {
    PhAABB box;
    const PhMatrix4f &world = nodes[at].world;
    if (nodes[spans.end[at] - 1].endMesh == nodes[at].endMesh)
      box.expand(PhVector3f(world(0, 3), world(1, 3), world(2, 3)));
    return box;
  }
  PhAABB meshesOn(uint32_t at) const {
    PhAABB box;
    for (uint32_t i = nodes[at].firstMesh; i < nodes[at].endMesh; ++i)
      take(box, meshes[i].bounds);
    return box;
  }
  PhAABB boxOf(uint32_t at) const {
    PhAABB box = meshesOn(at);
    if (!box.isValid())
      box = placeOf(at);
    return isFinite(box) ? box : PhAABB{};
  }

  void makeTree() {
    boxes.resize(nodes.size());
    isMoved.assign(nodes.size(), 0);
    moved.clear();
    rayMeshes.clear();
    rayOthers.clear();
    extents.clear();
    for (uint32_t at = 0; at < nodes.size(); ++at) {
      boxes[at] = boxOf(at);
      noteInTree(at);
    }
    tree.build(boxes);
    isTreeMade = true;
  }

  void noteInTree(uint32_t at) {
    const Node &node = nodes[at];
    if (isTriedAlways(node))
      rayMeshes.push_back(at);
    Extent extent{at, {}};
    bool isAnyUnknown = false, isAnyOther = false;
    for (uint32_t i = node.firstMesh; i < node.endMesh; ++i)
      isAnyUnknown = isAnyUnknown || !meshes[i].isKnown;
    for (uint32_t i = node.firstDrawn; i < node.endDrawn; ++i) {
      const Drawn &each = drawn[i];
      if (each.isKnown ||
          dynamic_cast<const PhMeshComponent3d *>(each.component))
        continue;
      isAnyOther = true;
      if (each.component->extent())
        extent.of.push_back(i);
    }
    if (isAnyOther)
      rayOthers.push_back(at);
    if (isAnyUnknown || !extent.of.empty())
      extents.push_back(std::move(extent));
  }

  // After follow().
  void followTree() {
    if (isTreeMade) {
      for (const uint32_t at : moved) {
        isMoved[at] = 0;
        boxes[at] = boxOf(at);
        // Another list of those, which seldom is.
        if (isTriedAlways(nodes[at]) !=
            std::ranges::binary_search(rayMeshes, at))
          isTreeMade = false;
      }
      if (isTreeMade)
        tree.move(moved, boxes);
      moved.clear();
    }
    if (!isTreeMade)
      makeTree();
  }

  // Brings all of it up to now.
  void follow(const PhScene3d &scene) {
    if (std::exchange(of, scene.serial()) != scene.serial())
      isMade = false;
    changed.clear();
    redone.clear();
    // ⚠️ Taken before anything is read: what changes meanwhile is told again.
    const bool isTold[] = {PhObjectChanges::since(changesUntil, changed),
                           scene.treeChanges().since(treeUntil, redone),
                           scene.stateChanges().since(stateUntil, redone)};
    if (!isMade || std::ranges::count(isTold, false) || !putAnew(scene)) {
      make(scene);
    } else if (!changed.empty()) {
      takeChanged();
      if (!putAnew(scene))
        make(scene);
    }
    for (Look &look : looks)
      if (look.users > 0 && !look.isKnown)
        see(look);
  }

  // Whether noteChange() tells of every change in what one says of itself. A
  // graph's goes by its graph too, and who derives from these may say anything.
  static bool tellsChanges(const PhMaterial3dResource &material) {
    return isJust<PhPbrMaterial3dResource>(material) ||
           isJust<PhLitMaterial3dResource>(material) ||
           isJust<PhUnlitMaterial3dResource>(material);
  }

  static void see(Look &look) {
    look.isOpaque = look.isTransparent = look.scatters = false;
    look.staysOnMesh = true;
    look.reach = 0.0f;
    look.replacesWhatIsBehind = false;
    look.readsSceneDepth = look.readsSceneColor = false;
    look.isSolid = false;
    look.only = nullptr;
    look.isKnown = true;
    std::optional<int> order;
    for (const auto &slot : look.materials)
      if (const auto material = slot.lock()) {
        look.isKnown = look.isKnown && tellsChanges(*material);
        const bool isTransparent = material->isTransparent();
        look.isTransparent = look.isTransparent || isTransparent;
        look.isOpaque = look.isOpaque || !isTransparent;
        look.scatters =
            look.scatters || (!isTransparent && material->scattersLight());
        look.staysOnMesh = look.staysOnMesh && material->staysOnMesh();
        look.reach = std::max(look.reach, material->vertexReach());
        if (isTransparent) {
          const int own = material->renderOrder();
          order = std::min(order.value_or(own), own);
          look.replacesWhatIsBehind =
              look.replacesWhatIsBehind || material->replacesWhatIsBehind();
          look.readsSceneDepth =
              look.readsSceneDepth || material->readsSceneDepth();
          look.readsSceneColor =
              look.readsSceneColor || material->readsSceneColor();
        }
        if (look.materials.size() == 1) {
          look.only =
              dynamic_cast<PhSurfaceMaterial3dResource *>(material.get());
          look.isSolid = look.only && look.staysOnMesh && material->isSolid();
        }
      }
    look.transparentOrder = order.value_or(0);
    // With no material at all, a harmless one of the opaque.
    look.isOpaque = look.isOpaque || !look.isTransparent;
  }

  // Its PhComponent3d::drawnBounds().
  PhAABB drawnBounds(const Drawn &each) const {
    return looks[each.look].staysOnMesh ? each.bounds : PhAABB{};
  }

  // Of a known one; without a mesh where that is gone.
  PhPlacedMesh3d placedMesh(const Drawn &each) const {
    if (!each.resource || each.lives.expired())
      return {};
    const Look &look = looks[each.look];
    return {each.resource,
            look.only,
            each.layers,
            look.staysOnMesh,
            nodes[each.node].world,
            each.shadowStrength};
  }

  Shown shown(const Drawn &each) const {
    Shown shown;
    shown.component = each.component;
    if (each.isKnown)
      shown.mesh = placedMesh(each);
    shown.isAsked = !shown.mesh.mesh;
    if (shown.isAsked)
      return shown;
    const Look &look = looks[each.look];
    shown.replacesWhatIsBehind = look.replacesWhatIsBehind;
    shown.readsSceneDepth = look.readsSceneDepth;
    shown.readsSceneColor = look.readsSceneColor;
    shown.transparentOrder = look.transparentOrder;
    return shown;
  }

  std::vector<Shown> shown(const std::vector<uint32_t> &places) const {
    std::vector<Shown> all;
    all.reserve(places.size());
    for (const uint32_t at : places)
      all.push_back(shown(drawn[at]));
    return all;
  }

  // `found`, by how near its box comes.
  void sortFrom(const PhVector3f &eye) {
    byDistance.clear();
    for (const uint32_t at : found) {
      const Drawn &each = drawn[at];
      float distance = -1.0f;
      if (each.isKnown) {
        const auto off = [&](int axis) {
          // In this order what is no number is 0, and all can be sorted.
          return std::max({0.0f, each.bounds.min[axis] - eye[axis],
                           eye[axis] - each.bounds.max[axis]});
        };
        distance = off(0) * off(0) + off(1) * off(1) + off(2) * off(2);
      }
      byDistance.emplace_back(distance, at);
    }
    std::ranges::sort(byDistance); // as in the scene where equally near
    std::ranges::transform(byDistance, found.begin(),
                           &std::pair<float, uint32_t>::second);
  }

  // `visit(place, each)` in the order of the scene, of what may draw: all that
  // is not known, and of the others at least those whose look `is` one that is
  // wanted.
  template <typename Is, typename Visit>
  void eachWith(const Is &is, const Visit &visit) {
    if (!std::exchange(isDrawingFound, true)) {
      drawing.clear();
      asked.clear();
      for (uint32_t at = 0; at < drawn.size(); ++at) {
        if (!drawn[at].isKnown && !drawn[at].draws)
          continue;
        drawing.push_back(at);
        if (!drawn[at].isKnown)
          asked.push_back(at);
      }
    }
    const bool isAny = std::ranges::any_of(
        looks, [&](const Look &look) { return look.users > 0 && is(look); });
    for (const uint32_t at : isAny ? drawing : asked)
      visit(at, drawn[at]);
  }
  template <typename Visit> void eachDrawing(const Visit &visit) {
    eachWith([](const Look &) { return true; }, visit);
  }

  // Which ranges show what is in them to one of `eyes`, or all without any.
  void lookFrom(std::span<const PhVector3f> eyes) {
    isShowing.assign(ranges.size(), eyes.empty());
    for (const PhVector3f &eye : eyes) {
      seen.assign(ranges.size(), 0);
      for (size_t i = 0; i < ranges.size(); ++i) {
        const Range &each = ranges[i];
        const PhMatrix4f &world = nodes[each.node].world;
        const PhVector3f at(world(0, 3), world(1, 3), world(2, 3));
        seen[i] = (each.above == kNone || seen[each.above]) &&
                  each.component->shows((at - eye).norm());
        isShowing[i] = isShowing[i] || seen[i];
      }
    }
  }
  void lookFrom(const PhVector3f *eye) {
    lookFrom(eye ? std::span(eye, 1) : std::span<const PhVector3f>());
  }
  bool shows(uint32_t range) const {
    return range == kNone || isShowing[range];
  }

  // After lookFrom().
  bool isWanted(const Drawn &each, const Wanted &wanted) const {
    return (each.layers & wanted.layers) &&
           (wanted.editor || !each.isEditorOnly) && shows(each.range);
  }
  // Of a known one, whether anything of it can be in the picture.
  bool mayShow(const Drawn &each, const Wanted &wanted) const {
    const PhAABB bounds = drawnBounds(each);
    return (!wanted.sides || wanted.sides->mayShow(bounds)) &&
           !(wanted.occluders && wanted.occluders->hides(bounds));
  }
};

PhDrawList3d::Step PhDrawList3d::Step::of(PhNode3d &node, bool hasContent) {
  using Pass = PhNode::Pass;
  return {.object = &node,
          .updatesContent = hasContent && node.answersTo(Pass::Content),
          .mayBeLive = hasContent && node.answersTo(Pass::LiveContent)};
}
PhDrawList3d::Step PhDrawList3d::Step::of(PhComponent3d &component,
                                          bool hasContent) {
  using Pass = PhNode::Pass;
  return {.object = &component,
          .component = &component,
          .peelsPose = component.answersTo(Pass::PeelPose),
          .updatesContent = hasContent && component.answersTo(Pass::Content),
          .mayBeLive = hasContent && component.answersTo(Pass::LiveContent),
          .isLate = component.answersTo(Pass::LateContent)};
}

PhDrawList3d::PhDrawList3d() : _impl(std::make_unique<Impl>()) {}
PhDrawList3d::~PhDrawList3d() = default;

std::vector<PhDrawList3d::Shown> PhDrawList3d::inPass(const PhScene3d &scene,
                                                      PhRender3dPass pass,
                                                      const Wanted &wanted,
                                                      bool onlyScattering) {
  const std::lock_guard lock(_impl->mutex);
  _impl->follow(scene);
  _impl->lookFrom(wanted.eye);
  _impl->found.clear();
  const auto isIn = [&](const Look &look) {
    return pass == PhRender3dPass::Transparent ? look.isTransparent
           : pass == PhRender3dPass::Overlay   ? false
           : onlyScattering                    ? look.scatters
                                               : look.isOpaque;
  };
  _impl->eachWith(isIn, [&](uint32_t at, const Drawn &each) {
    if (_impl->isWanted(each, wanted) &&
        (!each.isKnown || (each.hasMesh && isIn(_impl->looks[each.look]) &&
                           _impl->mayShow(each, wanted))))
      _impl->found.push_back(at);
  });
  if (wanted.eye && wanted.nearestFirst)
    _impl->sortFrom(*wanted.eye);
  return _impl->shown(_impl->found);
}

std::vector<PhDrawList3d::Shown> PhDrawList3d::inDepth(const PhScene3d &scene,
                                                       const Wanted &wanted) {
  const std::lock_guard lock(_impl->mutex);
  _impl->follow(scene);
  _impl->lookFrom(wanted.eye);
  _impl->found.clear();
  _impl->eachDrawing([&](uint32_t at, const Drawn &each) {
    if (_impl->isWanted(each, wanted) &&
        (!each.isKnown || (each.hasMesh && _impl->mayShow(each, wanted))))
      _impl->found.push_back(at);
  });
  return _impl->shown(_impl->found);
}

std::vector<PhDrawList3d::Shown>
PhDrawList3d::solid(const PhScene3d &scene, const Wanted &wanted,
                    const PhMatrix4f &viewProjection, float share) {
  const std::lock_guard lock(_impl->mutex);
  _impl->follow(scene);
  _impl->lookFrom(wanted.eye);
  std::vector<std::pair<float, uint32_t>> found;
  const auto isSolid = [](const Look &look) { return look.isSolid; };
  const RoughShare rough(viewProjection);
  _impl->eachWith(isSolid, [&](uint32_t at, const Drawn &each) {
    if (each.isKnown && each.hasMesh && isSolid(_impl->looks[each.look]) &&
        each.bounds.isValid() && _impl->isWanted(each, wanted) &&
        rough.of(each.bounds) >= share && _impl->mayShow(each, wanted))
      if (const float own = shareOf(each.bounds, viewProjection); own >= share)
        found.emplace_back(own, at);
  });
  std::ranges::stable_sort(found, std::greater{},
                           &std::pair<float, uint32_t>::first);
  _impl->found.clear();
  for (const auto &[own, at] : found)
    _impl->found.push_back(at);
  auto all = _impl->shown(_impl->found);
  for (size_t i = 0; i < all.size(); ++i)
    all[i].share = found[i].first;
  std::erase_if(all, [](const Shown &each) { return each.isAsked; });
  return all;
}

std::vector<PhDrawList3d::Caster>
PhDrawList3d::casters(const PhScene3d &scene, bool editor,
                      std::span<const PhVector3f> eyes) {
  const std::lock_guard lock(_impl->mutex);
  _impl->follow(scene);
  _impl->lookFrom(eyes);
  // What the materials do to the shape, at this moment.
  std::vector<uint64_t> shapes(_impl->looks.size(), 0);
  for (size_t i = 0; i < shapes.size(); ++i)
    if (_impl->looks[i].users > 0)
      for (const auto &slot : _impl->looks[i].materials)
        if (const auto material = slot.lock())
          phCombineMeshDepth(shapes[i], *material, scene.contentTime());
  std::vector<Caster> all;
  all.reserve(_impl->drawing.size());
  _impl->eachDrawing([&](uint32_t, const Drawn &each) {
    if ((each.isEditorOnly && !editor) || (each.isKnown && !each.casts) ||
        !_impl->shows(each.range))
      return;
    Caster &caster = all.emplace_back();
    caster.component = each.component;
    caster.layers = each.layers;
    caster.isAsked = !each.isKnown;
    if (!each.isKnown)
      return;
    caster.bounds = _impl->drawnBounds(each);
    caster.serial = each.serial;
    caster.signature = each.placed;
    PhHash::combine(caster.signature, shapes[each.look]);
    caster.triangles = each.triangles;
    caster.mesh = _impl->placedMesh(each);
  });
  return all;
}

PhAABB PhDrawList3d::meshBounds(const PhScene3d &scene,
                                std::vector<const PhMeshComponent3d *> &meshes,
                                std::vector<const PhComponent3d *> &asked) {
  const std::lock_guard lock(_impl->mutex);
  _impl->follow(scene);
  const auto take = [](PhAABB &bounds, const PhAABB &box) {
    if (!box.isValid())
      return;
    bounds.expand(box.min);
    bounds.expand(box.max);
  };
  const bool isToMake = !std::exchange(_impl->isBoundsMade, true);
  if (isToMake)
    _impl->bounds = {};
  for (const Mesh &each : _impl->meshes) {
    if (isToMake)
      take(_impl->bounds, each.bounds);
    if (!each.isKnown)
      meshes.push_back(each.component);
  }
  const auto reaches = [](const Look &look) { return look.reach > 0.0f; };
  _impl->eachWith(reaches, [&](uint32_t, const Drawn &each) {
    if (!each.isKnown || (each.casts && reaches(_impl->looks[each.look])))
      asked.push_back(each.component);
  });
  return _impl->bounds;
}

std::vector<PhComponent3d *> PhDrawList3d::along(const PhScene3d &scene,
                                                 const PhVector3f &origin,
                                                 const PhVector3f &direction,
                                                 const PhVector3f *eye,
                                                 bool onlyMeshes) {
  const std::lock_guard lock(_impl->mutex);
  _impl->follow(scene);
  _impl->followTree();
  _impl->lookFrom(eye);
  const auto mayHit = [&](const Mesh &each) {
    if (!each.isKnown || each.isLines)
      return true;
    // The mesh itself is asked in its own coordinates, rounded otherwise.
    return each.bounds.isValid() &&
           PhBoxTree::meets(each.bounds, origin, direction);
  };
  std::vector<uint32_t> tried = _impl->rayMeshes;
  if (!onlyMeshes)
    tried.insert(tried.end(), _impl->rayOthers.begin(), _impl->rayOthers.end());
  _impl->tree.alongRay(origin, direction,
                       [&](uint32_t at) { tried.push_back(at); });
  std::ranges::sort(tried); // as in the scene
  const auto twice = std::ranges::unique(tried);
  tried.erase(twice.begin(), twice.end());

  std::vector<PhComponent3d *> all;
  for (const uint32_t at : tried) {
    const Node &node = _impl->nodes[at];
    if (!_impl->shows(node.range))
      continue;
    const size_t first = all.size();
    for (uint32_t i = node.firstMesh; i < node.endMesh; ++i)
      if (const Mesh &each = _impl->meshes[i]; mayHit(each))
        all.push_back(const_cast<PhMeshComponent3d *>(each.component));
    const size_t others = all.size();
    if (onlyMeshes)
      continue;
    for (uint32_t i = node.firstDrawn; i < node.endDrawn; ++i)
      if (const Drawn &each = _impl->drawn[i];
          !each.isKnown &&
          !dynamic_cast<const PhMeshComponent3d *>(each.component))
        all.push_back(each.component);
    if (first < others && others < all.size())
      std::ranges::sort(all.begin() + first, all.end(), {},
                        [&](const PhComponent3d *each) {
                          return node.node->getComponentIndex(each);
                        });
  }
  return all;
}

std::vector<PhDrawList3d::Nearby> PhDrawList3d::nearby(const PhScene3d &scene,
                                                       const Search &search) {
  std::vector<Nearby> all;
  if (!search.from.toEigen().allFinite() || !(search.distance >= 0.0f))
    return all;
  const std::lock_guard lock(_impl->mutex);
  _impl->follow(scene);
  _impl->followTree();

  // What a node is found as: the thing it is a part of.
  const auto thingOf = [&](uint32_t at) -> PhNode3d * {
    if (at == 0 || _impl->nodes[at].isEditorOnly)
      return nullptr;
    PhNode3d *const node = _impl->nodes[at].node;
    if (search.except)
      for (const PhNode3d *each = node; each; each = each->parent())
        if (each == search.except)
          return nullptr;
    PhNode3d *thing = node;
    if (search.tag.empty())
      thing = phPickedAs(node);
    else
      while (thing && thing->tag() != search.tag)
        thing = thing->parent();
    // Nor one that the one left out is a part of.
    for (const PhNode3d *each = search.except; each; each = each->parent())
      if (each == thing)
        return nullptr;
    return thing && thing->parent() ? thing : nullptr;
  };

  struct Found {
    float distance;
    uint32_t at; // the first of its parts that is so near
    PhNode3d *thing;
  };
  std::vector<Found> found; // each thing once
  std::unordered_map<const PhNode3d *, size_t> placeOf;
  float reach = search.distance;
  const auto consider = [&](uint32_t at, const PhAABB &box) {
    const float distance =
        std::sqrt(PhBoxTree::squaredDistance(box, search.from));
    if (!(distance <= reach))
      return;
    PhNode3d *thing = thingOf(at);
    if (!thing)
      return;
    const Found now{distance, at, thing};
    const auto isBefore = [](const Found &a, const Found &b) {
      return std::pair(a.distance, a.at) < std::pair(b.distance, b.at);
    };
    if (search.onlyNearest) {
      if (found.empty())
        found.push_back(now);
      else if (isBefore(now, found.front()))
        found.front() = now;
      reach = found.front().distance;
      return;
    }
    const auto [place, isNew] = placeOf.try_emplace(thing, found.size());
    if (isNew)
      found.push_back(now);
    else if (isBefore(now, found[place->second]))
      found[place->second] = now;
  };

  for (const Impl::Extent &each : _impl->extents) {
    PhAABB box = _impl->meshesOn(each.node);
    const Node &node = _impl->nodes[each.node];
    for (uint32_t i = node.firstMesh; i < node.endMesh; ++i)
      if (const Mesh &mesh = _impl->meshes[i]; !mesh.isKnown)
        if (const PhMesh3dResource *drawn = mesh.component->renderMesh())
          Impl::take(box, drawn->localBounds().transformed(node.world));
    for (const uint32_t i : each.of)
      if (const auto extent = _impl->drawn[i].component->extent())
        Impl::take(box, *extent);
    if (!box.isValid())
      box = _impl->placeOf(each.node);
    if (box.isValid() && Impl::isFinite(box))
      consider(each.node, box);
  }
  _impl->tree.around(search.from, reach, [&](uint32_t at) {
    // Those above have been asked, and are more than what is known of them.
    if (!std::ranges::binary_search(_impl->extents, at, {},
                                    &Impl::Extent::node))
      consider(at, _impl->boxes[at]);
    return reach;
  });

  std::ranges::sort(found, {}, [](const Found &each) {
    return std::pair(each.distance, each.at);
  });
  all.reserve(found.size());
  for (const Found &each : found)
    all.push_back({each.thing, each.distance});
  return all;
}

std::vector<PhComponent3d *>
PhDrawList3d::gizmos(const PhScene3d &scene, const PhVector3f *eye,
                     std::span<PhNode3d *const> always) {
  const std::lock_guard lock(_impl->mutex);
  _impl->follow(scene);
  _impl->lookFrom(eye);
  std::vector<PhComponent3d *> all;
  for (const uint32_t at : _impl->gizmos)
    if (const Drawn &each = _impl->drawn[at];
        _impl->shows(each.range) ||
        std::ranges::find(always, each.component->node()) != always.end())
      all.push_back(each.component);
  return all;
}

std::shared_ptr<const std::vector<PhDrawList3d::Step>>
PhDrawList3d::steps(const PhScene3d &scene) {
  const std::lock_guard lock(_impl->mutex);
  _impl->follow(scene);
  return _impl->steps;
}

uint64_t PhDrawList3d::moves(const PhScene3d &scene) {
  const std::lock_guard lock(_impl->mutex);
  _impl->follow(scene);
  return _impl->moves;
}

std::vector<std::shared_ptr<PhMaterial3dResource>>
PhDrawList3d::materials(const PhScene3d &scene) {
  const std::lock_guard lock(_impl->mutex);
  _impl->follow(scene);
  std::vector<std::shared_ptr<PhMaterial3dResource>> all;
  for (const Look &look : _impl->looks)
    if (look.users > 0)
      for (const auto &slot : look.materials)
        if (auto material = slot.lock())
          all.push_back(std::move(material));
  std::ranges::sort(all);
  const auto same = std::ranges::unique(all);
  all.erase(same.begin(), same.end());
  return all;
}