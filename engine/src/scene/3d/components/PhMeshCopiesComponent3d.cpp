#include "scene/3d/components/PhMeshCopiesComponent3d.hpp"

#include "core/PhHash.hpp"
#include "reflection/PhReflection.hpp"
#include "render/PhCopyPoses.hpp"
#include "render/PhDistanceField.hpp"
#include "render/PhMeshCopies.hpp"
#include "render/PhMeshDepth.hpp"
#include "render/PhMeshMotion.hpp"
#include "render/PhMeshSurfaceTable.hpp"
#include "render/PhPrimitiveBatch.hpp"
#include "resource/3d/PhCopyPlaces3dResource.hpp"
#include "resource/3d/PhMesh3dResource.hpp"
#include "resource/3d/PhPbrMaterial3dResource.hpp"
#include "resource/3d/PhPointCloudResource.hpp"
#include "resource/3d/PhSkin3dResource.hpp"
#include "resource/3d/PhSurfaceMaterial3dResource.hpp"
#include "scene/3d/PhCopyPoser3d.hpp"
#include "scene/3d/PhNode3d.hpp"
#include "scene/3d/PhPlacedMeshDraw3d.hpp"
#include "scene/3d/PhPoseBaker3d.hpp"
#include "scene/3d/PhScene3d.hpp"
#include "scene/3d/PhShownPoints3d.hpp"
#include "scene/3d/components/PhCopyEffectorComponent3d.hpp"
#include "scene/3d/components/PhMeshComponent3d.hpp"
#include "scene/3d/components/PhMeshModifierComponents3d.hpp"
#include "scene/3d/components/PhMeshRendererComponent3d.hpp"
#include "scene/3d/components/PhParticleComponent3d.hpp"
#include "scene/3d/components/PhSkinComponent3d.hpp"
#include "scene/3d/components/PhSolidComponent3d.hpp"
#include "scene/3d/components/PhSplineComponent3d.hpp"
#include "scene/3d/components/physics/PhCopyBodiesComponent3d.hpp"
#include "scene/PhSceneMeta.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <format>
#include <limits>
#include <numbers>
#include <optional>
#include <span>
#include <tuple>
#include <unordered_map>
#include <utility>

namespace {

const PhColor kGizmoColor{1.0f, 1.0f, 1.0f, 1.0f};
const PhColor kGizmoSelectedColor{1.0f, 0.6f, 0.1f, 1.0f};
// Of the mark at the node, where a click on a copy does not find it.
constexpr float kMarkerRadiusPx = 10.0f;

PhVector3f originOf(const PhMatrix4f &world) {
  return {world(0, 3), world(1, 3), world(2, 3)};
}

std::array<PhVector3f, 8> cornersOf(const PhAABB &box,
                                    const Eigen::Affine3f &placed) {
  std::array<PhVector3f, 8> corners;
  for (int i = 0; i < 8; ++i)
    corners[i] = PhVector3f(Eigen::Vector3f(
        placed * Eigen::Vector3f(i & 1 ? box.max.x() : box.min.x(),
                                 i & 2 ? box.max.y() : box.min.y(),
                                 i & 4 ? box.max.z() : box.min.z())));
  return corners;
}

PhAABB boundsOf(const PhAABB &box, const Eigen::Affine3f &placed) {
  PhAABB bounds;
  for (const PhVector3f &corner : cornersOf(box, placed))
    bounds.expand(corner);
  return bounds;
}

Eigen::Affine3f affine(const PhMatrix4f &matrix) {
  return Eigen::Affine3f(matrix.toEigen());
}

Eigen::Affine3f affine(const PhMeshCopy &copy) {
  Eigen::Affine3f placed = Eigen::Affine3f::Identity();
  for (int row = 0; row < 3; ++row)
    for (int column = 0; column < 4; ++column)
      placed.matrix()(row, column) = copy.rows[row * 4 + column];
  return placed;
}

bool isShown(const Eigen::Affine3f &copy) {
  return !copy.linear().isZero(0.0f);
}

// One of the settings, read and written as a property.
template <auto Member> auto read() {
  return [](const PhMeshCopiesComponent3d &copies) {
    return copies.settings().*Member;
  };
}
template <auto Member> auto write(const char *property) {
  return [property](PhMeshCopiesComponent3d &copies, const auto &value) {
    copies.change(Member, value, property);
  };
}

// What a node shows that copies stand on, held while they are placed.
struct Ground {
  PhMeshCopies::Source source;
  PhMesh3dResource::View surface;
  PhPointCloudResource::Draw points;
  PhAABB bounds; // in the world; none for particles, which only the GPU knows
  bool mirrored = false;
};

// One of the meshes that are copied, and what it is drawn with.
struct Piece {
  uint32_t shape = 0;
  std::shared_ptr<PhMesh3dResource> mesh;
  PhMatrix4f own = PhMatrix4f::Identity(); // from it to the copy
  // Null for what the component has: by its slots.
  const PhMeshRendererComponent3d *renderer = nullptr;
  // What each copy of it bends by; null for one that does not.
  std::shared_ptr<const PhBakedPoses> poses;
  const PhNode3d *top = nullptr; // the model it is of

  const PhAABB &box() const {
    return poses ? poses->bounds : mesh->localBounds();
  }
};

using Baked =
    std::unordered_map<const PhNode3d *, std::shared_ptr<const PhBakedPoses>>;

// The meshes in and under `node`, whose own space `toCopy` takes to the copy,
// those on one of `baked` as they are before they bend.
void collect(const PhNode3d &node, const Eigen::Affine3f &toCopy,
             uint32_t shape, const Baked &baked, std::vector<Piece> &pieces) {
  const auto *mesh = node.getComponent<PhMeshComponent3d>();
  // It belongs to its component, as it does for the renderer that draws it.
  if (const auto posed = baked.find(&node); mesh && posed != baked.end()) {
    auto bound = mesh->mesh().shared();
    if (!bound || !node.getEnabledComponent<PhSkinComponent3d>())
      bound = {std::shared_ptr<void>(), mesh->drawnMesh()};
    if (bound)
      pieces.push_back({shape, std::move(bound), posed->second->own,
                        node.getComponent<PhMeshRendererComponent3d>(),
                        posed->second});
  } else if (mesh) {
    if (auto *drawn = mesh->drawnMesh())
      pieces.push_back({shape,
                        {std::shared_ptr<void>(), drawn},
                        PhMatrix4f(Eigen::Matrix4f(toCopy.matrix())),
                        node.getComponent<PhMeshRendererComponent3d>(),
                        nullptr});
  }
  for (size_t i = 0; i < node.childCount(); ++i)
    if (const PhNode3d *child = node.getChild(i); child && child->isActive())
      collect(*child, toCopy * affine(child->transform().toMatrix()), shape,
              baked, pieces);
}

// What a model is like where nothing plays: another where it is another.
// `isStill` is while nothing but an edit moves it.
uint64_t restOf(const PhNode3d &node, bool isStill) {
  uint64_t rest = 0;
  PhHash::combine(rest, reinterpret_cast<uintptr_t>(&node));
  if (isStill)
    PhHash::combineFloats(rest, node.transform().toMatrix().data(), 16);
  if (const auto *mesh = node.getComponent<PhMeshComponent3d>()) {
    const auto bound = mesh->mesh();
    const auto *skin = node.getEnabledComponent<PhSkinComponent3d>();
    const auto joints = skin ? skin->usedSkin() : nullptr;
    PhHash::combine(rest, reinterpret_cast<uintptr_t>(bound.get()));
    PhHash::combine(rest, bound ? bound->version() : 0);
    PhHash::combine(rest, reinterpret_cast<uintptr_t>(joints.get()));
    if (skin && skin->isBound())
      PhHash::combine(rest,
                      reinterpret_cast<uintptr_t>(skin->restMesh().get()));
    if (!skin)
      if (const auto *drawn = mesh->drawnMesh())
        PhHash::combine(rest, drawn->vertexCount());
  }
  for (size_t i = 0; i < node.childCount(); ++i)
    if (const PhNode3d *child = node.getChild(i); child && child->isActive())
      PhHash::combine(rest, restOf(*child, isStill));
  return rest;
}

// Which each of a piece's copies is of all there are.
uint32_t numberOf(const PhMeshCopies &copies, size_t at) {
  return copies.numbers().empty() ? static_cast<uint32_t>(at)
                                  : copies.numbers()[at];
}

} // namespace

struct PhMeshCopiesComponent3d::Impl {
  const PhMeshCopiesComponent3d *self = nullptr;
  PhRef<PhMesh3dResource> mesh;
  PhRef<PhNode3d> shapes;
  std::vector<std::shared_ptr<PhSurfaceMaterial3dResource>> materials;
  std::shared_ptr<PhPbrMaterial3dResource> plain =
      std::make_shared<PhPbrMaterial3dResource>();
  PhMeshCopySettings settings;
  PhRef<PhNode3d> source;
  bool sourceColor = true;
  uint32_t effectorMask = 0xffffffffu;
  // Whether what they stand on turns them inside out.
  bool mirrored = false;
  // Whether some worked on them in the last step.
  bool affected = false;
  bool castShadows = true;
  std::shared_ptr<const PhMeshCopyData> data;
  PhRef<PhCopyPlaces3dResource> placement;
  PhStatus status;

  // Of each piece there was (pieces()), and which shape's that is.
  struct Drawn {
    uint32_t shape = 0;
    PhMeshCopies copies;
    PhCopyPoses poses;
    PhPlacementTrack motion;
    bool isMoving = false;

    PhMeshPlacements placements() const {
      PhMeshPlacements placements = copies.placements();
      poses.bendIn(placements);
      return placements;
    }
    // Both only ever count on.
    uint64_t version() const { return copies.version() + poses.version(); }
  };
  std::vector<std::unique_ptr<Drawn>> drawn;
  uint64_t drawnAnew = 0; // how often those were others
  uint32_t made = 0;      // how many copies there are of all of them together
  // Settings or data are others than the copies were made of.
  bool stale = true;
  std::shared_ptr<const PhMeshCopyData> madeOf;
  // What has each play animation (PhCopyPoser3d), and what that made of the
  // models that are copied.
  struct Model {
    const PhNode3d *top = nullptr;
    std::vector<PhCopyPoser3d::Clip> clips;
    uint64_t rest = 0;
    uint64_t placed = 0; // the same with where its nodes are
    bool operator==(const Model &) const = default;
  };
  std::vector<Model> models;
  std::vector<std::vector<PhPosedClip>> posedClips; // of each model
  Baked baked;
  PhCopyPosing posing = PhCopyPosing::None;
  void bake(const PhCopyPoser3d *poser);
  bool pose(const PhCopyPoser3d *poser, const std::vector<Piece> &pieces);
  PhMeshSurfaceTable table;
  // Counts the steps a source was bent in, whose buffers do not say.
  uint64_t bends = 0;
  // The spline they were last put along, in the world, and how the node turned
  // and sized them there.
  std::shared_ptr<const PhSplinePath3d> path;
  PhMatrix4f stand = PhMatrix4f::Identity();
  // What they fill, and where in it they stand.
  struct Filling {
    bool hasShape = false;
    std::shared_ptr<const PhDistanceField> field;
    PhAABB about; // the mesh before anything bent it, or a Solid's box
    PhVector3f spacing;
    int most = 0;
    // How large the source has its mesh, along each of its axes.
    Eigen::Vector3f sizes = Eigen::Vector3f::Zero();
    // Along those axes, as far apart as they are in the world.
    std::shared_ptr<const std::vector<PhVector3f>> places;
    float wider = 1.0f;
    PhMatrix4f frame = PhMatrix4f::Identity(); // from there to the world
  };
  Filling filling;
  PhDistanceFieldBaker baker;
  bool isMeasuring = false; // a Solid, when they were last placed
  bool isFinding() const { return baker.isBusy() || isMeasuring; }
  // The places they were last put in.
  std::shared_ptr<const std::vector<PhVector3f>> inside;
  // Where physics has them, in the world, when it does
  // (PhCopyBodiesComponent3d).
  std::shared_ptr<const std::vector<PhMeshCopy>> bodies;

  // places(), and what they were worked out from.
  Places places;
  struct From {
    PhMeshCopySettings settings;
    std::shared_ptr<const PhMeshCopyData> data;
    std::shared_ptr<const PhSplinePath3d> path;
    std::shared_ptr<const std::vector<PhVector3f>> inside;
    PhMatrix4f stand = PhMatrix4f::Identity();
    PhMatrix4f world = PhMatrix4f::Identity();
    uint32_t count = 0;
    uint32_t shapes = 0;
    bool operator==(const From &) const = default;
  };
  From placesFrom;

  // How far they reach: where the node is, or on a source out from it.
  struct Extent {
    PhAABB box;
    float reach = 0.0f;
    // For when they are turned and sized where they stand: the places alone,
    // how far the furthest is from what it stands on, and how far the largest
    // reaches from its own.
    PhAABB places;
    float furthest = 0.0f;
    float radius = 0.0f;
  };
  Extent extent;
  std::vector<std::tuple<std::shared_ptr<const PhMesh3d>, PhMatrix4f,
                         std::shared_ptr<const PhBakedPoses>>>
      extentOf;
  PhAABB bounds; // in the world

  PhSurfaceMaterial3dResource *materialAt(size_t slot) const {
    if (slot < materials.size() && materials[slot])
      return materials[slot].get();
    return !materials.empty() && materials.front() ? materials.front().get()
                                                   : plain.get();
  }
  size_t slots() const { return std::max<size_t>(materials.size(), 1); }
  PhSurfaceMaterial3dResource *materialAt(const Piece &piece,
                                          size_t slot) const {
    if (!piece.renderer)
      return materialAt(slot);
    const auto of = [&](uint32_t at) {
      auto material = piece.renderer->getLiveMaterialAt(at);
      if (!material)
        material = piece.renderer->getMaterialAt(at);
      return dynamic_cast<PhSurfaceMaterial3dResource *>(material.get());
    };
    auto *material = of(static_cast<uint32_t>(slot));
    if (!material && slot != 0)
      material = of(0);
    return material ? material : plain.get();
  }
  size_t slots(const Piece &piece) const {
    return piece.renderer
               ? std::max<size_t>(piece.renderer->materials().size(), 1)
               : slots();
  }
  // Every material they are drawn with, until `is` says so of one.
  template <typename F> bool anyMaterial(F &&is) const {
    if (!shapes && !isApart()) {
      for (size_t slot = 0; slot < slots(); ++slot)
        if (is(*materialAt(slot)))
          return true;
      return false;
    }
    for (const Piece &piece : pieces())
      for (size_t slot = 0; slot < slots(piece); ++slot)
        if (is(*materialAt(piece, slot)))
          return true;
    return false;
  }
  // Only the GPU knows where each of them is.
  bool isOutOfSight() const { return settings.isOnSource() || affected; }
  bool isOnSpline() const {
    return settings.layout == PhMeshCopyLayout::Spline;
  }
  bool isInVolume() const {
    return settings.layout == PhMeshCopyLayout::Volume;
  }
  bool isApart() const { return settings.layout == PhMeshCopyLayout::Pieces; }
  // Whose pieces they are.
  const PhNode3d *whole() const { return source ? source.get() : self->node(); }
  // Those as last looked at.
  using Apart = PhMeshModifierComponent3d::Pieces;
  std::shared_ptr<const Apart> apart;
  void takeApart() {
    const PhNode3d *owner = isApart() ? whole() : nullptr;
    apart = owner ? PhMeshModifierComponent3d::piecesOn(*owner) : nullptr;
  }
  // The places they are given one by one: inside of what they fill, or of the
  // pieces.
  std::shared_ptr<const std::vector<PhVector3f>> givenPlaces() const {
    if (!isApart())
      return filling.places;
    return apart ? std::shared_ptr<const std::vector<PhVector3f>>(
                       apart, &apart->places)
                 : nullptr;
  }
  // Which of so many shapes each is: a piece its own, unless the data says.
  uint32_t shapeOf(uint32_t i, uint32_t shapes,
                   const PhMeshCopyData &data) const {
    return apart && data.shapes.empty() && i < apart->shapeOf.size()
               ? apart->shapeOf[i]
               : settings.shapeOf(i, shapes, data);
  }
  // What each has of its own; null for nothing.
  std::shared_ptr<const PhMeshCopyData> given() const {
    if (data || settings.layout != PhMeshCopyLayout::Given)
      return data;
    const PhCopyPlaces3dResource *places = placement.get();
    return places ? places->data() : nullptr;
  }
  // From the space the settings place them in to the world.
  PhMatrix4f settingsFrame(const PhNode3d &node) const {
    return isOnSpline()   ? PhMatrix4f::Identity()
           : isInVolume() ? filling.frame
           : isApart()    ? whole()->worldMatrix()
                          : node.worldMatrix();
  }
  // From the space `copies` are placed in to the world.
  PhMatrix4f frame(const PhNode3d &node) const {
    return bodies ? PhMatrix4f::Identity() : settingsFrame(node);
  }

  // What is copied: the mesh chosen, or what the Mesh beside it draws, with all
  // that is done to it there. That one belongs to its component, as it does for
  // the renderer that draws it.
  std::shared_ptr<PhMesh3dResource> shape() const {
    if (mesh)
      return mesh.shared();
    const PhNode3d *owner = self->node();
    const auto *beside =
        owner ? owner->getComponent<PhMeshComponent3d>() : nullptr;
    return {std::shared_ptr<void>(), beside ? beside->drawnMesh() : nullptr};
  }
  // All that is copied, shape by shape. Looked up each time: nodes come and go.
  std::vector<Piece> pieces() const {
    std::vector<Piece> pieces;
    if (isApart()) {
      if (apart && whole()) {
        const auto *renderer =
            whole()->getComponent<PhMeshRendererComponent3d>();
        for (const auto &mesh : apart->shapes)
          pieces.push_back({static_cast<uint32_t>(pieces.size()), mesh,
                            PhMatrix4f::Identity(), renderer});
      }
      return pieces;
    }
    const PhNode3d *group = shapes.get();
    if (!group) {
      if (auto mesh = shape())
        pieces.push_back({0, std::move(mesh)});
      return pieces;
    }
    // Where a child is does not matter, how it is turned and sized does.
    const auto turned = [](const PhNode3d &node) {
      Eigen::Affine3f local = affine(node.transform().toMatrix());
      local.translation().setZero();
      return local;
    };
    uint32_t next = 0;
    for (size_t i = 0; i < group->childCount(); ++i) {
      const PhNode3d *child = group->getChild(i);
      if (!child || !child->isActive())
        continue;
      const size_t before = pieces.size();
      collect(*child, turned(*child), next, baked, pieces);
      for (size_t at = before; at < pieces.size(); ++at)
        pieces[at].top = child;
      next += pieces.size() > before ? 1 : 0;
    }
    if (pieces.empty()) {
      collect(*group, turned(*group), 0, baked, pieces);
      for (Piece &piece : pieces)
        piece.top = group;
    }
    return pieces;
  }
  static uint32_t shapesIn(const std::vector<Piece> &pieces) {
    return pieces.empty() ? 0 : pieces.back().shape + 1;
  }
  // The pieces as they were placed; none when they are others by now.
  std::vector<Piece> placedPieces() const {
    auto found = pieces();
    if (!std::ranges::equal(found, drawn, {}, &Piece::shape,
                            [](const auto &each) { return each->shape; }))
      found.clear();
    return found;
  }
  bool isAnyPlaced() const {
    return std::ranges::any_of(drawn, [](const auto &each) {
      return bool(each->copies.placements());
    });
  }
  // One piece of each shape, by its number among all of them.
  template <typename F> void eachShape(F &&use) const {
    for (size_t i = 0; i < drawn.size(); ++i)
      if (i == 0 || drawn[i]->shape != drawn[i - 1]->shape)
        use(*drawn[i]);
  }
  void share(std::vector<PhMeshCopy> all, uint32_t shapes,
             const PhMeshCopyData &data);
  // The spline they stand along; none for one without a length.
  std::shared_ptr<const PhSplinePath3d> along() const {
    const PhSplineComponent3d *spline =
        isOnSpline() ? PhSplineComponent3d::on(source.get()) : nullptr;
    auto path = spline ? spline->path() : nullptr;
    return path && path->isValid() ? path : nullptr;
  }
  // How the node turns and sizes them there, on a spline or in a volume: where
  // it is does not matter.
  PhMatrix4f standOf(const PhNode3d &node) const {
    PhMatrix4f stand = PhMatrix4f::Identity();
    if (!isOnSpline() && !isInVolume())
      return stand;
    auto turned = stand.toEigen().topLeftCorner<3, 3>();
    turned = node.worldMatrix().toEigen().topLeftCorner<3, 3>();
    // Not turned with what they fill, though their places are.
    if (isInVolume() && !settings.align)
      turned = (affine(filling.frame).linear().inverse() * turned).eval();
    return stand;
  }
  void fill();
  std::optional<Ground> ground();
  // Where they have been of late: on springs they may still be there.
  struct Wake {
    PhAABB now, before;
    double since = 0.0;
  };
  Wake wake;
  PhAABB withWake(const PhAABB &bounds,
                  const std::vector<PhMeshCopies::Effector> &effectors);
  void measure(const std::vector<Piece> &pieces);
  PhAABB boundsWith(const std::vector<PhMeshCopies::Effector> &effectors,
                    const PhMatrix4f &world, const Ground *ground) const;
};

// What the source shows; nothing without one that shows what the layout wants.
std::optional<Ground> PhMeshCopiesComponent3d::Impl::ground() {
  using Kind = PhMeshCopies::Source::Kind;
  PhNode3d *owner = source.get();
  if (!owner)
    return std::nullopt;
  Ground ground;
  PhMeshCopies::Source &from = ground.source;
  from.matrix = owner->worldMatrix();
  from.colored = sourceColor;
  from.upright = settings.align;
  from.seed = static_cast<uint32_t>(settings.seed);
  if (settings.layout == PhMeshCopyLayout::Surface) {
    auto *shape = owner->getComponent<PhMeshComponent3d>();
    if (!shape)
      return std::nullopt;
    // The surface as it rests, where a skin or blend shapes move the same
    // vertices; a soft body's is its own.
    auto *drawn = shape->renderMesh();
    auto *rest = shape->mesh().get();
    if (!drawn)
      return std::nullopt;
    const bool bent = rest != drawn;
    ground.surface = drawn->view();
    if (!rest || rest->vertexCount() != drawn->vertexCount())
      rest = drawn;
    if (!ground.surface || !table.update(rest->mesh()))
      return std::nullopt;
    from.kind = Kind::Mesh;
    from.vertices = ground.surface.vertexBuffer();
    from.vertexLayout = ground.surface.vertexLayout();
    from.triangles = table.buffer();
    from.count = table.triangleCount();
    from.version = drawn->version();
    if (bent)
      PhHash::combine(from.version, ++bends);
    if (const PhAABB &box = drawn->localBounds(); box.isValid())
      ground.bounds = boundsOf(box, affine(from.matrix));
  } else if (settings.layout == PhMeshCopyLayout::Particles) {
    auto *sent = owner->getEnabledComponent<PhParticleComponent3d>();
    const PhParticleSystem *system = sent ? sent->placed() : nullptr;
    if (!system)
      return std::nullopt;
    const PhMeshPlacements placed = system->placements();
    const PhParticleSystem::Slots slots = system->slots();
    from.kind = Kind::Particles;
    from.particles = placed.buffer;
    from.oldest = slots.oldest;
    from.alive = placed.count;
    from.count = slots.count;
    from.version = system->placementsVersion();
    from.stride = settings.pointStride(from.count);
    ground.mirrored =
        settings.align && sent->modelMatrix().determinant() < 0.0f;
  } else {
    const auto [cloud, toWorld] = PhShownPoints3d::of(*owner);
    if (!cloud)
      return std::nullopt;
    from.matrix = toWorld;
    ground.points = cloud->takeDraw();
    from.kind = Kind::Points;
    from.points = ground.points.buffer.get();
    from.layout = ground.points.layout;
    from.count = ground.points.count;
    from.version = cloud->version();
    from.stride = settings.pointStride(from.count);
    if (const PhAABB &box = ground.points.bounds; box.isValid())
      ground.bounds = boundsOf(box, affine(from.matrix));
  }
  return ground;
}

// Finds the places inside of what the source shows; keeps those there are while
// nothing about them is another.
void PhMeshCopiesComponent3d::Impl::fill() {
  const PhNode3d *owner = isInVolume() ? source.get() : nullptr;
  const auto *shape =
      owner ? owner->getComponent<PhMeshComponent3d>() : nullptr;
  const PhMesh3dResource *drawn = shape ? shape->drawnMesh() : nullptr;
  auto field = baker.of(drawn ? drawn->mesh() : nullptr);
  const auto *solid =
      owner && !shape ? owner->getComponent<PhSolidComponent3d>() : nullptr;
  PhSolidComponent3d::Measured measured;
  if (solid) {
    measured = solid->measured();
    field = measured.field;
  }
  isMeasuring = solid && solid->isMeasuring();
  if (!field) {
    filling = {};
    filling.hasShape = drawn != nullptr || isMeasuring;
    return;
  }
  Filling &f = filling;
  f.hasShape = true;
  // Those of a Solid are in metres.
  const auto world = affine(solid ? measured.frame : owner->worldMatrix());
  Eigen::Vector3f sizes = world.linear().colwise().norm().transpose();
  // Not others for each rounding.
  if (sizes.isApprox(f.sizes, 1e-4f))
    sizes = f.sizes;
  if (!sizes.allFinite() || !(sizes.minCoeff() > 1e-6f)) {
    f = {};
    f.hasShape = true;
    return;
  }
  Eigen::Affine3f frame = world;
  frame.linear() *= sizes.cwiseInverse().asDiagonal();
  f.frame = PhMatrix4f(Eigen::Matrix4f(frame.matrix()));
  // By the mesh before a skin or blend shapes move it: else the grid would
  // go to and fro with every limb.
  PhAABB about;
  if (solid) {
    about.expand(PhVector3f(-measured.half));
    about.expand(measured.half);
  } else {
    const PhMesh3dResource *rest = shape->mesh().get();
    about = (rest ? rest : drawn)->localBounds();
  }
  const int most = std::clamp(settings.maxCopies, 1, settings.MostCopies);
  if (f.places && f.field == field && f.sizes == sizes &&
      f.spacing == settings.spacing && f.most == most &&
      f.about.min == about.min && f.about.max == about.max)
    return;
  f.field = field;
  f.sizes = sizes;
  f.spacing = settings.spacing;
  f.most = most;
  f.about = about;
  auto inside =
      field->fill(PhVector3f(Eigen::Vector3f(
                      settings.spacing.toEigen().cwiseQuotient(sizes))),
                  about, static_cast<size_t>(most));
  for (PhVector3f &place : inside.places)
    place = place.cwiseProduct(PhVector3f(sizes));
  f.places =
      std::make_shared<const std::vector<PhVector3f>>(std::move(inside.places));
  f.wider = inside.wider;
}

// Takes what each model goes through in the clips it is to play; keeps that
// while nothing about it is another.
void PhMeshCopiesComponent3d::Impl::bake(const PhCopyPoser3d *poser) {
  const PhNode3d *group = poser && !isApart() ? shapes.get() : nullptr;
  const auto hasClips = [](const Model &model) {
    return std::ranges::any_of(model.clips,
                               [](const auto &clip) { return bool(clip); });
  };
  std::vector<Model> wanted;
  const PhScene *scene = self->node() ? self->node()->scene() : nullptr;
  const bool isStill =
      !scene || scene->sceneState() == PhScene::SceneState::Stopped;
  const auto add = [&](const PhNode3d &top) {
    const auto own = PhPoseBaker3d::clipsOn(top);
    Model model{&top, poser->clipsFor(own), restOf(top, false)};
    // While it plays it may be moved by what it plays itself: it stays as it
    // was taken.
    const auto known = std::ranges::find(models, &top, &Model::top);
    model.placed =
        isStill || known == models.end() ? restOf(top, true) : known->placed;
    wanted.push_back(std::move(model));
  };
  if (group) {
    for (size_t i = 0; i < group->childCount(); ++i)
      if (const PhNode3d *child = group->getChild(i);
          child && child->isActive())
        add(*child);
    if (wanted.empty() || pieces().empty())
      add(*group);
  }
  if (wanted != models) {
    models = std::move(wanted);
    baked.clear();
    posedClips.clear();
    for (const Model &model : models) {
      posedClips.emplace_back();
      if (!hasClips(model))
        continue;
      const PhPoseBaker3d baker(*model.top, model.clips);
      posedClips.back() = baker.clips();
      const auto each = [&](const auto &next, const PhNode3d &node) -> void {
        if (auto poses = baker.bake(node))
          baked.emplace(&node, std::move(poses));
        for (size_t i = 0; i < node.childCount(); ++i)
          if (const PhNode3d *child = node.getChild(i))
            next(next, *child);
      };
      each(each, *model.top);
    }
  }
  posing = !poser                                   ? PhCopyPosing::None
           : !group                                 ? PhCopyPosing::NoModel
           : std::ranges::none_of(models, hasClips) ? PhCopyPosing::NoClips
           : baked.empty()                          ? PhCopyPosing::NothingMoves
                                                    : PhCopyPosing::Posed;
}

// Bends those that are placed.
bool PhMeshCopiesComponent3d::Impl::pose(const PhCopyPoser3d *poser,
                                         const std::vector<Piece> &pieces) {
  bool isDone = true;
  // The pieces of a shape have the same copies.
  std::vector<PhPoseMix> mixes;
  const Drawn *mixed = nullptr;
  for (size_t i = 0; i < pieces.size(); ++i) {
    Drawn &each = *drawn[i];
    const uint32_t count =
        poser && pieces[i].poses ? each.copies.placements().count : 0;
    if (count == 0) {
      each.poses.pose(nullptr, {});
      continue;
    }
    if (!mixed || mixed->shape != each.shape) {
      const auto model = std::ranges::find(models, pieces[i].top, &Model::top);
      const auto &clips = posedClips[size_t(model - models.begin())];
      mixes.clear();
      mixes.reserve(count);
      for (uint32_t copy = 0; copy < count; ++copy)
        mixes.push_back(poser->mixOf(each.copies.numberOf(copy), clips));
      mixed = &each;
    }
    isDone = each.poses.pose(pieces[i].poses, mixes) && isDone;
  }
  return isDone;
}

// Gives each piece the copies of its shape.
void PhMeshCopiesComponent3d::Impl::share(std::vector<PhMeshCopy> all,
                                          uint32_t shapes,
                                          const PhMeshCopyData &data) {
  made = static_cast<uint32_t>(all.size());
  if (shapes < 2) {
    for (size_t i = 0; i < drawn.size(); ++i)
      drawn[i]->copies.setCopies(i + 1 < drawn.size() ? all : std::move(all));
    return;
  }
  std::vector<std::vector<PhMeshCopy>> copies(shapes);
  std::vector<std::vector<uint32_t>> numbers(shapes);
  for (uint32_t i = 0; i < made; ++i) {
    const uint32_t shape = shapeOf(i, shapes, data);
    copies[shape].push_back(all[i]);
    numbers[shape].push_back(i);
  }
  for (const auto &each : drawn)
    each->copies.setCopies(copies[each->shape], numbers[each->shape]);
}

// How far the copies reach, each as large as its shape is.
void PhMeshCopiesComponent3d::Impl::measure(const std::vector<Piece> &pieces) {
  extent = {};
  std::vector<PhAABB> boxes(shapesIn(pieces));
  for (const Piece &piece : pieces)
    if (const PhAABB &box = piece.box(); box.isValid()) {
      const PhAABB in = boundsOf(box, affine(piece.own));
      boxes[piece.shape].expand(in.min);
      boxes[piece.shape].expand(in.max);
    }
  eachShape([&](const Drawn &shown) {
    const PhAABB &box = boxes[shown.shape];
    if (!box.isValid())
      return;
    const Eigen::Vector3f center =
        (box.min.toEigen() + box.max.toEigen()) * 0.5f;
    const Eigen::Vector3f half = (box.max.toEigen() - box.min.toEigen()) * 0.5f;
    for (const PhMeshCopy &each : shown.copies.copies()) {
      const Eigen::Affine3f copy = affine(each);
      if (!isShown(copy))
        continue;
      const Eigen::Vector3f at = copy * center;
      const Eigen::Vector3f out = copy.linear().cwiseAbs() * half;
      const Eigen::Vector3f place = copy.translation();
      extent.places.expand(PhVector3f(place));
      extent.furthest = std::max(extent.furthest, place.norm());
      extent.radius =
          std::max(extent.radius, ((at - place).cwiseAbs() + out).norm());
      if (settings.isOnSource()) {
        extent.reach = std::max(extent.reach, (at.cwiseAbs() + out).norm());
      } else {
        extent.box.expand(PhVector3f(Eigen::Vector3f(at - out)));
        extent.box.expand(PhVector3f(Eigen::Vector3f(at + out)));
      }
    }
  });
}

// Where they can be once `effectors` have been at them, in the world.
PhAABB PhMeshCopiesComponent3d::Impl::boundsWith(
    const std::vector<PhMeshCopies::Effector> &effectors,
    const PhMatrix4f &world, const Ground *ground) const {
  float moved = 0.0f, larger = 1.0f;
  for (const auto &each : effectors) {
    moved += each.effector.farthest();
    larger *= each.effector.largest();
  }
  const Eigen::Matrix3f linear = affine(world).linear();
  const float node = linear.operatorNorm();
  // Stretched one way more than another their axes may be askew, and turned or
  // sized by those they reach further: at most as far as three all one way do.
  const Eigen::Vector3f sizes = linear.jacobiSvd().singularValues();
  PhAABB places;
  float reach = extent.radius * larger * node;
  if (ground || isOnSpline() || isInVolume() || sizes.z() < sizes.x() * 0.999f)
    reach *= std::numbers::sqrt3_v<float>;
  if (!ground) {
    if (extent.places.isValid())
      places = boundsOf(extent.places, affine(world));
  } else {
    places = ground->bounds;
    reach = (extent.furthest * node + reach) *
            std::max(ground->points.largest, 1.0f);
  }
  PhAABB bounds;
  reach += moved;
  if (!places.isValid() || !std::isfinite(reach))
    return bounds;
  const PhVector3f out(reach, reach, reach);
  bounds.expand(places.min - out);
  bounds.expand(places.max + out);
  return bounds;
}

// `bounds`, where they should be, and as far beyond where they were as springs
// among `effectors` may have them swing.
PhAABB PhMeshCopiesComponent3d::Impl::withWake(
    const PhAABB &bounds,
    const std::vector<PhMeshCopies::Effector> &effectors) {
  double settles = 0.0, time = 0.0;
  float swings = 0.0f, moved = 0.0f, larger = 1.0f;
  for (const auto &each : effectors) {
    moved += each.effector.farthest();
    larger *= each.effector.largest();
    if (each.effector.kind != PhCopyEffectorKind::Spring)
      continue;
    settles = std::max(settles, each.effector.settles());
    swings = std::max(swings, each.effector.overshoot());
    time = each.time;
  }
  if (settles == 0.0 || !bounds.isValid()) {
    wake = {};
    return bounds;
  }
  const auto join = [](PhAABB &to, const PhAABB &with) {
    if (with.isValid()) {
      to.expand(with.min);
      to.expand(with.max);
    }
  };
  // Forgotten after once to twice as long as they take to come to rest.
  if (!wake.now.isValid() || time < wake.since)
    wake = {bounds, {}, time};
  else if (time - wake.since > std::min(settles, 60.0))
    wake = {bounds, wake.now, time};
  join(wake.now, bounds);
  PhAABB all = wake.now;
  join(all, wake.before);
  const float far = ((all.max - all.min) - (bounds.max - bounds.min)).norm();
  const float reach =
      swings * (far + 2.0f * moved +
                (larger - 1.0f) / larger * (bounds.max - bounds.min).norm());
  if (!std::isfinite(reach))
    return bounds;
  const PhVector3f out(reach, reach, reach);
  PhAABB wide;
  wide.expand(all.min - out);
  wide.expand(all.max + out);
  return wide;
}

PhMeshCopiesComponent3d::PhMeshCopiesComponent3d()
    : _impl(std::make_unique<Impl>()) {
  _impl->self = this;
  _impl->status.setOwner(this);
}
PhMeshCopiesComponent3d::~PhMeshCopiesComponent3d() = default;

PhRef<PhMesh3dResource> PhMeshCopiesComponent3d::mesh() const {
  return _impl->mesh;
}
void PhMeshCopiesComponent3d::setMesh(PhRef<PhMesh3dResource> mesh) {
  if (_impl->mesh.shared() == mesh.shared())
    return;
  _impl->mesh = std::move(mesh);
  notifyPropertyChanged("mesh");
}

std::vector<std::shared_ptr<PhSurfaceMaterial3dResource>>
PhMeshCopiesComponent3d::materials() const {
  return _impl->materials;
}
void PhMeshCopiesComponent3d::setMaterials(
    std::vector<std::shared_ptr<PhSurfaceMaterial3dResource>> materials) {
  if (_impl->materials == materials)
    return;
  _impl->materials = std::move(materials);
  notifyPropertyChanged("materials");
}

PhRef<PhNode3d> PhMeshCopiesComponent3d::shapes() const {
  return _impl->shapes;
}
void PhMeshCopiesComponent3d::setShapes(PhRef<PhNode3d> shapes) {
  if (_impl->shapes.get() == shapes.get())
    return;
  _impl->shapes = std::move(shapes);
  notifyPropertyChanged("shapes");
}

const PhMeshCopySettings &PhMeshCopiesComponent3d::settings() const {
  return _impl->settings;
}
PhMeshCopySettings &PhMeshCopiesComponent3d::settingsToChange() {
  _impl->stale = true;
  return _impl->settings;
}

PhRef<PhNode3d> PhMeshCopiesComponent3d::source() const {
  return _impl->source;
}
void PhMeshCopiesComponent3d::setSource(PhRef<PhNode3d> source) {
  if (_impl->source.get() == source.get())
    return;
  _impl->source = std::move(source);
  notifyPropertyChanged("source");
}

bool PhMeshCopiesComponent3d::sourceColor() const { return _impl->sourceColor; }
void PhMeshCopiesComponent3d::setSourceColor(bool take) {
  if (_impl->sourceColor == take)
    return;
  _impl->sourceColor = take;
  notifyPropertyChanged("sourceColor");
}

uint32_t PhMeshCopiesComponent3d::effectorMask() const {
  return _impl->effectorMask;
}
void PhMeshCopiesComponent3d::setEffectorMask(uint32_t mask) {
  if (_impl->effectorMask == mask)
    return;
  _impl->effectorMask = mask;
  notifyPropertyChanged("effectorMask");
}

bool PhMeshCopiesComponent3d::castShadows() const { return _impl->castShadows; }
void PhMeshCopiesComponent3d::setCastShadows(bool cast) {
  if (_impl->castShadows == cast)
    return;
  _impl->castShadows = cast;
  notifyPropertyChanged("castShadows");
}

PhRef<PhCopyPlaces3dResource> PhMeshCopiesComponent3d::placement() const {
  return _impl->placement;
}
void PhMeshCopiesComponent3d::setPlacement(
    PhRef<PhCopyPlaces3dResource> placement) {
  if (_impl->placement.shared() == placement.shared())
    return;
  _impl->placement = std::move(placement);
  notifyPropertyChanged("placement");
}

void PhMeshCopiesComponent3d::setData(
    std::shared_ptr<const PhMeshCopyData> data) {
  if (_impl->data == data)
    return;
  _impl->data = std::move(data);
  _impl->stale = true;
}
std::shared_ptr<const PhMeshCopyData> PhMeshCopiesComponent3d::data() const {
  return _impl->data;
}

const PhMeshCopiesComponent3d::Places &PhMeshCopiesComponent3d::places() const {
  Impl &d = *_impl;
  const PhNode3d *owner = node();
  static const PhMeshCopyData kNone;
  const auto given = d.given();
  const PhMeshCopyData &data = given ? *given : kNone;
  d.takeApart();
  d.fill();
  Impl::From from{d.settings, given, d.along(), d.givenPlaces()};
  const bool areKnown = owner && !d.settings.isOnSource();
  if (owner) {
    from.world = d.settingsFrame(*owner);
    from.stand = d.standOf(*owner);
  }
  from.shapes = Impl::shapesIn(d.pieces());
  if (areKnown && from.shapes > 0 && (!d.isOnSpline() || from.path))
    from.count =
        d.settings.copies(from.inside ? from.inside->size() : 0, data.count());
  if (d.places.version != 0 && d.places.areKnown == areKnown &&
      d.placesFrom == from)
    return d.places;
  ++d.places.version;
  d.places.areKnown = areKnown;
  d.places.copies.clear();
  d.places.shapes.clear();
  if (from.count > 0) {
    d.places.copies = d.settings.place(from.count, data, from.path.get(),
                                       from.stand, from.inside.get());
    if (from.shapes > 1)
      for (uint32_t i = 0; i < from.count; ++i)
        d.places.shapes.push_back(d.shapeOf(i, from.shapes, data));
    if (!d.isOnSpline()) {
      const Eigen::Affine3f world = affine(from.world);
      for (PhMeshCopy &copy : d.places.copies) {
        const Eigen::Affine3f placed = world * affine(copy);
        for (int row = 0; row < 3; ++row)
          for (int column = 0; column < 4; ++column)
            copy.rows[row * 4 + column] = placed.matrix()(row, column);
      }
    }
  }
  d.placesFrom = std::move(from);
  return d.places;
}
std::vector<std::vector<PhMeshCopiesComponent3d::Part>>
PhMeshCopiesComponent3d::copiedShapes() const {
  std::vector<std::vector<Part>> shapes;
  _impl->takeApart();
  for (Piece &piece : _impl->pieces()) {
    shapes.resize(piece.shape + 1);
    Part part{std::move(piece.mesh), piece.own, {}};
    if (piece.renderer)
      part.materials = piece.renderer->materials();
    else
      part.materials.assign(_impl->materials.begin(), _impl->materials.end());
    shapes.back().push_back(std::move(part));
  }
  return shapes;
}

int PhMeshCopiesComponent3d::copyCount() const {
  uint32_t count = 0;
  _impl->eachShape([&](const Impl::Drawn &shown) {
    count += shown.copies.placements().count;
  });
  return static_cast<int>(count);
}
PhCopyPosing PhMeshCopiesComponent3d::posing() const { return _impl->posing; }
std::vector<PhPosedClip> PhMeshCopiesComponent3d::posedClips() const {
  const auto found = std::ranges::find_if(
      _impl->posedClips, [](const auto &clips) { return !clips.empty(); });
  return found == _impl->posedClips.end() ? std::vector<PhPosedClip>() : *found;
}
PhDiagnostic PhMeshCopiesComponent3d::status() const {
  return _impl->status.get();
}
std::vector<PhMeshCopy> PhMeshCopiesComponent3d::readCopies() const {
  std::vector<std::pair<uint32_t, PhMeshCopy>> all;
  _impl->eachShape([&](const Impl::Drawn &shown) {
    const auto read = shown.copies.read();
    for (size_t i = 0; i < read.size(); ++i)
      all.emplace_back(shown.copies.numberOf(i), read[i]);
  });
  std::ranges::sort(all, {}, &std::pair<uint32_t, PhMeshCopy>::first);
  std::vector<PhMeshCopy> copies;
  for (const auto &[number, copy] : all)
    copies.push_back(copy);
  return copies;
}

void PhMeshCopiesComponent3d::eachDrawn(
    const std::function<void(const DrawnPart &)> &use) const {
  const auto pieces = _impl->placedPieces();
  for (size_t i = 0; i < pieces.size(); ++i)
    use({*pieces[i].mesh, _impl->drawn[i]->placements(),
         [&](uint32_t slot) -> const PhMaterial3dResource * {
           return _impl->materialAt(pieces[i], slot);
         },
         pieces[i].poses ? &_impl->drawn[i]->poses : nullptr});
}

bool PhMeshCopiesComponent3d::hasLiveContent() const {
  // Until what they fill is worked out, there is nothing to see of them; and
  // springs swing on by themselves.
  return _impl->isFinding() ||
         std::ranges::any_of(
             _impl->drawn,
             [](const auto &each) { return each->copies.isSettling(); }) ||
         _impl->anyMaterial(
             [](const auto &material) { return material.hasLiveTexture(); });
}

void PhMeshCopiesComponent3d::onUpdateContent() {
  PhComponent3d::onUpdateContent();
  _impl->anyMaterial([](auto &material) {
    material.updateTextures();
    return false;
  });
}

// Here, where everything has moved: a source, the node, the bones in it.
void PhMeshCopiesComponent3d::lateUpdateContent() {
  Impl &d = *_impl;
  PhNode3d *owner = node();
  if (!owner)
    return;
  d.takeApart();
  const bool onSource = d.settings.isOnSource();
  // One that walks them is over one that only has them play.
  const PhCopyPoser3d *poser = nullptr;
  for (const PhComponent3d *component : owner->eachComponent())
    if (const auto *one = component->isEnabled()
                              ? dynamic_cast<const PhCopyPoser3d *>(component)
                              : nullptr;
        one && (!poser || one->moved()))
      poser = one;
  d.bake(poser);
  const std::vector<Piece> pieces = d.pieces();
  const uint32_t shapes = Impl::shapesIn(pieces);
  if (!std::ranges::equal(pieces, d.drawn, {}, &Piece::shape,
                          [](const auto &each) { return each->shape; })) {
    d.drawn.clear();
    ++d.drawnAnew;
    for (const Piece &piece : pieces) {
      d.drawn.push_back(std::make_unique<Impl::Drawn>());
      d.drawn.back()->shape = piece.shape;
    }
    d.stale = true;
  }
  std::optional<Ground> ground;
  if (shapes > 0 && onSource)
    ground = d.ground();
  d.fill();
  const auto inside = d.givenPlaces();
  d.mirrored = ground
                   ? ground->mirrored
                   : d.isInVolume() && d.settings.align &&
                         affine(d.filling.frame).linear().determinant() < 0.0f;
  // Turned and sized as the whole is, and not as this node.
  if (d.isApart())
    d.mirrored = (d.whole()->worldMatrix().determinant() < 0.0f) !=
                 (owner->worldMatrix().determinant() < 0.0f);
  // Along a spline they are put in the world here, by the CPU.
  const bool onSpline = d.isOnSpline();
  const auto path = d.along();
  const PhMatrix4f stand = d.standOf(*owner);
  if (d.path != path || d.stand != stand || d.inside != inside)
    d.stale = true;
  d.path = path;
  d.stand = stand;
  d.inside = inside;
  static const PhMeshCopyData kNone;
  auto given = d.given();
  const PhMeshCopyData &data = given ? *given : kNone;
  if (d.madeOf != given) {
    d.madeOf = given;
    d.stale = true;
  }
  const auto *simulated = owner->getEnabledComponent<PhCopyBodiesComponent3d>();
  auto bodies = simulated && !onSource ? simulated->drawn() : nullptr;
  if (!bodies && poser && !onSource)
    bodies = poser->moved();
  if (d.bodies != bodies) {
    d.bodies = std::move(bodies);
    d.stale = true;
  }
  const uint32_t count =
      shapes == 0 || (onSource && !ground) || (onSpline && !path) ? 0
      : d.bodies ? static_cast<uint32_t>(d.bodies->size())
                 : d.settings.copies(ground   ? ground->source.count
                                     : inside ? inside->size()
                                              : 0,
                                     data.count());

  // How one stands in its place on a source does not hang on how many there
  // are, so a cloud that grows and shrinks makes them anew only now and then.
  bool remade = false;
  if (count > 0 && (d.stale || (onSource ? d.made < count : d.made != count))) {
    d.share(d.bodies
                ? *d.bodies
                : d.settings.place(
                      onSource
                          ? std::min<uint32_t>(std::bit_ceil(count),
                                               PhMeshCopySettings::MostCopies)
                          : count,
                      data, path.get(), d.stand, inside.get()),
            shapes, data);
    d.stale = false;
    remade = true;
  }
  const PhMatrix4f world = d.frame(*owner);
  std::vector<PhMeshCopies::Effector> effectors;
  if (count > 0)
    effectors = PhCopyEffectorComponent3d::reaching(*owner, d.effectorMask);
  d.affected = !effectors.empty();
  bool placed = true;
  for (size_t i = 0; i < pieces.size(); ++i) {
    PhMeshCopies &copies = d.drawn[i]->copies;
    const auto &numbers = copies.numbers();
    const auto own = static_cast<uint32_t>(
        shapes < 2
            ? count
            : std::ranges::lower_bound(numbers, count) - numbers.begin());
    placed &= copies.place(world, own,
                           ground ? ground->source : PhMeshCopies::Source(),
                           effectors, pieces[i].own);
  }
  if (!d.pose(poser, pieces))
    d.posing = PhCopyPosing::Failed;

  d.bounds = {};
  if (count > 0) {
    // By the geometry rather than its resource: a primitive's is replaced.
    decltype(d.extentOf) geometry;
    for (const Piece &piece : pieces)
      geometry.emplace_back(piece.mesh->mesh(), piece.own, piece.poses);
    if (remade || d.extentOf != geometry) {
      d.extentOf = std::move(geometry);
      d.measure(pieces);
    }
    if (d.affected) {
      d.bounds = d.withWake(
          d.boundsWith(effectors, world, ground ? &*ground : nullptr),
          effectors);
    } else if (!ground) {
      if (d.extent.box.isValid())
        d.bounds = boundsOf(d.extent.box, affine(world));
    } else if (ground->bounds.isValid()) {
      const float reach = d.extent.reach *
                          affine(world).linear().operatorNorm() *
                          std::max(ground->points.largest, 1.0f);
      const PhVector3f out(reach, reach, reach);
      d.bounds.expand(ground->bounds.min - out);
      d.bounds.expand(ground->bounds.max + out);
    }
  }

  if (shapes == 0 && d.isApart())
    d.status.warning(
        PhMeshModifierComponent3d::hasPieces(*d.whole())
            ? "There is nothing to be seen of what they are pieces of."
            : "Choose the node with the Text 3D or the Fracture, or add this "
              "beside one.");
  else if (shapes == 0 && d.shapes)
    d.status.warning("There is no mesh under the node with the shapes.");
  else if (shapes == 0)
    d.status.info("Choose the mesh to copy, or add a Mesh beside it.");
  else if (!placed)
    d.status.error("The GPU could not place the copies.");
  else if (onSource && !d.source)
    d.status.info(d.settings.layout == PhMeshCopyLayout::Surface
                      ? "Choose the node with the mesh to stand them on."
                  : d.settings.layout == PhMeshCopyLayout::Particles
                      ? "Choose the node that sends out the particles to stand "
                        "them on."
                      : "Choose the node with the point cloud or the sensor to "
                        "stand them on.");
  else if (onSource && !ground)
    d.status.warning(d.settings.layout == PhMeshCopyLayout::Surface
                         ? "The source shows no mesh with a surface."
                     : d.settings.layout == PhMeshCopyLayout::Particles
                         ? "The source is not shown, or sends out no particles."
                         : "The source shows no point cloud.");
  else if (onSpline && !d.source)
    d.status.info("Choose the node with the spline to stand them along.");
  else if (onSpline && !PhSplineComponent3d::on(d.source.get()))
    d.status.warning("The source has no Spline.");
  else if (onSpline && !path)
    d.status.warning(
        "The spline has fewer than two points in different places.");
  else if (d.isInVolume() && !d.source)
    d.status.info("Choose the node with the mesh or the Solid to fill.");
  else if (d.isInVolume() && !d.filling.hasShape)
    d.status.warning("The source shows no mesh or Solid to fill.");
  else if (d.isInVolume() && !inside && d.isFinding())
    d.status.info("Working out what is inside of it.");
  else if (d.isInVolume() && !inside)
    d.status.warning("The source shows no mesh with a surface.");
  else if (d.isInVolume() && count == 0)
    d.status.warning("None fits inside of it: make the spacing smaller.");
  else if (d.isInVolume() && !d.filling.field->isSolid)
    d.status.warning(std::format("{} copies along the surface: the mesh is "
                                 "open, and has no inside.",
                                 count));
  else if (d.isInVolume() && d.filling.wider > 1.0f)
    d.status.ok(std::format("{} copies, {:.2f} times as far apart: closer "
                            "there would be too many.",
                            count, d.filling.wider));
  else if (std::ranges::count_if(effectors, [](const auto &each) {
             return each.texture != nullptr;
           }) > static_cast<std::ptrdiff_t>(PhMeshCopies::MaxPictures))
    d.status.warning(
        std::format("Only the first {} pictures of the Copy Effectors work.",
                    PhMeshCopies::MaxPictures));
  else if (std::ranges::count_if(effectors, [](const auto &each) {
             return each.effector.kind == PhCopyEffectorKind::Spring;
           }) > static_cast<std::ptrdiff_t>(PhMeshCopies::MaxSprings))
    d.status.warning(
        std::format("Only the first {} springs of the Copy Effectors work.",
                    PhMeshCopies::MaxSprings));
  else if (d.settings.layout == PhMeshCopyLayout::Steps && !d.bodies &&
           count < std::min(d.settings.count, d.settings.MostCopies))
    d.status.warning(
        std::format("{} {}: the next would be too {} to see.", count,
                    count == 1 ? "copy" : "copies",
                    d.settings.stepScale > 1.0f ? "large" : "small"));
  else if (count == 0 && d.settings.layout == PhMeshCopyLayout::Given)
    d.status.info("Waiting for a Place Copies node to say where they are.");
  else if (d.settings.layout == PhMeshCopyLayout::Particles)
    d.status.ok(ground->source.stride > 1
                    ? std::format("Up to {} copies, on one particle in {}.",
                                  count, ground->source.stride)
                    : std::format("Up to {} copies.", count));
  else if (ground && ground->source.stride > 1)
    d.status.ok(std::format("{} copies, on one point in {}.", count,
                            ground->source.stride));
  else
    d.status.ok(std::format("{} {}.", count, count == 1 ? "copy" : "copies"));
}

bool PhMeshCopiesComponent3d::drawsInPass(PhRender3dPass pass) const {
  if (pass == PhRender3dPass::Overlay)
    return false;
  return _impl->anyMaterial([&](const auto &material) {
    return material.isTransparent() == (pass == PhRender3dPass::Transparent);
  });
}

int PhMeshCopiesComponent3d::transparentOrder() const {
  std::optional<int> lowest;
  _impl->anyMaterial([&](const auto &material) {
    if (material.isTransparent())
      lowest = std::min(lowest.value_or(material.renderOrder()),
                        material.renderOrder());
    return false;
  });
  return lowest.value_or(0);
}

bool PhMeshCopiesComponent3d::readsSceneDepth() const {
  return _impl->anyMaterial([](const auto &material) {
    return material.isTransparent() && material.readsSceneDepth();
  });
}

bool PhMeshCopiesComponent3d::readsSceneColor() const {
  return _impl->anyMaterial([](const auto &material) {
    return material.isTransparent() && material.readsSceneColor();
  });
}

bool PhMeshCopiesComponent3d::replacesWhatIsBehind() const {
  return _impl->anyMaterial([](const auto &material) {
    return material.isTransparent() && material.replacesWhatIsBehind();
  });
}

bool PhMeshCopiesComponent3d::scattersLight() const {
  return _impl->anyMaterial([](const auto &material) {
    return !material.isTransparent() && material.scattersLight();
  });
}

void PhMeshCopiesComponent3d::prepareView3d(const PhRender3dContext &context) {
  for (const auto &each : _impl->drawn)
    each->copies.sort(context.commandBuffer, context.viewProjection,
                      context.cameraPosition);
}

void PhMeshCopiesComponent3d::render3d(const PhRender3dContext &context) {
  if (!node())
    return;
  const bool mirrored =
      _impl->mirrored != (node()->worldMatrix().determinant() < 0.0f);
  const auto pieces = _impl->placedPieces();
  for (size_t i = 0; i < pieces.size(); ++i) {
    const Piece &piece = pieces[i];
    // Its view is held for the whole draw (see PhMesh3dResource::View).
    phDrawPlacedMesh(
        context, piece.mesh->view(), _impl->drawn[i]->placements(),
        mirrored != (piece.own.determinant() < 0.0f), _impl->slots(piece),
        [&](size_t slot) { return _impl->materialAt(piece, slot); });
  }
}

uint64_t PhMeshCopiesComponent3d::depthSignature() const {
  if (!_impl->castShadows || !_impl->isAnyPlaced())
    return 0;
  uint64_t signature = 0;
  PhHash::combine(signature, reinterpret_cast<uintptr_t>(this));
  PhHash::combine(signature, _impl->drawnAnew);
  const auto pieces = _impl->placedPieces();
  for (size_t i = 0; i < pieces.size(); ++i) {
    const Piece &piece = pieces[i];
    PhHash::combine(signature, reinterpret_cast<uintptr_t>(piece.mesh.get()));
    PhHash::combine(signature, piece.mesh->version());
    PhHash::combine(signature, _impl->drawn[i]->version());
    for (size_t slot = 0; slot < _impl->slots(piece); ++slot)
      phCombineMeshDepth(signature, *_impl->materialAt(piece, slot),
                         contentTime());
  }
  return signature;
}

void PhMeshCopiesComponent3d::renderDepth3d(
    const PhDepthRender3dContext &context) {
  if (!_impl->castShadows && !context.forView)
    return;
  const auto pieces = _impl->placedPieces();
  for (size_t i = 0; i < pieces.size(); ++i)
    phDrawMeshDepth(
        context.commandBuffer, pieces[i].mesh->view(), context.viewProjection,
        _impl->drawn[i]->placements(),
        [&](size_t slot) { return _impl->materialAt(pieces[i], slot); },
        context.time, context.forView, context.mark, _impl->mirrored);
}

bool PhMeshCopiesComponent3d::takeMotion3d(PhGpuCommandBuffer &commandBuffer,
                                           double time, double previousTime) {
  bool isAny = false;
  for (const auto &each : _impl->drawn) {
    each->isMoving = each->motion.step(commandBuffer, time, previousTime,
                                       each->placements(), each->version());
    isAny = isAny || each->isMoving;
  }
  return isAny;
}

void PhMeshCopiesComponent3d::renderMotion3d(PhGpuCommandBuffer &commandBuffer,
                                             const PhMotionView &view) {
  const auto pieces = _impl->placedPieces();
  for (size_t i = 0; i < pieces.size(); ++i)
    if (const Impl::Drawn &each = *_impl->drawn[i]; each.isMoving)
      phDrawMeshMotion(commandBuffer, pieces[i].mesh->view(), view,
                       each.placements(), each.motion);
}

std::optional<PhAABB> PhMeshCopiesComponent3d::extent() const {
  return _impl->isAnyPlaced() ? _impl->bounds : PhAABB();
}

PhAABB PhMeshCopiesComponent3d::worldBounds() const {
  if (!_impl->castShadows || !_impl->isAnyPlaced())
    return {};
  PhAABB bounds = _impl->bounds;
  float reach = 0.0f;
  _impl->anyMaterial([&](const auto &material) {
    reach = std::max(reach, material.vertexReach());
    return false;
  });
  if (bounds.isValid() && reach > 0.0f) {
    const PhVector3f out(reach, reach, reach);
    bounds.expand(bounds.min - out);
    bounds.expand(bounds.max + out);
  }
  return bounds;
}

void PhMeshCopiesComponent3d::renderGizmo(const PhEditorDrawContext &context) {
  if (!node())
    return;
  const PhMatrix4f world = node()->worldMatrix();
  const PhColor &color = context.selected ? kGizmoSelectedColor : kGizmoColor;
  if (_impl->isOutOfSight() || copyCount() == 0)
    context.batch.addPoint(originOf(world), 8.0f, color);
  if (!context.selected || copyCount() == 0)
    return;
  // Round all of them: with the node, or with the world where the node does not
  // say where they are.
  const bool inWorld = _impl->isOutOfSight();
  const PhAABB &box = inWorld ? _impl->bounds : _impl->extent.box;
  if (!box.isValid())
    return;
  const auto corners =
      cornersOf(box, inWorld ? Eigen::Affine3f(Eigen::Affine3f::Identity())
                             : affine(_impl->frame(*node())));
  for (int from = 0; from < 8; ++from)
    for (int axis = 1; axis < 8; axis <<= 1)
      if (!(from & axis))
        context.batch.addLine(corners[from], corners[from | axis], 1.0f, color);
}

PhTouch3d PhMeshCopiesComponent3d::touch(const PhPictureRay3d &ray) const {
  PhTouch3d nearest;
  if (hasFlag(PhComponentFlag::EditorOnly) || !node())
    return nearest;
  const Impl &d = *_impl;
  const PhMatrix4f world = d.frame(*node());
  if (d.isOutOfSight() || copyCount() == 0)
    return nearest;
  if (affine(world).linear().determinant() == 0.0f)
    return nearest;
  // Along the same ray in the node's space, not made a length of 1 again: how
  // far along it a hit is stays what it is in the world.
  const Eigen::Affine3f toNode = affine(world).inverse();
  const Eigen::Vector3f origin = toNode * ray.origin.toEigen();
  const Eigen::Vector3f way = toNode.linear() * ray.direction.toEigen();
  const auto pieces = d.placedPieces();
  for (size_t piece = 0; piece < pieces.size(); ++piece) {
    const PhMesh3dResource &mesh = *pieces[piece].mesh;
    const auto &poses = pieces[piece].poses;
    const PhAABB box = pieces[piece].box();
    if (!box.isValid())
      continue;
    const Eigen::Affine3f own = affine(pieces[piece].own);
    const bool solid = mesh.topology() == PhMesh3d::Topology::Triangles;
    const PhMeshCopies &copies = d.drawn[piece]->copies;
    size_t at = 0;
    for (const PhMeshCopy &each : copies.copies()) {
      const auto drawn = static_cast<uint32_t>(at);
      const auto index = static_cast<int>(numberOf(copies, at++));
      const Eigen::Affine3f copy = affine(each) * own;
      // A flat one has no inside to turn the ray into, nor anything to hit.
      if (!isShown(copy) || copy.linear().determinant() == 0.0f)
        continue;
      float t = 0.0f;
      if (!boundsOf(box, copy).intersectRay(PhVector3f(origin), PhVector3f(way),
                                            t) ||
          (nearest.t >= 0.0f && t > nearest.t))
        continue;
      const Eigen::Affine3f toCopy = copy.inverse();
      const PhVector3f from(Eigen::Vector3f(toCopy * origin));
      const PhVector3f along(Eigen::Vector3f(toCopy.linear() * way));
      PhMeshComponent3d::SurfaceHit hit;
      std::shared_ptr<PhMesh3dResource> bent;
      if (solid && poses)
        bent = std::make_shared<PhMesh3dResource>(
            phBendMesh(*mesh.mesh(), poses->influences,
                       d.drawn[piece]->poses.paletteOf(drawn)));
      if (solid)
        hit = PhMeshComponent3d::raycast(
            bent ? *bent : mesh, from, along,
            nearest.t >= 0.0f ? nearest.t
                              : std::numeric_limits<float>::infinity());
      else if (box.intersectRay(from, along, t))
        hit = {t, 0, -along};
      if (hit.t < 0.0f || (nearest.t >= 0.0f && hit.t >= nearest.t))
        continue;
      const Eigen::Vector3f facing =
          (toCopy.linear() * toNode.linear()).transpose() *
          hit.normal.toEigen();
      nearest = {hit.t,
                 facing.squaredNorm() > 0.0f ? PhVector3f(facing.normalized())
                                             : PhVector3f::UnitY(),
                 hit.uv, index};
    }
  }
  return nearest;
}

float PhMeshCopiesComponent3d::pick(const PhPickContext &context) const {
  if (hasFlag(PhComponentFlag::EditorOnly) || !node())
    return -1.0f;
  if (_impl->isOutOfSight() || copyCount() == 0)
    return context.hitMarker(originOf(node()->worldMatrix()), kMarkerRadiusPx);
  return touch({context.rayOrigin, context.rayDirection}).t;
}

bool PhMeshCopiesComponent3d::pickRect(const PhRectPickContext &context) const {
  if (hasFlag(PhComponentFlag::EditorOnly) || !node())
    return false;
  const Impl &d = *_impl;
  const PhMatrix4f world = d.frame(*node());
  if (d.isOutOfSight() || copyCount() == 0)
    return context.containsPoint(originOf(node()->worldMatrix()));
  const PhRectPickContext local = context.withModel(world);
  // The six sides of a box, by its corners' bits.
  static constexpr int kSides[6][4] = {{0, 1, 3, 2}, {4, 5, 7, 6},
                                       {0, 1, 5, 4}, {2, 3, 7, 6},
                                       {0, 2, 6, 4}, {1, 3, 7, 5}};
  const auto pieces = d.placedPieces();
  for (size_t piece = 0; piece < pieces.size(); ++piece) {
    const PhAABB box = pieces[piece].box();
    if (!box.isValid())
      continue;
    const Eigen::Affine3f own = affine(pieces[piece].own);
    if (std::ranges::any_of(
            d.drawn[piece]->copies.copies(), [&](const PhMeshCopy &each) {
              const Eigen::Affine3f copy = affine(each) * own;
              if (!isShown(copy) || !local.mayOverlap(boundsOf(box, copy)))
                return false;
              const auto corners = cornersOf(box, copy);
              return std::ranges::any_of(kSides, [&](const int (&side)[4]) {
                const PhVector3f polygon[4] = {
                    corners[side[0]], corners[side[1]], corners[side[2]],
                    corners[side[3]]};
                return local.overlaps(std::span<const PhVector3f>(polygon));
              });
            }))
      return true;
  }
  return false;
}

void PhMeshCopiesComponent3d::onStop() {
  setData(nullptr);
  _impl->bodies.reset();
  _impl->stale = true;
  for (const auto &each : _impl->drawn) {
    each->copies.release();
    each->poses.release();
  }
  PhComponent3d::onStop();
}

PH_REGISTRATION {
  using C = PhMeshCopiesComponent3d;
  using S = PhMeshCopySettings;
  using Layout = PhMeshCopyLayout;
  PhType<C>("MeshCopiesComponent3d")
      .module("Scene3d")
      .constructor<>()
      .base<PhComponent3d>()
      .typeMeta(PhMeta::NodePreset, "Mesh Copies")
      .typeMeta(PhMeta::PresetCategory, "Geometry")
      .typeMeta(
          PhMeta::Description,
          "Draws a mesh, or several, many times over: in a grid, a circle or a "
          "line, step by step, along a spline, all over what another node "
          "shows "
          "or inside of it, or where a graph says (Place Copies).")
      .property("mesh", &C::mesh, &C::setMesh)
      .meta(PhMeta::Description,
            "The mesh to copy. With none, what the Mesh or the Text 3D beside "
            "it shows; without a renderer, that itself is not drawn.")
      .property("shapes", &C::shapes, &C::setShapes)
      .meta(PhMeta::Description,
            "Several to copy in place of the mesh: a node whose children are "
            "one each, a mesh or a whole model, in their own materials. Switch "
            "the node off not to see them where they are. One that is there "
            "twice comes twice as often.")
      .property("choice", read<&S::choice>(), write<&S::choice>("choice"))
      .meta(PhMeta::EditorVisibleWhen, "hasShapes")
      .meta(PhMeta::Description,
            "Which of the shapes each copy is: one after the other, or at "
            "random by the seed. What a Place Copies node says goes before "
            "it.")
      .readOnlyProperty("hasShapes",
                        [](const C &c) { return bool(c.shapes()); })
      .meta(PhMeta::Transient)
      .meta(PhMeta::EditorVisible, false)
      .property("materials", &C::materials, &C::setMaterials)
      .meta(PhMeta::Description,
            "What each part of the mesh is made of. A part without one takes "
            "the first; plain white when there is none.")
      .readOnlyProperty("status", &C::status)
      .meta(PhMeta::Description, "What is missing, or how many there are.")
      .property("layout", read<&S::layout>(), write<&S::layout>("layout"))
      .meta(PhMeta::Description,
            "Where they stand. Surface: all over the source's mesh. Points: on "
            "each point of the source's point cloud. Given: only where a Place "
            "Copies node or the placement says. Spline: along the source's "
            "Spline, as large as its points are. Particles: on each particle "
            "the source sends out, as large and turned as that is. Volume: in "
            "a grid that fills the source's mesh. Steps: each the same move, "
            "turn and size on from the one before it, as in a spiral. "
            "Pieces: each letter of the source's Text 3D or each piece of its "
            "Fracture, or of the one beside this, in its own place, for Copy "
            "Effectors to move them one by one; switch its renderer off.")
      .readOnlyProperty("isCounted",
                        [](const C &c) {
                          const Layout layout = c.settings().layout;
                          return layout == Layout::Circle ||
                                 layout == Layout::Line ||
                                 layout == Layout::Surface ||
                                 layout == Layout::Steps ||
                                 layout == Layout::Spline;
                        })
      .meta(PhMeta::Transient)
      .meta(PhMeta::EditorVisible, false)
      .readOnlyProperty("hasSource",
                        [](const C &c) {
                          return c.settings().isOnSource() ||
                                 c.settings().layout == Layout::Spline ||
                                 c.settings().layout == Layout::Volume ||
                                 c.settings().layout == Layout::Pieces;
                        })
      .meta(PhMeta::Transient)
      .meta(PhMeta::EditorVisible, false)
      .readOnlyProperty("isOnSource",
                        [](const C &c) { return c.settings().isOnSource(); })
      .meta(PhMeta::Transient)
      .meta(PhMeta::EditorVisible, false)
      .readOnlyProperty("isLimited",
                        [](const C &c) {
                          return c.settings().isOnEach() ||
                                 c.settings().layout == Layout::Volume;
                        })
      .meta(PhMeta::Transient)
      .meta(PhMeta::EditorVisible, false)
      .readOnlyProperty("isSpaced",
                        [](const C &c) {
                          return c.settings().layout == Layout::Grid ||
                                 c.settings().layout == Layout::Volume;
                        })
      .meta(PhMeta::Transient)
      .meta(PhMeta::EditorVisible, false)
      .property("placement", &C::placement, &C::setPlacement)
      .meta(PhMeta::EditorVisibleWhen, "layout")
      .meta(PhMeta::EditorVisibleEquals, Layout::Given)
      .meta(PhMeta::Description,
            "Where an imported model scatters them. What a Place Copies node "
            "says goes before it.")
      .property("source", &C::source, &C::setSource)
      .meta(PhMeta::EditorVisibleWhen, "hasSource")
      .meta(PhMeta::Description,
            "The node they stand on: its mesh, bent as it is drawn, its point "
            "cloud, what its sensor measures, its Spline, or the particles it "
            "sends out. Turn Drawn off there to see only the copies. Or the "
            "node whose mesh or Solid they fill; switch its renderer or the "
            "Solid off to see them.")
      .property("gridCount", read<&S::gridCount>(),
                write<&S::gridCount>("gridCount"))
      .meta(PhMeta::EditorVisibleWhen, "layout")
      .meta(PhMeta::EditorVisibleEquals, Layout::Grid)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Description, "How many along each axis. Counted along X, "
                                 "then Z, then Y.")
      .property("spacing", read<&S::spacing>(), write<&S::spacing>("spacing"))
      .meta(PhMeta::EditorVisibleWhen, "isSpaced")
      .meta(PhMeta::Step, 0.1)
      .meta(PhMeta::Description, "From each to the next along each axis.")
      .property("count", read<&S::count>(), write<&S::count>("count"))
      .meta(PhMeta::EditorVisibleWhen, "isCounted")
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, S::MostCopies)
      .meta(PhMeta::Description, "How many there are.")
      .property("radius", read<&S::radius>(), write<&S::radius>("radius"))
      .meta(PhMeta::EditorVisibleWhen, "layout")
      .meta(PhMeta::EditorVisibleEquals, Layout::Circle)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Step, 0.1)
      .meta(PhMeta::Description, "The circle's, lying flat round the node.")
      .property("arc", read<&S::arc>(), write<&S::arc>("arc"))
      .meta(PhMeta::EditorVisibleWhen, "layout")
      .meta(PhMeta::EditorVisibleEquals, Layout::Circle)
      .meta(PhMeta::Min, -360)
      .meta(PhMeta::Max, 360)
      .meta(PhMeta::Unit, "°")
      .meta(PhMeta::Description,
            "How far round they go from the node's front (+Z). Less than 360 "
            "has one at both ends.")
      .property("lineEnd", read<&S::lineEnd>(), write<&S::lineEnd>("lineEnd"))
      .meta(PhMeta::EditorVisibleWhen, "layout")
      .meta(PhMeta::EditorVisibleEquals, Layout::Line)
      .meta(PhMeta::Step, 0.1)
      .meta(PhMeta::Description,
            "Where the last one stands. The first is at the node.")
      .property("stepMove", read<&S::stepMove>(),
                write<&S::stepMove>("stepMove"))
      .meta(PhMeta::EditorVisibleWhen, "layout")
      .meta(PhMeta::EditorVisibleEquals, Layout::Steps)
      .meta(PhMeta::Step, 0.05)
      .meta(PhMeta::Description,
            "From each to the next, along the axes of the one before, and as "
            "much further as that is larger. The first is at the node.")
      .property("stepRotation", read<&S::stepRotation>(),
                write<&S::stepRotation>("stepRotation"))
      .meta(PhMeta::EditorVisibleWhen, "layout")
      .meta(PhMeta::EditorVisibleEquals, Layout::Steps)
      .meta(PhMeta::Step, 1)
      .meta(PhMeta::Unit, "°")
      .meta(PhMeta::Description, "How far each is turned from the one before.")
      .property("stepScale", read<&S::stepScale>(),
                write<&S::stepScale>("stepScale"))
      .meta(PhMeta::EditorVisibleWhen, "layout")
      .meta(PhMeta::EditorVisibleEquals, Layout::Steps)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Step, 0.01)
      .meta(PhMeta::Description,
            "How many times as large each is as the one before. They end where "
            "one would be a million times as large or as small as the first.")
      .property("maxCopies", read<&S::maxCopies>(),
                write<&S::maxCopies>("maxCopies"))
      .meta(PhMeta::EditorVisibleWhen, "isLimited")
      .meta(PhMeta::Min, 1)
      .meta(PhMeta::Max, S::MostCopies)
      .meta(PhMeta::Description,
            "More points, or room for more particles, than this has a copy on "
            "every second, third... of them. A mesh that would take more to "
            "fill has them further apart.")
      .property("slide", read<&S::slide>(), write<&S::slide>("slide"))
      .meta(PhMeta::EditorVisibleWhen, "layout")
      .meta(PhMeta::EditorVisibleEquals, Layout::Spline)
      .meta(PhMeta::Step, 0.05)
      .meta(PhMeta::Description,
            "Moves them along the spline: 1 as far as from each to the next. "
            "Over the end they come in again at the beginning.")
      .property("sourceColor", &C::sourceColor, &C::setSourceColor)
      .meta(PhMeta::EditorVisibleWhen, "isOnSource")
      .meta(PhMeta::Description,
            "They take the colour of where they stand, times their own.")
      .property("align", read<&S::align>(), write<&S::align>("align"))
      .meta(PhMeta::Description,
            "Turns each with its place: its front (+Z) outwards on a circle "
            "and along a line or a spline, upright (+Y) on a surface, as the "
            "particle is on one, as the mesh is that they fill, and step by "
            "step. Their places are the same without.")
      .property("sizeRange", read<&S::sizeRange>(),
                write<&S::sizeRange>("sizeRange"))
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Step, 0.05)
      .meta(PhMeta::Description,
            "How large each is: a random factor between the two.")
      .property("randomRotation", read<&S::randomRotation>(),
                write<&S::randomRotation>("randomRotation"))
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 180)
      .meta(PhMeta::Unit, "°")
      .meta(PhMeta::Description,
            "Turns each up to so far either way round its own axes.")
      .property("seed", read<&S::seed>(), write<&S::seed>("seed"))
      .meta(PhMeta::Description,
            "What their sizes, turns and places on a surface follow from: the "
            "same seed is the same every time.")
      .property("tint", read<&S::tint>(), write<&S::tint>("tint"))
      .meta(PhMeta::Description, "What multiplies their colour.")
      .property("effectorMask", &C::effectorMask, &C::setEffectorMask)
      .meta(PhMeta::Description,
            "Which of the scene's Copy Effectors work on them, a bit for each "
            "group; 0 for none.")
      .property("castShadows", &C::castShadows, &C::setCastShadows)
      .meta(PhMeta::Description, "They cast shadows, and hide from projectors "
                                 "what is behind them.")
      .readOnlyProperty("copyCount", &C::copyCount)
      .meta(PhMeta::Description, "How many are drawn.");
}
