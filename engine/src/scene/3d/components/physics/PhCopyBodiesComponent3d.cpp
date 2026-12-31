#include "scene/3d/components/physics/PhCopyBodiesComponent3d.hpp"

#include "core/PhMesh3d.hpp"
#include "math/PhMatrix.hpp"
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
#include <map>
#include <tuple>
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
  // Of the copy alone, without the node's: what the node's scale is to a
  // Collider and to a Rigid Body, which is nothing.
  PhVector3f own{1.0f, 1.0f, 1.0f};
  // From the body to the mesh as it is drawn: how large, and which way askew.
  Eigen::Matrix3f stretch = Eigen::Matrix3f::Identity();
  bool isMirrored = false; // along x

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
                      t.rotation().z());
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

  std::vector<Body> bodies; // one for each copy, those there are none of too
  PhPhysicsBodyMotion motion = PhPhysicsBodyMotion::Dynamic;
  uint64_t standing = 0; // the version of the places they were last held to
  uint64_t born = 0;
  int count = 0;
  double alone = 0.0;
  bool isSimulated = false;
  float share = 1.0f;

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
  void tellShapes();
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
  std::vector<PhMesh3d::Vertex> vertices(mesh->vertices().begin(),
                                         mesh->vertices().end());
  for (PhMesh3d::Vertex &vertex : vertices)
    vertex.position = vertex.position.cwiseProduct(size);
  auto made = std::make_shared<PhMesh3d>(*mesh);
  made->setVertexData(
      PhByteArray(reinterpret_cast<const uint8_t *>(vertices.data()),
                  vertices.size() * sizeof(PhMesh3d::Vertex)),
      mesh->vertexCount());
  return kept[key] = std::move(made);
}

void PhCopyBodiesComponent3d::Impl::tellShapes() {
  colliders.clear();
  shapes.clear();
  std::unordered_set<std::string> told;
  std::map<MeshSize, std::shared_ptr<const PhMesh3d>> kept;
  for (const Body &body : bodies) {
    if (!body.isThere())
      continue;
    for (const Part &part : parts) {
      // The one made here is round the mesh as it is drawn.
      const bool isOwn = part.collider.colliderId == kOwnPart;
      if (isOwn && part.copied != body.copied)
        continue;
      PhVector3f scale = isOwn ? body.size : body.own;
      const bool isMirrored = isOwn && body.isMirrored;
      PhPhysicsColliderDesc collider = part.collider;
      collider.colliderId = body.id + "/" + part.collider.colliderId;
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
      PhVector3f size(
          Eigen::Vector3f(turn.cwiseAbs2().transpose() * scale.toEigen()));

      PhCollisionShapeDesc shape = part.shape;
      switch (shape.type) {
      case PhCollisionShapeType::Box:
      case PhCollisionShapeType::Ellipsoid:
        shape.halfExtents = shape.halfExtents.cwiseProduct(size);
        break;
      case PhCollisionShapeType::Sphere:
        shape.radius *= size.toEigen().maxCoeff();
        break;
      case PhCollisionShapeType::Capsule:
      case PhCollisionShapeType::Cylinder:
        shape.radius *= std::max(size.x(), size.z());
        shape.height *= size.y();
        break;
      case PhCollisionShapeType::ConvexHull:
      case PhCollisionShapeType::TriangleMesh:
        shape.mesh = sized(shape.mesh, size, isMirrored, kept);
        break;
      case PhCollisionShapeType::Plane:
      case PhCollisionShapeType::HeightField:
        size = PhVector3f(1.0f, 1.0f, 1.0f);
        break;
      }
      if (size != PhVector3f(1.0f, 1.0f, 1.0f))
        shape.shapeId = std::format("{}@{},{},{}", part.shape.shapeId, size.x(),
                                    size.y(), size.z());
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

void PhCopyBodiesComponent3d::reset() { _impl->clear(); }

int PhCopyBodiesComponent3d::bodyCount() const { return _impl->count; }
PhDiagnostic PhCopyBodiesComponent3d::status() const {
  return _impl->status.get();
}

// "<component>#<copy>.<how manyth body this component has made>": one that
// starts anew is another to the solver, which else keeps its own idea of where
// a body is.
std::string_view PhCopyBodiesComponent3d::ownerOf(std::string_view bodyId) {
  const size_t mark = bodyId.rfind('#');
  if (mark == std::string_view::npos)
    return {};
  return bodyId.substr(0, mark);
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
  const PhPhysicsBodyMotion motion =
      rigid ? rigid->motionType() : PhPhysicsBodyMotion::Dynamic;
  const bool isDynamic = motion == PhPhysicsBodyMotion::Dynamic;
  const bool isOther = std::exchange(d.motion, motion) != motion;
  if (isOther || d.standing != places.version) {
    d.standing = places.version;
    const size_t most = std::min<size_t>(places.copies.size(), MostBodies);
    if (d.bodies.size() != most) {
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
          body = {};
          body.copied = copied;
          d.areAsTold = false;
        }
        continue;
      }
      ++d.count;
      if (!body.isThere()) {
        held.id = std::format("{}#{}.{}", id(), i, ++d.born);
        held.before = held.now;
        if (rigid) {
          held.linear = rigid->linearVelocity();
          held.angular = rigid->angularVelocity();
        }
        body = std::move(held);
        d.areAsTold = false;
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
    d.drawn.reset();
  }

  d.alone = d.isSimulated ? 0.0 : d.alone + deltaTime;
  if (places.copies.size() > static_cast<size_t>(MostBodies))
    d.status.warning(std::format("Only the first {} of {} copies are bodies.",
                                 MostBodies, places.copies.size()));
  else if (isDynamic && d.count > 0 && d.alone > kNoPhysicsSeconds)
    d.status.warning("Nothing moves them: the scene needs a Physics World, "
                     "and a physics plugin to work it out.");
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
    d.tellShapes();
  told.colliders = d.colliders;
  told.shapes = d.shapes;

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

void PhCopyBodiesComponent3d::apply(
    std::span<const PhPhysicsBodyWriteBack *const> bodies) {
  Impl &d = *_impl;
  if (d.motion != PhPhysicsBodyMotion::Dynamic || d.bodies.empty())
    return;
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
    if (each->hasTransform) {
      const PhTransformf &pose =
          each->transformIsWorld ? each->worldTransform : each->localTransform;
      if (pose.position().toEigen().allFinite() &&
          pose.rotation().toEigen().coeffs().allFinite()) {
        body.now.position = pose.position().toEigen();
        body.now.rotation = pose.rotation().toEigen();
      }
    }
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
  const auto found = std::ranges::find(d.bodies, bodyId, &Body::id);
  if (bodyId.empty() || found == d.bodies.end())
    return;
  const uint32_t copied = found->copied;
  *found = {};
  found->copied = copied;
  found->hasEnded = true;
  --d.count;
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
      .method("reset", &C::reset)
      .meta(PhMeta::Description,
            "Puts them back where they stand, to start anew.")
      .readOnlyProperty("bodyCount", &C::bodyCount)
      .meta(PhMeta::Transient)
      .meta(PhMeta::Description, "How many there are while the scene plays.")
      .readOnlyProperty("status", &C::status);
}
