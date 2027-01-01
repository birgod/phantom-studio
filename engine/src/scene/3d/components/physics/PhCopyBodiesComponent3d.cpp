#include "scene/3d/components/physics/PhCopyBodiesComponent3d.hpp"

#include "core/PhMesh3d.hpp"
#include "core/PhPieceBonds.hpp"
#include "math/PhBoxTree.hpp"
#include "math/PhMatrix.hpp"
#include "physics/PhCollisionShapeSize.hpp"
#include "reflection/PhReflection.hpp"
#include "resource/3d/PhMesh3dResource.hpp"
#include "scene/3d/PhNode3d.hpp"
#include "scene/3d/components/PhMeshCopiesComponent3d.hpp"
#include "scene/3d/components/physics/PhRigidBodyComponent3d.hpp"
#include "scene/PhSceneMeta.hpp"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstring>
#include <format>
#include <limits>
#include <map>
#include <optional>
#include <tuple>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace {

using Part = PhCopyBodiesComponent3d::Part;

// As long as this without a result, nobody is working on them.
constexpr double kNoPhysicsSeconds = 1.0;
// A shape thinner than this is none to a solver.
constexpr float kThinnest = 1e-3f;
constexpr const char *kOwnPart = "own";

struct Pose {
  Eigen::Vector3f position = Eigen::Vector3f::Zero();
  Eigen::Quaternionf rotation = Eigen::Quaternionf::Identity();

  Pose operator*(const Pose &in) const {
    return {position + rotation * in.position,
            (rotation * in.rotation).normalized()};
  }
  Pose inverse() const {
    const Eigen::Quaternionf back = rotation.conjugate();
    return {back * -position, back};
  }
};

std::optional<Pose> poseIn(const PhPhysicsBodyWriteBack &result) {
  if (!result.hasTransform)
    return std::nullopt;
  const PhTransformf &pose =
      result.transformIsWorld ? result.worldTransform : result.localTransform;
  if (!pose.position().toEigen().allFinite() ||
      !pose.rotation().toEigen().coeffs().allFinite())
    return std::nullopt;
  return Pose{pose.position().toEigen(), pose.rotation().toEigen()};
}

// Copies that hang together: one body, about the middle of what they weigh.
struct Lump {
  std::string id;
  std::vector<uint32_t> members;
  Pose before;
  Pose now;
  // Made in the step whose result is on its way to be applied.
  std::optional<Pose> next;
  PhVector3f linear{0.0f, 0.0f, 0.0f};
  PhVector3f angular{0.0f, 0.0f, 0.0f};
  float share = 0.0f; // of all the copies' weight
  bool isHeld = false;
};

struct Body {
  std::string id; // empty: there is none
  bool hasEnded = false;
  uint32_t copied = 0; // which of the shapes that are copied it is
  Pose before;
  Pose now;
  PhVector3f linear{0.0f, 0.0f, 0.0f};
  PhVector3f angular{0.0f, 0.0f, 0.0f};
  PhVector3f size{1.0f, 1.0f, 1.0f}; // of the mesh as it is drawn
  // Of the copy alone, without the node's: a Rigid Body is no heavier for its
  // node's scale.
  PhVector3f own{1.0f, 1.0f, 1.0f};
  // From the body to the mesh as it is drawn: how large, and which way askew.
  Eigen::Matrix3f stretch = Eigen::Matrix3f::Identity();
  bool isMirrored = false; // along x
  // Glued, it has its place in a lump, whose id is its own.
  Pose place;
  float share = 0.0f; // of all the copies' weight
  bool isHeld = false;

  bool isThere() const { return !id.empty(); }
};

Eigen::Matrix3f linearOf(const PhMeshCopy &copy) {
  Eigen::Matrix3f linear;
  for (int row = 0; row < 3; ++row)
    for (int column = 0; column < 3; ++column)
      linear(row, column) = copy.rows[row * 4 + column];
  return linear;
}

// Where a copy stands, as what turns it and what stretches it. False for one
// that is not shown, or flat.
bool stand(Body &body, const PhMeshCopy &copy, const Eigen::Matrix3f &toNode) {
  const Eigen::Matrix3f linear = linearOf(copy);
  if (!(std::abs(linear.determinant()) > 1e-12f))
    return false;
  // Turned and sized alone, which is nearly always, its axes say it all.
  const Eigen::Vector3f lengths = linear.colwise().norm();
  Eigen::Matrix3f turn = linear * lengths.cwiseInverse().asDiagonal();
  if (!(turn.transpose() * turn).isIdentity(1e-4f)) {
    const Eigen::JacobiSVD<Eigen::Matrix3f> svd(
        linear, Eigen::ComputeFullU | Eigen::ComputeFullV);
    turn = svd.matrixU() * svd.matrixV().transpose();
  }
  // Mirrored, it is turned like one that is not and stretched the other way.
  body.isMirrored = turn.determinant() < 0.0f;
  if (body.isMirrored)
    turn.col(0) *= -1.0f;
  body.now.position =
      Eigen::Vector3f(copy.rows[3], copy.rows[7], copy.rows[11]);
  body.now.rotation = Eigen::Quaternionf(turn).normalized();
  body.stretch = turn.transpose() * linear;
  body.size =
      PhVector3f(Eigen::Vector3f(body.stretch.diagonal().cwiseAbs().cwiseMax(
          Eigen::Vector3f::Constant(1e-4f))));
  body.own = PhVector3f(
      Eigen::Vector3f((toNode * linear)
                          .colwise()
                          .norm()
                          .transpose()
                          .cwiseMax(Eigen::Vector3f::Constant(1e-4f))));
  // Not another size for each rounding.
  for (int axis = 0; axis < 3; ++axis)
    if (std::abs(body.own(axis) - 1.0f) < 1e-4f)
      body.own(axis) = 1.0f;
  return true;
}

// The same but for whose it is.
bool isAlike(const Part &a, const Part &b) {
  const auto &x = a.collider, &y = b.collider;
  const auto place = [](const PhTransformf &t) {
    return std::tuple(t.position().x(), t.position().y(), t.position().z(),
                      t.rotation().w(), t.rotation().x(), t.rotation().y(),
                      t.rotation().z(), t.scale().x(), t.scale().y(),
                      t.scale().z());
  };
  return a.copied == b.copied && x.colliderId == y.colliderId &&
         x.materialId == y.materialId &&
         place(x.localTransform) == place(y.localTransform) &&
         x.trigger == y.trigger && x.contactMargin == y.contactMargin &&
         x.surfaceLinearVelocity == y.surfaceLinearVelocity &&
         x.surfaceAngularVelocity == y.surfaceAngularVelocity &&
         x.layer == y.layer && x.mask == y.mask && x.settings == y.settings &&
         a.shape.shapeId == b.shape.shapeId && a.shape.type == b.shape.type &&
         a.shape.halfExtents == b.shape.halfExtents &&
         a.shape.radius == b.shape.radius && a.shape.height == b.shape.height &&
         a.shape.mesh == b.shape.mesh;
}

} // namespace

struct PhCopyBodiesComponent3d::Impl {
  PhCopyBodyShape shape = PhCopyBodyShape::Box;
  PhStatus status;

  float strength = 0.0f;
  float spread = 0.5f;
  float within = 0.01f;
  PhCopyBodyHold hold = PhCopyBodyHold::Nothing;

  std::vector<Body> bodies; // one for each copy, those there are none of too
  bool isGlued = false;     // their lumps are the bodies
  std::vector<Lump> lumps;
  PhPieceBonds bonds;
  std::vector<PhPieceBonds::Piece> pieces; // of each copy, in its own frame
  std::vector<PhAABB> boxes;               // round them
  float volume = 0.0f;                     // of all as they were glued
  size_t glued = 0;                        // how many those were
  std::vector<PhPhysicsKick> kicks;
  PhPhysicsBodyMotion motion = PhPhysicsBodyMotion::Dynamic;
  uint64_t standing = 0; // the version of the places they were last held to
  uint64_t born = 0;
  int count = 0;
  double alone = 0.0;
  bool isSimulated = false;
  float share = 1.0f;

  // Where a recording has them, in the world; put there again whenever they are
  // made anew.
  bool isReplayed = false;
  std::vector<PhRecordedPlaces::Pose> replayed;
  void putReplayed();

  // What was last told of their shapes, which stays while they do.
  bool areAsTold = false;
  std::vector<Part> parts;
  std::vector<PhPhysicsColliderDesc> colliders;
  std::vector<PhCollisionShapeDesc> shapes;
  using MeshSize =
      std::tuple<std::shared_ptr<const PhMesh3d>, float, float, float>;
  std::map<MeshSize, std::shared_ptr<const PhMesh3d>> meshes;

  std::shared_ptr<const std::vector<PhMeshCopy>> drawn;

  void clear() {
    bodies.clear();
    isGlued = false;
    lumps.clear();
    bonds.clear();
    pieces.clear();
    boxes.clear();
    kicks.clear();
    colliders.clear();
    shapes.clear();
    meshes.clear();
    standing = 0;
    count = 0;
    alone = 0.0;
    isSimulated = false;
    areAsTold = false;
    drawn.reset();
  }

  // Several meshes of one shape as one, for a hull; kept while they are they.
  struct Whole {
    std::vector<std::pair<std::shared_ptr<const PhMesh3d>, PhMatrix4f>> of;
    std::shared_ptr<const PhMesh3d> mesh;
  };
  std::vector<Whole> wholes;
  const std::shared_ptr<const PhMesh3d> &
  whole(size_t shape, const std::vector<PhMeshCopiesComponent3d::Part> &parts);
  std::vector<Part> ownParts(const PhCopyBodiesComponent3d &self);
  std::shared_ptr<const PhMesh3d>
  sized(const std::shared_ptr<const PhMesh3d> &mesh, PhVector3f &size,
        bool isMirrored,
        std::map<MeshSize, std::shared_ptr<const PhMesh3d>> &kept) const;
  void tellShapes(const std::string &owner);

  // ── Glue ─────────────────────────────────────────────────────────────────
  using Shapes = std::vector<std::vector<PhMeshCopiesComponent3d::Part>>;
  void takePiece(uint32_t copy, const Shapes &shapes);
  void glue(const PhCopyBodiesComponent3d &self);
  void join(const PhCopyBodiesComponent3d &self, uint32_t copy);
  uint32_t nearestPiece(const Lump &lump, const PhVector3f &at) const;
  Lump lumpOf(const std::string &owner, std::vector<uint32_t> members,
              const Pose &frame);
  // What hangs together in it by now; nothing where that is all of it.
  bool fallApart(const std::string &owner, size_t lump, Pose at);
  void leave(const std::string &owner, uint32_t copy);
  int lumpCalled(std::string_view id) const;
};

const std::shared_ptr<const PhMesh3d> &PhCopyBodiesComponent3d::Impl::whole(
    size_t shape, const std::vector<PhMeshCopiesComponent3d::Part> &parts) {
  if (wholes.size() <= shape)
    wholes.resize(shape + 1);
  Whole &whole = wholes[shape];
  decltype(whole.of) of;
  for (const auto &part : parts)
    of.emplace_back(part.mesh->mesh(), part.own);
  if (whole.mesh && whole.of == of)
    return whole.mesh;
  whole.of = std::move(of);
  if (whole.of.size() == 1 && whole.of[0].second == PhMatrix4f::Identity()) {
    whole.mesh = whole.of[0].first;
    return whole.mesh;
  }
  // A hull is round the places of its vertices: nothing else is asked of them.
  std::vector<PhMesh3d::Vertex> vertices;
  std::vector<uint32_t> indices;
  for (const auto &[mesh, own] : whole.of) {
    if (!mesh)
      continue;
    const auto first = static_cast<uint32_t>(vertices.size());
    const Eigen::Affine3f placed(own.toEigen());
    for (PhMesh3d::Vertex vertex : mesh->vertices()) {
      vertex.position =
          PhVector3f(Eigen::Vector3f(placed * vertex.position.toEigen()));
      vertices.push_back(vertex);
    }
    const auto *index =
        reinterpret_cast<const uint32_t *>(mesh->indexData().data());
    for (uint32_t i = 0; i < mesh->indexCount(); ++i)
      indices.push_back(first + index[i]);
  }
  auto made = std::make_shared<PhMesh3d>();
  made->setVertexData(
      PhByteArray(reinterpret_cast<const uint8_t *>(vertices.data()),
                  vertices.size() * sizeof(PhMesh3d::Vertex)),
      static_cast<uint32_t>(vertices.size()));
  made->setIndexData(
      PhByteArray(reinterpret_cast<const uint8_t *>(indices.data()),
                  indices.size() * sizeof(uint32_t)),
      static_cast<uint32_t>(indices.size()));
  whole.mesh = std::move(made);
  return whole.mesh;
}

// Round what is copied, one for each shape, when there is no Collider.
std::vector<Part>
PhCopyBodiesComponent3d::Impl::ownParts(const PhCopyBodiesComponent3d &self) {
  const auto *copies =
      self.node() ? self.node()->getEnabledComponent<PhMeshCopiesComponent3d>()
                  : nullptr;
  std::vector<Part> made;
  if (!copies)
    return made;
  const auto shapes = copies->copiedShapes();
  for (size_t i = 0; i < shapes.size(); ++i) {
    PhAABB box;
    for (const auto &part : shapes[i])
      if (const PhAABB &own = part.mesh->localBounds(); own.isValid())
        for (int corner = 0; corner < 8; ++corner)
          box.expand(PhVector3f(Eigen::Vector3f(
              Eigen::Affine3f(part.own.toEigen()) *
              Eigen::Vector3f(corner & 1 ? own.max.x() : own.min.x(),
                              corner & 2 ? own.max.y() : own.min.y(),
                              corner & 4 ? own.max.z() : own.min.z()))));
    if (!box.isValid())
      continue;
    const Eigen::Vector3f half =
        ((box.max.toEigen() - box.min.toEigen()) * 0.5f)
            .cwiseMax(Eigen::Vector3f::Constant(kThinnest));
    Part &part = made.emplace_back();
    part.copied = static_cast<uint32_t>(i);
    part.collider.colliderId = kOwnPart;
    part.shape.shapeId =
        self.id() + "/own" + (i == 0 ? std::string() : std::to_string(i));
    part.shape.halfExtents = PhVector3f(half);
    part.shape.radius = half.maxCoeff();
    if (shape == PhCopyBodyShape::Hull) {
      part.shape.type = PhCollisionShapeType::ConvexHull;
      part.shape.mesh = whole(i, shapes[i]);
    } else {
      part.shape.type = shape == PhCopyBodyShape::Sphere
                            ? PhCollisionShapeType::Sphere
                            : PhCollisionShapeType::Box;
      part.collider.localTransform.setPosition(PhVector3f(
          Eigen::Vector3f((box.min.toEigen() + box.max.toEigen()) * 0.5f)));
    }
  }
  return made;
}

// A mesh of that size, or nearly: of each there is one, so that copies of all
// sizes do not have as many meshes.
std::shared_ptr<const PhMesh3d> PhCopyBodiesComponent3d::Impl::sized(
    const std::shared_ptr<const PhMesh3d> &mesh, PhVector3f &size,
    bool isMirrored,
    std::map<MeshSize, std::shared_ptr<const PhMesh3d>> &kept) const {
  constexpr float kSteps = 16.0f; // to twice the size: 2 % off at most
  for (int axis = 0; axis < 3; ++axis)
    size(axis) = std::exp2(std::round(std::log2(size(axis)) * kSteps) / kSteps);
  if (isMirrored)
    size(0) *= -1.0f;
  if (!mesh || size == PhVector3f(1.0f, 1.0f, 1.0f))
    return mesh;
  const MeshSize key(mesh, size.x(), size.y(), size.z());
  if (const auto there = kept.find(key); there != kept.end())
    return there->second;
  if (const auto before = meshes.find(key); before != meshes.end())
    return kept[key] = before->second;
  return kept[key] = phPhysicsResized(*mesh, size);
}

// The surface of a copy, in the frame it is a body in.
void PhCopyBodiesComponent3d::Impl::takePiece(uint32_t copy,
                                              const Shapes &shapes) {
  const Body &body = bodies[copy];
  pieces[copy].corners.clear();
  if (body.copied >= shapes.size())
    return;
  std::vector<PhVector3f> &corners = pieces[copy].corners;
  for (const auto &part : shapes[body.copied]) {
    const auto mesh = part.mesh ? part.mesh->mesh() : nullptr;
    if (!mesh || mesh->topology() != PhMesh3d::Topology::Triangles)
      continue;
    const Eigen::Affine3f placed(part.own.toEigen());
    const auto *index =
        reinterpret_cast<const uint32_t *>(mesh->indexData().data());
    const auto vertices = mesh->vertices();
    for (uint32_t k = 0; k + 2 < mesh->indexCount(); k += 3)
      for (uint32_t corner = 0; corner < 3; ++corner) {
        // One that is mirrored is wound the other way.
        const uint32_t at = index[k + (body.isMirrored ? 2 - corner : corner)];
        corners.push_back(PhVector3f(Eigen::Vector3f(
            body.stretch * (placed * vertices[at].position.toEigen()))));
      }
  }
  boxes[copy] = pieces[copy].bounds();
}

// Each copy as it stands, what it lies against, and which are held.
void PhCopyBodiesComponent3d::Impl::glue(const PhCopyBodiesComponent3d &self) {
  isGlued = true;
  const auto *copies =
      self.node()->getEnabledComponent<PhMeshCopiesComponent3d>();
  const auto shapes = copies->copiedShapes();
  std::vector<PhPieceBonds::Piece> standing(bodies.size());
  pieces.assign(bodies.size(), {});
  boxes.assign(bodies.size(), {});
  Eigen::Affine3f toNode(self.node()->worldMatrix().toEigen().inverse());
  if (!toNode.matrix().allFinite())
    toNode.setIdentity();
  PhAABB world, own;
  std::vector<PhAABB> worlds(bodies.size()), owns(bodies.size());
  float whole = 0.0f;
  std::vector<uint32_t> all;
  for (uint32_t i = 0; i < bodies.size(); ++i) {
    Body &body = bodies[i];
    if (!body.isThere())
      continue;
    all.push_back(i);
    takePiece(i, shapes);
    const std::vector<PhVector3f> &corners = pieces[i].corners;
    for (const PhVector3f &corner : corners) {
      const Eigen::Vector3f at =
          body.now.position + body.now.rotation * corner.toEigen();
      standing[i].corners.push_back(PhVector3f(at));
      worlds[i].expand(PhVector3f(at));
      owns[i].expand(PhVector3f(Eigen::Vector3f(toNode * at)));
    }
    if (worlds[i].isValid()) {
      world.expand(worlds[i].min);
      world.expand(worlds[i].max);
      own.expand(owns[i].min);
      own.expand(owns[i].max);
    }
    PhVector3f middle;
    whole += body.share = std::max(standing[i].volume(middle), 1e-12f);
  }
  volume = whole;
  glued = all.size();
  bonds = PhPieceBonds(standing, within);

  const Eigen::Vector3f sizes =
      own.isValid() ? (own.max - own.min).toEigen() : Eigen::Vector3f::Zero();
  int thin = 0;
  sizes.minCoeff(&thin);
  const float room = std::max(within, 1e-3f);
  for (const uint32_t i : all) {
    Body &body = bodies[i];
    body.share /= whole;
    if (!worlds[i].isValid())
      continue;
    switch (hold) {
    case PhCopyBodyHold::Nothing:
      break;
    case PhCopyBodyHold::Bottom:
      body.isHeld = worlds[i].min.y() <= world.min.y() + room;
      break;
    case PhCopyBodyHold::Top:
      body.isHeld = worlds[i].max.y() >= world.max.y() - room;
      break;
    case PhCopyBodyHold::Rim:
      for (int axis = 0; axis < 3; ++axis)
        body.isHeld |=
            axis != thin && (owns[i].min[axis] <= own.min[axis] + room ||
                             owns[i].max[axis] >= own.max[axis] - room);
      break;
    }
  }
  lumps.clear();
  for (auto &members : bonds.lumps(all)) {
    const Body &first = bodies[members.front()];
    Lump lump = lumpOf(self.id(), std::move(members), Pose{});
    lump.linear = first.linear;
    lump.angular = first.angular;
    lumps.push_back(std::move(lump));
  }
  areAsTold = false;
}

// A copy that is shown only once the others are glued.
void PhCopyBodiesComponent3d::Impl::join(const PhCopyBodiesComponent3d &self,
                                         uint32_t copy) {
  pieces.resize(bodies.size());
  boxes.resize(bodies.size());
  takePiece(copy, self.node()
                      ->getEnabledComponent<PhMeshCopiesComponent3d>()
                      ->copiedShapes());
  Body &body = bodies[copy];
  PhVector3f middle;
  body.share = std::max(pieces[copy].volume(middle), 1e-12f) / volume;
  Lump lump = lumpOf(self.id(), {copy}, body.now);
  lump.linear = body.linear;
  lump.angular = body.angular;
  lumps.push_back(std::move(lump));
}

// Of copies that stand where they are by `now`, turned as `frame` is.
Lump PhCopyBodiesComponent3d::Impl::lumpOf(const std::string &owner,
                                           std::vector<uint32_t> members,
                                           const Pose &frame) {
  Lump lump;
  lump.id = std::format("{}#L{}.{}", owner, members.front(), ++born);
  Eigen::Vector3f sum = Eigen::Vector3f::Zero();
  for (const uint32_t i : members) {
    const Body &body = bodies[i];
    PhVector3f middle;
    pieces[i].volume(middle);
    sum +=
        (body.now.position + body.now.rotation * middle.toEigen()) * body.share;
    lump.share += body.share;
    lump.isHeld |= body.isHeld;
  }
  lump.now = {sum / std::max(lump.share, 1e-20f), frame.rotation};
  lump.before = lump.now;
  const Pose back = lump.now.inverse();
  for (const uint32_t i : members) {
    Body &body = bodies[i];
    body.id = lump.id;
    body.place = back * body.now;
  }
  lump.members = std::move(members);
  return lump;
}

// `at` in the lump's frame.
uint32_t
PhCopyBodiesComponent3d::Impl::nearestPiece(const Lump &lump,
                                            const PhVector3f &at) const {
  std::vector<std::pair<float, uint32_t>> order;
  for (const uint32_t i : lump.members) {
    const Pose in = bodies[i].place.inverse() * Pose{at.toEigen()};
    order.emplace_back(boxes[i].isValid()
                           ? std::sqrt(PhBoxTree::squaredDistance(
                                 boxes[i], PhVector3f(in.position)))
                           : std::numeric_limits<float>::max(),
                       i);
  }
  std::ranges::sort(order);
  uint32_t nearest = order.front().second;
  float best = std::numeric_limits<float>::max();
  for (const auto &[least, i] : order) {
    if (least >= best)
      break;
    const Pose in = bodies[i].place.inverse() * Pose{at.toEigen()};
    if (const float away = pieces[i].distance(PhVector3f(in.position));
        away < best) {
      best = away;
      nearest = i;
    }
  }
  return nearest;
}

int PhCopyBodiesComponent3d::Impl::lumpCalled(std::string_view id) const {
  const auto found = std::ranges::find(lumps, id, &Lump::id);
  return found == lumps.end() ? -1 : static_cast<int>(found - lumps.begin());
}

bool PhCopyBodiesComponent3d::Impl::fallApart(const std::string &owner,
                                              size_t index, Pose at) {
  auto parts = bonds.lumps(lumps[index].members);
  if (parts.size() < 2)
    return false;
  const Lump whole = std::move(lumps[index]);
  lumps.erase(lumps.begin() + static_cast<std::ptrdiff_t>(index));
  for (auto &members : parts) {
    // Where it stands as the step ends; it is shown to go there from where it
    // is.
    std::vector<Pose> shown;
    for (const uint32_t i : members) {
      shown.push_back(bodies[i].now);
      bodies[i].now = at * bodies[i].place;
    }
    Lump lump = lumpOf(owner, std::move(members), at);
    for (size_t k = 0; k < lump.members.size(); ++k)
      bodies[lump.members[k]].now = shown[k];
    lump.next = lump.now;
    if (!lump.isHeld) {
      const Eigen::Vector3f arm = lump.now.position - at.position;
      lump.linear = PhVector3f(Eigen::Vector3f(
          whole.linear.toEigen() + whole.angular.toEigen().cross(arm)));
      lump.angular = whole.angular;
    }
    lumps.push_back(std::move(lump));
  }
  areAsTold = false;
  return true;
}

// It is not shown any more.
void PhCopyBodiesComponent3d::Impl::leave(const std::string &owner,
                                          uint32_t copy) {
  const int at = lumpCalled(bodies[copy].id);
  bonds.cutOff(copy);
  if (at < 0)
    return;
  fallApart(owner, static_cast<size_t>(at), lumps[at].now);
  std::erase_if(lumps, [&](const Lump &lump) {
    return lump.members == std::vector<uint32_t>{copy};
  });
}

void PhCopyBodiesComponent3d::Impl::tellShapes(const std::string &owner) {
  colliders.clear();
  shapes.clear();
  std::unordered_set<std::string> told;
  std::map<MeshSize, std::shared_ptr<const PhMesh3d>> kept;
  for (size_t i = 0; i < bodies.size(); ++i) {
    const Body &body = bodies[i];
    if (!body.isThere())
      continue;
    for (const Part &part : parts) {
      // The one made here is round the mesh as it is drawn.
      const bool isOwn = part.collider.colliderId == kOwnPart;
      if (isOwn && part.copied != body.copied)
        continue;
      const PhVector3f &scale = body.size;
      const bool isMirrored = body.isMirrored;
      PhPhysicsColliderDesc collider = part.collider;
      // Of a piece it is the same whatever that hangs together with: a solver
      // need not make its shape anew.
      collider.colliderId =
          (isGlued ? std::format("{}#P{}", owner, i) : body.id) + "/" +
          part.collider.colliderId;
      collider.bodyId = body.id;
      PhVector3f place =
          part.collider.localTransform.position().cwiseProduct(scale);
      if (isMirrored)
        place.x() *= -1.0f;
      collider.localTransform.setPosition(place);
      // Along the shape's own axes. It cannot be askew, so one turned some odd
      // way in a copy that is longer than it is wide is nearly right.
      const Eigen::Matrix3f turn =
          part.collider.localTransform.rotation().toEigen().toRotationMatrix();
      PhVector3f size(Eigen::Vector3f(
          (turn.cwiseAbs2().transpose() * scale.toEigen())
              .cwiseProduct(
                  part.collider.localTransform.scale().toEigen().cwiseAbs())));
      // Not another size for each rounding.
      for (int axis = 0; axis < 3; ++axis)
        if (std::abs(size(axis) - 1.0f) < 1e-4f)
          size(axis) = 1.0f;

      PhCollisionShapeDesc shape = part.shape;
      if (shape.type == PhCollisionShapeType::Plane ||
          shape.type == PhCollisionShapeType::HeightField)
        size = PhVector3f(1.0f, 1.0f, 1.0f);
      else if (!phPhysicsResize(shape, size))
        shape.mesh = sized(shape.mesh, size, isMirrored, kept);
      if (size != PhVector3f(1.0f, 1.0f, 1.0f))
        shape.shapeId = std::format("{}@{},{},{}", part.shape.shapeId, size.x(),
                                    size.y(), size.z());
      if (isGlued) {
        const Pose in =
            body.place * Pose{collider.localTransform.position().toEigen(),
                              collider.localTransform.rotation().toEigen()};
        collider.localTransform.setPosition(PhVector3f(in.position));
        collider.localTransform.setRotation(PhQuaternionf(in.rotation));
      }
      collider.shapeId = shape.shapeId;
      if (told.insert(shape.shapeId).second)
        shapes.push_back(std::move(shape));
      colliders.push_back(std::move(collider));
    }
  }
  meshes = std::move(kept);
  areAsTold = true;
}

PhCopyBodiesComponent3d::PhCopyBodiesComponent3d()
    : _impl(std::make_unique<Impl>()) {
  _impl->status.setOwner(this);
  _impl->status.info("They move once the scene plays.");
}
PhCopyBodiesComponent3d::~PhCopyBodiesComponent3d() = default;

PhCopyBodyShape PhCopyBodiesComponent3d::shape() const { return _impl->shape; }
void PhCopyBodiesComponent3d::setShape(PhCopyBodyShape shape) {
  if (_impl->shape == shape)
    return;
  _impl->shape = shape;
  notifyPropertyChanged("shape");
}

float PhCopyBodiesComponent3d::strength() const { return _impl->strength; }
void PhCopyBodiesComponent3d::setStrength(float strength) {
  strength = std::max(0.0f, strength);
  if (_impl->strength == strength)
    return;
  // Glue there was none of is not put between what lies about by now.
  _impl->strength = strength;
  notifyPropertyChanged("strength");
}
float PhCopyBodiesComponent3d::spread() const { return _impl->spread; }
void PhCopyBodiesComponent3d::setSpread(float spread) {
  spread = std::clamp(spread, 0.0f, 1.0f);
  if (_impl->spread == spread)
    return;
  _impl->spread = spread;
  notifyPropertyChanged("spread");
}
float PhCopyBodiesComponent3d::within() const { return _impl->within; }
void PhCopyBodiesComponent3d::setWithin(float within) {
  within = std::max(0.0f, within);
  if (_impl->within == within)
    return;
  _impl->within = within;
  notifyPropertyChanged("within");
}
PhCopyBodyHold PhCopyBodiesComponent3d::hold() const { return _impl->hold; }
void PhCopyBodiesComponent3d::setHold(PhCopyBodyHold hold) {
  if (_impl->hold == hold)
    return;
  _impl->hold = hold;
  notifyPropertyChanged("hold");
}

void PhCopyBodiesComponent3d::shatter() {
  Impl &d = *_impl;
  if (!d.isGlued)
    return;
  d.bonds.clear();
  for (Body &body : d.bodies)
    body.isHeld = false;
  for (size_t left = d.lumps.size(); left-- > 0;) {
    d.lumps[left].isHeld = false;
    // Those it falls into come after the others.
    d.fallApart(id(), left, d.lumps[left].now);
  }
  d.areAsTold = false;
}

void PhCopyBodiesComponent3d::reset() { _impl->clear(); }

int PhCopyBodiesComponent3d::bodyCount() const { return _impl->count; }
int PhCopyBodiesComponent3d::lumpCount() const {
  return _impl->isGlued ? static_cast<int>(_impl->lumps.size()) : _impl->count;
}
PhDiagnostic PhCopyBodiesComponent3d::status() const {
  return _impl->status.get();
}

void PhCopyBodiesComponent3d::onUpdate(double deltaTime) {
  PhComponent3d::onUpdate(deltaTime);
  Impl &d = *_impl;
  auto *copies =
      node() ? node()->getEnabledComponent<PhMeshCopiesComponent3d>() : nullptr;
  if (!copies) {
    d.clear();
    d.status.info("Add it beside a Mesh Copies.");
    return;
  }
  const PhMeshCopiesComponent3d::Places &places = copies->places();
  if (!places.areKnown) {
    d.clear();
    d.status.warning(
        "Copies on a surface or on points cannot be bodies: only the GPU knows "
        "where they are. Choose another layout.");
    return;
  }

  const auto *rigid = node()->getEnabledComponent<PhRigidBodyComponent3d>();
  const PhPhysicsBodyMotion motion = d.isReplayed
                                         ? PhPhysicsBodyMotion::Kinematic
                                     : rigid ? rigid->motionType()
                                             : PhPhysicsBodyMotion::Dynamic;
  const bool isDynamic = motion == PhPhysicsBodyMotion::Dynamic;
  const bool isOther = std::exchange(d.motion, motion) != motion;
  if (isOther && d.isGlued)
    d.clear();
  const bool isNew = isOther || d.bodies.empty();
  if (isOther || d.standing != places.version) {
    d.standing = places.version;
    const size_t most = std::min<size_t>(places.copies.size(), MostBodies);
    if (d.bodies.size() != most) {
      if (d.isGlued)
        for (size_t i = most; i < d.bodies.size(); ++i)
          if (d.bodies[i].isThere())
            d.leave(id(), static_cast<uint32_t>(i));
      d.bodies.resize(most);
      d.areAsTold = false;
    }
    d.count = 0;
    Eigen::Matrix3f toNode =
        node()->worldMatrix().toEigen().topLeftCorner<3, 3>().inverse();
    if (!toNode.allFinite())
      toNode.setIdentity();
    for (size_t i = 0; i < most; ++i) {
      Body &body = d.bodies[i];
      const uint32_t copied = places.shapes.empty() ? 0 : places.shapes[i];
      if (std::exchange(body.copied, copied) != copied)
        d.areAsTold = false;
      if (body.hasEnded) {
        if (std::abs(linearOf(places.copies[i]).determinant()) > 1e-12f)
          continue;
        body.hasEnded = false;
      }
      Body held;
      held.copied = copied;
      // Physics has it: only whether it is shown is of interest.
      const bool isFree = isDynamic && body.isThere();
      if (isFree
              ? !(std::abs(linearOf(places.copies[i]).determinant()) > 1e-12f)
              : !stand(held, places.copies[i], toNode)) {
        if (body.isThere()) {
          if (d.isGlued)
            d.leave(id(), static_cast<uint32_t>(i));
          body = {};
          body.copied = copied;
          d.areAsTold = false;
        }
        continue;
      }
      ++d.count;
      if (!body.isThere()) {
        // What comes later comes on its own.
        const bool isLate = d.isGlued;
        // By how manyth this component has made: one that starts anew is
        // another to the solver, which else keeps its own idea of where a body
        // is.
        held.id = std::format("{}#{}.{}", id(), i, ++d.born);
        held.before = held.now;
        if (rigid) {
          held.linear = rigid->linearVelocity();
          held.angular = rigid->angularVelocity();
        }
        body = std::move(held);
        d.areAsTold = false;
        if (isLate)
          d.join(*this, static_cast<uint32_t>(i));
      } else if (!isDynamic) {
        // Held where it stands.
        body.before = body.now;
        body.now = held.now;
        body.stretch = held.stretch;
        if (std::exchange(body.isMirrored, held.isMirrored) != held.isMirrored)
          d.areAsTold = false;
        if (!body.size.toEigen().isApprox(held.size.toEigen(), 1e-3f) ||
            !body.own.toEigen().isApprox(held.own.toEigen(), 1e-3f)) {
          body.size = held.size;
          body.own = held.own;
          d.areAsTold = false;
        }
      }
    }
    if (!isDynamic)
      d.isSimulated = false;
    if (isDynamic && d.strength > 0.0f && !d.isGlued && isNew && d.count > 0)
      d.glue(*this);
    d.drawn.reset();
    d.putReplayed();
  }

  d.alone = d.isSimulated ? 0.0 : d.alone + deltaTime;
  if (places.copies.size() > static_cast<size_t>(MostBodies))
    d.status.warning(std::format("Only the first {} of {} copies are bodies.",
                                 MostBodies, places.copies.size()));
  else if (isDynamic && d.count > 0 && d.alone > kNoPhysicsSeconds)
    d.status.warning("Nothing moves them: the scene needs a Physics World, "
                     "and a physics plugin to work it out.");
  else if (d.isReplayed)
    d.status.ok(
        std::format("{} played back by the Simulation Cache.", d.count));
  else if (d.isGlued)
    d.status.ok(std::format("{} pieces, which hang together as {}.", d.count,
                            d.lumps.size()));
  else
    d.status.ok(
        std::format("{} {}.", d.count, d.count == 1 ? "body" : "bodies"));
}

PhCopyBodiesComponent3d::Told
PhCopyBodiesComponent3d::describe(const PhPhysicsBodyDesc &body,
                                  std::vector<Part> parts) const {
  Impl &d = *_impl;
  Told told;
  if (d.count == 0)
    return told;
  if (parts.empty())
    parts = d.ownParts(*this);
  if (!std::ranges::equal(parts, d.parts, isAlike)) {
    d.parts = std::move(parts);
    d.areAsTold = false;
  }
  if (!d.areAsTold)
    d.tellShapes(id());
  told.colliders = d.colliders;
  told.shapes = d.shapes;
  told.kicks = std::exchange(d.kicks, {});

  if (d.isGlued) {
    told.bodies.reserve(d.lumps.size());
    for (const Lump &lump : d.lumps) {
      PhPhysicsBodyDesc &desc = told.bodies.emplace_back(body);
      desc.bodyId = lump.id;
      desc.motion = lump.isHeld ? PhPhysicsBodyMotion::Static
                                : PhPhysicsBodyMotion::Dynamic;
      const Pose &at = lump.next ? *lump.next : lump.now;
      desc.worldTransform =
          PhTransformf(PhVector3f(at.position),
                       PhQuaternionf(Eigen::Quaternionf(at.rotation)));
      desc.localTransform = desc.worldTransform;
      desc.linearVelocity = lump.linear;
      desc.angularVelocity = lump.angular;
      // As heavy as they would be apart, all in all, and each by its size. The
      // rest follows from what they collide with.
      desc.mass =
          std::max(body.mass * static_cast<float>(d.glued) * lump.share, 1e-4f);
      desc.centerOfMass = desc.inertiaDiagonal = {0.0f, 0.0f, 0.0f};
      desc.fluidSemiAxes = desc.fluidCenter = {0.0f, 0.0f, 0.0f};
      desc.tellHits = lump.members.size() > 1;
    }
    return told;
  }

  told.bodies.reserve(d.count);
  for (const Body &each : d.bodies) {
    if (!each.isThere())
      continue;
    PhPhysicsBodyDesc &desc = told.bodies.emplace_back(body);
    desc.bodyId = each.id;
    desc.motion = d.motion;
    desc.worldTransform =
        PhTransformf(PhVector3f(each.now.position),
                     PhQuaternionf(Eigen::Quaternionf(each.now.rotation)));
    desc.localTransform = desc.worldTransform;
    desc.linearVelocity = each.linear;
    desc.angularVelocity = each.angular;
    // Of the same stuff, one twice as large is eight times as heavy.
    const float volume = each.own.toEigen().prod();
    if (volume != 1.0f) {
      desc.mass = std::max(body.mass * volume, 1e-4f);
      desc.inertiaDiagonal =
          body.inertiaDiagonal * std::pow(volume, 5.0f / 3.0f);
      desc.centerOfMass = body.centerOfMass.cwiseProduct(each.own);
      desc.fluidSemiAxes = body.fluidSemiAxes.cwiseProduct(each.own);
      desc.fluidCenter = body.fluidCenter.cwiseProduct(each.own);
    }
  }
  return told;
}

PhCopyBodiesComponent3d::Motion
PhCopyBodiesComponent3d::motionOf(std::string_view bodyId) const {
  const Impl &d = *_impl;
  if (d.motion != PhPhysicsBodyMotion::Dynamic)
    return {};
  if (d.isGlued) {
    const int at = d.lumpCalled(bodyId);
    if (at < 0 || d.lumps[at].isHeld)
      return {};
    return {true, d.lumps[at].linear, d.lumps[at].angular};
  }
  const auto found = std::ranges::find(d.bodies, bodyId, &Body::id);
  return found == d.bodies.end() ? Motion{}
                                 : Motion{true, found->linear, found->angular};
}

void PhCopyBodiesComponent3d::strike(std::span<const Strike> strikes,
                                     const Results &results) {
  Impl &d = *_impl;
  if (!d.isGlued || !(d.strength > 0.0f))
    return;
  std::map<std::string_view, std::vector<const Strike *>> on;
  for (const Strike &strike : strikes)
    on[strike.hit->bodyId].push_back(&strike);
  // What the glue took is what it could take, and no more: the rest is as if
  // the two had not met.
  const auto partOf = [&](float impulse) {
    return std::min(d.strength / std::max(impulse, 1e-20f), 1.0f);
  };
  const auto between = [](const PhVector3f &before, const PhVector3f &after,
                          float part) {
    return before + (after - before) * part;
  };
  std::map<std::string_view, std::pair<Motion, float>> others;
  for (const auto &[id, all] : on) {
    const int at = d.lumpCalled(id);
    if (at < 0 || d.lumps[at].members.size() < 2)
      continue;
    Lump &lump = d.lumps[at];
    const auto result = results.find(id);
    const auto pose =
        result == results.end() ? std::nullopt : poseIn(*result->second);
    const Pose stands = pose ? *pose : lump.now;
    const Pose back = stands.inverse();
    std::vector<PhPieceBonds::Blow> blows;
    float whole = 0.0f;
    for (const Strike *strike : all) {
      const float impulse = strike->hit->impulse.norm();
      const Pose in = back * Pose{strike->hit->point.toEigen()};
      blows.push_back({d.nearestPiece(lump, PhVector3f(in.position)), impulse});
      whole += impulse;
    }
    if (!d.bonds.strike(blows, d.strength, d.spread))
      continue;
    if (!lump.isHeld && result != results.end() &&
        result->second->hasVelocity) {
      const float part = partOf(whole);
      lump.linear = between(lump.linear, result->second->linearVelocity, part);
      lump.angular =
          between(lump.angular, result->second->angularVelocity, part);
    }
    if (!d.fallApart(this->id(), static_cast<size_t>(at), stands))
      continue;
    for (const Strike *strike : all)
      if (strike->other.isFree) {
        auto &[motion, impulse] = others[strike->hit->otherId];
        motion = strike->other;
        impulse += strike->hit->impulse.norm();
      }
  }
  for (const auto &[id, other] : others) {
    const auto &[before, impulse] = other;
    const auto after = results.find(id);
    if (after == results.end() || !after->second->hasVelocity ||
        !(impulse > d.strength))
      continue;
    const float part = partOf(impulse);
    d.kicks.push_back(
        {std::string(id),
         between(before.linear, after->second->linearVelocity, part),
         between(before.angular, after->second->angularVelocity, part)});
  }
}

void PhCopyBodiesComponent3d::apply(
    std::span<const PhPhysicsBodyWriteBack *const> bodies) {
  Impl &d = *_impl;
  if (d.motion != PhPhysicsBodyMotion::Dynamic || d.bodies.empty())
    return;
  if (d.isGlued) {
    std::unordered_map<std::string_view, Lump *> called;
    for (Lump &lump : d.lumps) {
      called.emplace(lump.id, &lump);
      lump.before = lump.now;
      if (lump.next)
        lump.now = *std::exchange(lump.next, std::nullopt);
    }
    for (const PhPhysicsBodyWriteBack *each : bodies) {
      const auto found = called.find(each->bodyId);
      if (found == called.end())
        continue;
      Lump &lump = *found->second;
      if (const auto pose = poseIn(*each))
        lump.now = *pose;
      if (each->hasVelocity) {
        lump.linear = each->linearVelocity;
        lump.angular = each->angularVelocity;
      }
    }
    for (const Lump &lump : d.lumps)
      for (const uint32_t i : lump.members) {
        d.bodies[i].before = d.bodies[i].now;
        d.bodies[i].now = lump.now * d.bodies[i].place;
      }
    d.isSimulated = true;
    d.share = 1.0f;
    d.drawn.reset();
    return;
  }
  for (Body &body : d.bodies)
    body.before = body.now;
  for (const PhPhysicsBodyWriteBack *each : bodies) {
    const std::string_view name = each->bodyId;
    const char *from = name.data() + name.rfind('#') + 1;
    size_t copy = 0;
    if (std::from_chars(from, name.data() + name.size(), copy).ec !=
            std::errc() ||
        copy >= d.bodies.size())
      continue;
    // A result on its way while it was put back, or hidden, is another's.
    Body &body = d.bodies[copy];
    if (body.id != name)
      continue;
    if (const auto pose = poseIn(*each))
      body.now = *pose;
    if (each->hasVelocity) {
      body.linear = each->linearVelocity;
      body.angular = each->angularVelocity;
    }
    d.isSimulated = true;
  }
  d.share = 1.0f;
  d.drawn.reset();
}

void PhCopyBodiesComponent3d::end(std::string_view bodyId) {
  Impl &d = *_impl;
  if (bodyId.empty())
    return;
  // All that hang together are one body, and end together.
  const std::string ended(bodyId);
  bool isAny = false;
  for (size_t i = 0; i < d.bodies.size(); ++i) {
    Body &body = d.bodies[i];
    if (body.id != ended)
      continue;
    if (d.isGlued)
      d.bonds.cutOff(static_cast<uint32_t>(i));
    const uint32_t copied = body.copied;
    body = {};
    body.copied = copied;
    body.hasEnded = true;
    --d.count;
    isAny = true;
  }
  if (!isAny)
    return;
  std::erase_if(d.lumps, [&](const Lump &lump) { return lump.id == ended; });
  d.isSimulated = true;
  d.areAsTold = false;
  d.drawn.reset();
}

void PhCopyBodiesComponent3d::present(float share) {
  if (_impl->share == share)
    return;
  _impl->share = share;
  _impl->drawn.reset();
}

std::shared_ptr<const std::vector<PhMeshCopy>>
PhCopyBodiesComponent3d::drawn() const {
  Impl &d = *_impl;
  if (!d.isSimulated)
    return nullptr;
  if (d.drawn)
    return d.drawn;
  auto *copies =
      node() ? node()->getEnabledComponent<PhMeshCopiesComponent3d>() : nullptr;
  if (!copies)
    return nullptr;
  auto drawn =
      std::make_shared<std::vector<PhMeshCopy>>(copies->places().copies);
  for (size_t i = 0; i < std::min(drawn->size(), d.bodies.size()); ++i) {
    const Body &body = d.bodies[i];
    if (body.hasEnded)
      std::ranges::fill((*drawn)[i].rows, 0.0f);
    if (!body.isThere())
      continue;
    const Eigen::Vector3f at =
        body.before.position +
        (body.now.position - body.before.position) * d.share;
    const Eigen::Matrix3f linear =
        body.before.rotation.slerp(d.share, body.now.rotation)
            .toRotationMatrix() *
        body.stretch;
    PhMeshCopy &out = (*drawn)[i];
    for (int row = 0; row < 3; ++row) {
      for (int column = 0; column < 3; ++column)
        out.rows[row * 4 + column] = linear(row, column);
      out.rows[row * 4 + 3] = at[row];
    }
  }
  d.drawn = std::move(drawn);
  return d.drawn;
}

// ── Written down and shown again ─────────────────────────────────────────────

uint32_t PhCopyBodiesComponent3d::recordStride() const {
  return PhRecordedPlaces::PoseStride;
}

bool PhCopyBodiesComponent3d::isSimulated() const {
  const auto *rigid =
      node() ? node()->getEnabledComponent<PhRigidBodyComponent3d>() : nullptr;
  return node() &&
         (!rigid || rigid->motionType() == PhPhysicsBodyMotion::Dynamic);
}

PhCachedSimulation3d::Record
PhCopyBodiesComponent3d::takeRecord(const PhMatrix4f &fromWorld) {
  const Impl &d = *_impl;
  std::vector<int32_t> numbers;
  numbers.reserve(d.bodies.size() * PhRecordedPlaces::PoseStride);
  for (const Body &body : d.bodies) {
    PhRecordedPlaces::Pose pose;
    pose.isThere = body.isThere();
    // As it is shown.
    pose.position = PhVector3f(
        Eigen::Vector3f(body.before.position +
                        (body.now.position - body.before.position) * d.share));
    pose.rotation = PhQuaternionf(Eigen::Quaternionf(
        body.before.rotation.slerp(d.share, body.now.rotation)));
    PhRecordedPlaces::addPose(numbers, pose.in(fromWorld));
  }
  return {PhRecordedPlaces::bytesOf(numbers), {}, 0};
}

void PhCopyBodiesComponent3d::setReplayed(bool replayed) {
  if (_impl->isReplayed == replayed)
    return;
  _impl->clear();
  _impl->isReplayed = replayed;
  _impl->replayed.clear();
}

bool PhCopyBodiesComponent3d::showRecord(const Replay &replay) {
  Impl &d = *_impl;
  if (!d.isReplayed || replay.from.empty())
    return false;
  constexpr size_t kPose = PhRecordedPlaces::PoseStride * sizeof(int32_t);
  d.replayed.resize(replay.from.size() / kPose);
  for (size_t i = 0; i < d.replayed.size(); ++i)
    d.replayed[i] = PhRecordedPlaces::poseAt(replay, i);
  d.putReplayed();
  // Until there are bodies there is nothing to compare.
  return d.bodies.empty() || d.bodies.size() == d.replayed.size();
}

void PhCopyBodiesComponent3d::Impl::putReplayed() {
  if (!isReplayed || replayed.empty() || bodies.empty())
    return;
  for (size_t i = 0; i < std::min(bodies.size(), replayed.size()); ++i) {
    if (!replayed[i].isThere)
      continue;
    bodies[i].now = {replayed[i].position.toEigen(),
                     replayed[i].rotation.toEigen()};
    bodies[i].before = bodies[i].now;
  }
  isSimulated = true;
  drawn.reset();
}

void PhCopyBodiesComponent3d::onStop() {
  _impl->clear();
  _impl->status.info("They move once the scene plays.");
  PhComponent3d::onStop();
}

void PhCopyBodiesComponent3d::onEnabledChanged(bool enabled) {
  PhComponent3d::onEnabledChanged(enabled);
  _impl->clear();
}

PH_REGISTRATION {
  PhEnum<PhCopyBodyShape>("CopyBodyShape")
      .module("Scene3d")
      .value("Box", PhCopyBodyShape::Box)
      .value("Sphere", PhCopyBodyShape::Sphere)
      .value("Hull", PhCopyBodyShape::Hull);
  PhEnum<PhCopyBodyHold>("CopyBodyHold")
      .module("Scene3d")
      .value("Nothing", PhCopyBodyHold::Nothing)
      .value("Bottom", PhCopyBodyHold::Bottom)
      .value("Top", PhCopyBodyHold::Top)
      .value("Rim", PhCopyBodyHold::Rim);

  using C = PhCopyBodiesComponent3d;
  PhType<C>("CopyBodiesComponent3d")
      .module("Scene3d")
      .constructor<>()
      .base<PhComponent3d>()
      .typeMeta(PhMeta::Label, "Copy Bodies")
      .typeMeta(PhMeta::PresetCategory, "Physics")
      .typeMeta(PhMeta::Unique)
      .typeMeta(PhMeta::Description,
                "Makes each copy of the Mesh Copies beside it a body of its "
                "own, which falls and is knocked about. A Rigid Body beside it "
                "says how each moves: Kinematic or Static they stay where they "
                "stand, and push or hold up the others.")
      .property("shape", &C::shape, &C::setShape)
      .meta(PhMeta::Description,
            "What each collides with when there is no Collider beside it: a "
            "box or a sphere round the mesh, or the mesh with its hollows "
            "filled, which takes longer.")
      .readOnlyProperty("hasGlue", &C::hasGlue)
      .meta(PhMeta::EditorVisible, false)
      .meta(PhMeta::Transient)
      .property("strength", &C::strength, &C::setStrength)
      .meta(PhMeta::Label, "Glue Strength")
      .meta(PhMeta::Description,
            "Glues copies that touch, as pieces that are whole until something "
            "strikes them harder than this, in newton seconds: a ball of 1 kg "
            "that comes with 10 m/s and stops brings 10. What they weigh "
            "together, in kilograms, rests on them with about a sixth of that "
            "in each step. 0 for no glue. Choose Hull for their shape.")
      .property("spread", &C::spread, &C::setSpread)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 1)
      .meta(PhMeta::EditorVisibleWhen, "hasGlue")
      .meta(PhMeta::Description,
            "How much of a blow comes through from each piece to the next: at "
            "0 only the glue round what is struck may go, at 1 all of it does.")
      .property("within", &C::within, &C::setWithin)
      .meta(PhMeta::Label, "Touch Within")
      .meta(PhMeta::EditorVisibleWhen, "hasGlue")
      .meta(PhMeta::Description,
            "How far from each other two may be, in metres, and still touch: "
            "at least as much as the gap between the pieces.")
      .property("hold", &C::hold, &C::setHold)
      .meta(PhMeta::EditorVisibleWhen, "hasGlue")
      .meta(PhMeta::Description,
            "Which of them stay where they stand, and so hold up what is glued "
            "to them: the lowest, the highest, or those round the edge, like a "
            "window in its frame.")
      .method("shatter", &C::shatter)
      .meta(PhMeta::Description,
            "All the glue goes at once, and nothing is held any more.")
      .method("reset", &C::reset)
      .meta(PhMeta::Description,
            "Puts them back where they stand, to start anew.")
      .readOnlyProperty("bodyCount", &C::bodyCount)
      .meta(PhMeta::Transient)
      .meta(PhMeta::Description, "How many there are while the scene plays.")
      .readOnlyProperty("lumpCount", &C::lumpCount)
      .meta(PhMeta::Transient)
      .meta(PhMeta::Description,
            "How many lumps they hang together in, with glue.")
      .readOnlyProperty("status", &C::status);
}
