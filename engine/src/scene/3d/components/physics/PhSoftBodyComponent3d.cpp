#include "scene/3d/components/physics/PhSoftBodyComponent3d.hpp"

#include "core/PhHash.hpp"
#include "core/PhImage.hpp"
#include "core/PhMeshModify.hpp"
#include "core/PhMeshParts.hpp"
#include "core/PhSoftMesh.hpp"
#include "reflection/PhReflection.hpp"
#include "resource/3d/PhMesh3dResource.hpp"
#include "resource/texture/PhTextureResource.hpp"
#include "scene/3d/PhNode3d.hpp"
#include "scene/3d/PhScene3d.hpp"
#include "scene/3d/PhShapeOutline3d.hpp"
#include "scene/3d/components/PhMeshComponent3d.hpp"
#include "scene/PhSceneMeta.hpp"

#include <algorithm>
#include <cmath>
#include <format>
#include <numbers>
#include <string>
#include <utility>

namespace {

using Form = PhSoftMesh::Form;

const PhColor kGizmoSelectedColor{1.0f, 0.6f, 0.1f, 1.0f};
constexpr const char *kWaiting = "It moves once the scene plays.";
// As long as this without a result, nobody is working on it.
constexpr double kNoPhysicsSeconds = 1.0;

struct Stuff {
  Form form;
  float weight; // kg for each m² of a sheet, each m³ of the others
  float young;  // N/m²
  float poisson;
  float thickness; // of a sheet, in what it takes to stretch and to bend it
  int points;
};

Stuff stuffOf(PhSoftBodyKind kind) {
  switch (kind) {
  case PhSoftBodyKind::Cloth:
    return {Form::Sheet, 0.2f, 1.0e6f, 0.2f, 0.001f, 600};
  case PhSoftBodyKind::Silk:
    return {Form::Sheet, 0.07f, 1.0e6f, 0.2f, 0.0003f, 900};
  case PhSoftBodyKind::Leather:
    return {Form::Sheet, 1.0f, 1.0e7f, 0.3f, 0.002f, 400};
  case PhSoftBodyKind::Rubber:
    return {Form::Sheet, 1.2f, 1.0e5f, 0.45f, 0.002f, 500};
  case PhSoftBodyKind::Cushion:
    return {Form::Solid, 60.0f, 2.0e4f, 0.3f, 0.0f, 250};
  case PhSoftBodyKind::Jelly:
    return {Form::Solid, 300.0f, 1.5e4f, 0.4f, 0.0f, 250};
  case PhSoftBodyKind::Rope:
    return {Form::Rope, 800.0f, 0.0f, 0.0f, 0.0f, 40};
  }
  return {Form::Sheet, 0.2f, 1.0e6f, 0.2f, 0.001f, 600};
}

// Where a node is and how it is turned; its size is nothing to a body.
PhTransformf poseOf(const PhNode3d &node) {
  const PhTransformf world(node.worldMatrix());
  return {world.position(), world.rotation()};
}

} // namespace

struct PhSoftBodyComponent3d::Impl {
  PhSoftBodyKind kind = PhSoftBodyKind::Cloth;
  float stiffness = 1.0f;
  float weight = 1.0f;
  float thickness = 0.01f;
  float damping = 0.3f;
  float friction = 0.5f;
  bool meetsItself = false;
  int pointCount = 0;
  PhSoftBodyHold hold = PhSoftBodyHold::Top;
  PhRef<PhNode3d> heldBy;
  PhRef<PhNode3d> holdWhere;
  PhVector3f holdSize{1.0f, 1.0f, 1.0f};
  PhRef<PhTextureResource> holdPicture;
  uint32_t layer = 1;
  uint32_t mask = 0xffffffffu;
  uint32_t forceMask = 0;
  PhStatus status;

  // What it was made of, as the mesh stood then.
  std::shared_ptr<const PhMesh3d> source;
  std::shared_ptr<const PhSoftMesh> soft; // in the world, but for `origin`
  Eigen::Matrix4f stood = Eigen::Matrix4f::Identity();
  PhVector3f origin{0.0f, 0.0f, 0.0f};
  uint64_t born = 0;
  std::string shapeId;

  // Which points are held, and where in the frame of what holds them.
  bool isHeldKnown = false;
  std::vector<PhPhysicsDeformablePin> pins;

  std::vector<PhVector3f> now; // in the world; empty before there is a result
  std::shared_ptr<PhMesh3dResource> drawn;
  double alone = 0.0;

  void clear() {
    source.reset();
    soft.reset();
    pins.clear();
    isHeldKnown = false;
    now.clear();
    drawn.reset();
    alone = 0.0;
    shapeId.clear();
  }

  int points() const {
    return pointCount > 0 ? pointCount : stuffOf(kind).points;
  }
  const PhNode3d &holder(const PhNode3d &node) const {
    return heldBy ? *heldBy.get() : node;
  }
  bool make(const PhSoftBodyComponent3d &self);
  void findHeld(const PhNode3d &node, const PhNode3d &holder);
};

// The soft shape of the mesh as it stands now. False while there is none.
bool PhSoftBodyComponent3d::Impl::make(const PhSoftBodyComponent3d &self) {
  const PhNode3d *node = self.node();
  const auto *component =
      node ? node->getEnabledComponent<PhMeshComponent3d>() : nullptr;
  if (!component) {
    clear();
    status.info("Add it beside a Mesh.");
    return false;
  }
  const auto given = component->mesh();
  std::shared_ptr<const PhMesh3d> mesh = given ? given->mesh() : nullptr;
  if (!mesh || !mesh->isValid()) {
    clear();
    status.info(given ? "The mesh is still being loaded."
                      : "The Mesh beside it has none chosen.");
    return false;
  }
  const Eigen::Matrix4f stands = node->worldMatrix().toEigen();
  const PhScene *scene = node->scene();
  const bool isPlaying = scene && scene->isRunning();
  // Once it plays, it is physics' where it is.
  if (soft && source == mesh && (isPlaying || stands == stood))
    return true;
  clear();

  const Eigen::Matrix3f linear = stands.topLeftCorner<3, 3>();
  if (!stands.allFinite() || !(std::abs(linear.determinant()) > 1e-15f)) {
    status.warning("It is squashed flat: none of its sizes may be 0.");
    return false;
  }
  const Eigen::Matrix3f turn = linear.inverse().transpose();
  auto placed = std::make_shared<PhMesh3d>(*mesh);
  std::vector<PhMesh3d::Vertex> vertices(mesh->vertices().begin(),
                                         mesh->vertices().end());
  for (PhMesh3d::Vertex &vertex : vertices) {
    vertex.position =
        PhVector3f(Eigen::Vector3f(linear * vertex.position.toEigen()));
    vertex.normal = PhVector3f(
        Eigen::Vector3f((turn * vertex.normal.toEigen()).stableNormalized()));
  }
  placed->setVertexData(
      PhByteArray(reinterpret_cast<const uint8_t *>(vertices.data()),
                  vertices.size() * sizeof(PhMesh3d::Vertex)),
      static_cast<uint32_t>(vertices.size()));
  soft = PhSoftMesh::make(*placed, stuffOf(kind).form, points());
  if (!soft) {
    status.error(mesh->topology() == PhMesh3d::Topology::Lines
                     ? "The mesh is lines, which have no surface."
                     : "There is nothing in the mesh to make soft.");
    return false;
  }
  source = std::move(mesh);
  stood = stands;
  origin = PhVector3f(Eigen::Vector3f(stands.topRightCorner<3, 1>()));
  // Another to the solver than the one before.
  shapeId = std::format("{}~{}", self.id(), ++born);
  return true;
}

void PhSoftBodyComponent3d::Impl::findHeld(const PhNode3d &node,
                                           const PhNode3d &holder) {
  if (isHeldKnown)
    return;
  const auto &points = soft->points();
  std::vector<char> isHeld(points.size(), 0);
  switch (hold) {
  case PhSoftBodyHold::Nothing:
    break;
  case PhSoftBodyHold::Top: {
    float low = points.front().y(), high = low;
    for (const PhVector3f &point : points) {
      low = std::min(low, point.y());
      high = std::max(high, point.y());
    }
    const float from = high - std::max(0.01f * (high - low), 1e-4f);
    for (size_t i = 0; i < points.size(); ++i)
      isHeld[i] = points[i].y() >= from;
    break;
  }
  case PhSoftBodyHold::Area: {
    const PhNode3d &area = holdWhere ? *holdWhere.get() : node;
    // As it stands now for another node, and as the mesh stood for its own.
    const Eigen::Matrix4f frame =
        &area == &node ? stood : area.worldMatrix().toEigen();
    if (!(std::abs(frame.determinant()) > 1e-18f))
      break;
    const Eigen::Matrix4f to = frame.inverse();
    const Eigen::Array3f half =
        holdSize.toEigen().array() * 0.5f + Eigen::Array3f::Constant(1e-5f);
    for (size_t i = 0; i < points.size(); ++i) {
      const Eigen::Vector3f at =
          (to * (points[i] + origin).toEigen().homogeneous()).head<3>();
      isHeld[i] = (at.array().abs() <= half).all();
    }
    break;
  }
  case PhSoftBodyHold::Picture: {
    const auto image = holdPicture ? holdPicture->acquireImage() : nullptr;
    // Not known until it can be read, and nothing is held as long.
    if (!image || !image->isValid()) {
      pins.clear();
      return;
    }
    for (size_t i = 0; i < points.size(); ++i)
      isHeld[i] = PhMeshModify::brightness(*image, soft->texCoords()[i]) > 0.5f;
    break;
  }
  }
  const PhTransformf pose = poseOf(holder);
  const PhQuaternionf back = pose.rotation().conjugate();
  pins.clear();
  for (size_t i = 0; i < points.size(); ++i)
    if (isHeld[i])
      pins.push_back({static_cast<uint32_t>(i), shapeId + "/holder",
                      PhVector3f(back * PhVector3f(points[i] + origin -
                                                   pose.position()))});
  isHeldKnown = true;
}

PhSoftBodyComponent3d::PhSoftBodyComponent3d()
    : _impl(std::make_unique<Impl>()) {
  _impl->status.setOwner(this);
  _impl->status.info(kWaiting);
}
PhSoftBodyComponent3d::~PhSoftBodyComponent3d() = default;

// ── What is chosen ───────────────────────────────────────────────────────────

PhSoftBodyKind PhSoftBodyComponent3d::kind() const { return _impl->kind; }
void PhSoftBodyComponent3d::setKind(PhSoftBodyKind kind) {
  if (_impl->kind == kind)
    return;
  _impl->kind = kind;
  _impl->clear();
  notifyPropertyChanged("kind");
}
float PhSoftBodyComponent3d::stiffness() const { return _impl->stiffness; }
void PhSoftBodyComponent3d::setStiffness(float times) {
  times = std::clamp(times, 0.001f, 1000.0f);
  if (_impl->stiffness == times)
    return;
  _impl->stiffness = times;
  notifyPropertyChanged("stiffness");
}
float PhSoftBodyComponent3d::weight() const { return _impl->weight; }
void PhSoftBodyComponent3d::setWeight(float times) {
  times = std::clamp(times, 0.001f, 1000.0f);
  if (_impl->weight == times)
    return;
  _impl->weight = times;
  notifyPropertyChanged("weight");
}
float PhSoftBodyComponent3d::thickness() const { return _impl->thickness; }
void PhSoftBodyComponent3d::setThickness(float metres) {
  metres = std::max(metres, 0.0f);
  if (_impl->thickness == metres)
    return;
  _impl->thickness = metres;
  notifyPropertyChanged("thickness");
}
float PhSoftBodyComponent3d::damping() const { return _impl->damping; }
void PhSoftBodyComponent3d::setDamping(float perSecond) {
  perSecond = std::max(perSecond, 0.0f);
  if (_impl->damping == perSecond)
    return;
  _impl->damping = perSecond;
  notifyPropertyChanged("damping");
}
float PhSoftBodyComponent3d::friction() const { return _impl->friction; }
void PhSoftBodyComponent3d::setFriction(float friction) {
  friction = std::max(friction, 0.0f);
  if (_impl->friction == friction)
    return;
  _impl->friction = friction;
  notifyPropertyChanged("friction");
}
bool PhSoftBodyComponent3d::meetsItself() const { return _impl->meetsItself; }
void PhSoftBodyComponent3d::setMeetsItself(bool meets) {
  if (_impl->meetsItself == meets)
    return;
  _impl->meetsItself = meets;
  notifyPropertyChanged("meetsItself");
}
int PhSoftBodyComponent3d::pointCount() const { return _impl->pointCount; }
void PhSoftBodyComponent3d::setPointCount(int points) {
  points = std::clamp(points, 0, MostPoints);
  if (_impl->pointCount == points)
    return;
  _impl->pointCount = points;
  _impl->clear();
  notifyPropertyChanged("pointCount");
}
PhSoftBodyHold PhSoftBodyComponent3d::hold() const { return _impl->hold; }
void PhSoftBodyComponent3d::setHold(PhSoftBodyHold hold) {
  if (_impl->hold == hold)
    return;
  _impl->hold = hold;
  _impl->clear();
  notifyPropertyChanged("hold");
}
PhRef<PhNode3d> PhSoftBodyComponent3d::heldBy() const { return _impl->heldBy; }
void PhSoftBodyComponent3d::setHeldBy(PhRef<PhNode3d> node) {
  if (_impl->heldBy.get() == node.get())
    return;
  _impl->heldBy = std::move(node);
  _impl->clear();
  notifyPropertyChanged("heldBy");
}
PhRef<PhNode3d> PhSoftBodyComponent3d::holdWhere() const {
  return _impl->holdWhere;
}
void PhSoftBodyComponent3d::setHoldWhere(PhRef<PhNode3d> node) {
  if (_impl->holdWhere.get() == node.get())
    return;
  _impl->holdWhere = std::move(node);
  _impl->clear();
  notifyPropertyChanged("holdWhere");
}
PhVector3f PhSoftBodyComponent3d::holdSize() const { return _impl->holdSize; }
void PhSoftBodyComponent3d::setHoldSize(const PhVector3f &size) {
  const PhVector3f held(size.toEigen().cwiseMax(0.0f));
  if (_impl->holdSize == held)
    return;
  _impl->holdSize = held;
  _impl->clear();
  notifyPropertyChanged("holdSize");
}
PhRef<PhTextureResource> PhSoftBodyComponent3d::holdPicture() const {
  return _impl->holdPicture;
}
void PhSoftBodyComponent3d::setHoldPicture(PhRef<PhTextureResource> picture) {
  if (_impl->holdPicture.get() == picture.get())
    return;
  _impl->holdPicture = std::move(picture);
  _impl->clear();
  notifyPropertyChanged("holdPicture");
}
uint32_t PhSoftBodyComponent3d::layer() const { return _impl->layer; }
void PhSoftBodyComponent3d::setLayer(uint32_t layer) {
  if (_impl->layer == layer)
    return;
  _impl->layer = layer;
  notifyPropertyChanged("layer");
}
uint32_t PhSoftBodyComponent3d::mask() const { return _impl->mask; }
void PhSoftBodyComponent3d::setMask(uint32_t mask) {
  if (_impl->mask == mask)
    return;
  _impl->mask = mask;
  notifyPropertyChanged("mask");
}
uint32_t PhSoftBodyComponent3d::forceMask() const { return _impl->forceMask; }
void PhSoftBodyComponent3d::setForceMask(uint32_t mask) {
  if (_impl->forceMask == mask)
    return;
  _impl->forceMask = mask;
  notifyPropertyChanged("forceMask");
}

void PhSoftBodyComponent3d::reset() { _impl->clear(); }
PhDiagnostic PhSoftBodyComponent3d::status() const {
  return _impl->status.get();
}

// ── For the scene ────────────────────────────────────────────────────────────

uint64_t PhSoftBodyComponent3d::described() {
  Impl &d = *_impl;
  if (isReplayed() || !d.make(*this))
    return 0;
  d.findHeld(*node(), d.holder(*node()));
  PhHash::Stream stream;
  stream << propertyRevision() << d.born << d.isHeldKnown;
  return stream.value();
}

std::optional<PhPhysicsDeformableDesc> PhSoftBodyComponent3d::describe() {
  Impl &d = *_impl;
  if (isReplayed() || !d.soft || !node())
    return std::nullopt;
  const Stuff stuff = stuffOf(d.kind);
  PhPhysicsDeformableDesc shape;
  shape.deformableId = d.shapeId;
  shape.nodeId = node()->id();
  shape.worldTransform.setPosition(d.origin);
  shape.vertices = d.soft->points();
  shape.elements = d.soft->elements();
  shape.pins = d.pins;
  // By what pulls them there, where a solver has it: MuJoCo has nothing
  // elastic that is one piece with a body that is moved about.
  for (const auto &pin : d.pins)
    shape.softPins.push_back(pin.vertex);
  shape.softPinSolref = {0.005f, 1.0f};
  shape.layer = d.layer;
  shape.mask = d.mask;
  shape.friction = {d.friction, 0.005f, 0.0001f};
  shape.selfCollision = d.meetsItself
                            ? PhPhysicsDeformableSelfCollision::Automatic
                            : PhPhysicsDeformableSelfCollision::None;
  // What stretches and bends it gives some of that away; most is lost to the
  // air, by each point.
  shape.elasticDamping = 0.01f * d.damping;
  shape.radius = d.thickness;
  shape.young = stuff.young * d.stiffness;
  shape.poisson = stuff.poisson;
  float mass = stuff.weight * d.weight * d.soft->extent();
  switch (stuff.form) {
  case Form::Sheet:
    shape.dimension = 2;
    shape.thickness = stuff.thickness;
    shape.elastic2d = PhPhysicsDeformableElastic2d::Both;
    break;
  case Form::Solid:
    shape.dimension = 3;
    break;
  case Form::Rope: {
    shape.dimension = 1;
    // It bends but does not get longer.
    shape.equality = PhPhysicsDeformableEquality::Edge;
    shape.edgeSolref = {0.006f, 1.0f};
    const float radius = std::max(d.soft->radius(), 0.001f);
    shape.radius = radius + d.thickness;
    mass *= std::numbers::pi_v<float> * radius * radius;
    break;
  }
  }
  shape.mass = std::max(mass, 1e-5f);
  shape.vertexDamping = d.damping * shape.mass / float(shape.vertices.size());
  return shape;
}

std::optional<PhPhysicsBodyDesc> PhSoftBodyComponent3d::holder() const {
  if (_impl->pins.empty() || !node())
    return std::nullopt;
  PhPhysicsBodyDesc body;
  body.bodyId = _impl->pins.front().bodyId;
  body.motion = PhPhysicsBodyMotion::Kinematic;
  body.worldTransform = body.localTransform = poseOf(_impl->holder(*node()));
  return body;
}

std::vector<PhVector3f> PhSoftBodyComponent3d::worldVertices() const {
  if (!_impl->now.empty() || !_impl->soft)
    return _impl->now;
  std::vector<PhVector3f> places = _impl->soft->points();
  for (PhVector3f &place : places)
    place += _impl->origin;
  return places;
}

bool PhSoftBodyComponent3d::isCalled(std::string_view shapeId) const {
  return !shapeId.empty() && shapeId == _impl->shapeId;
}

void PhSoftBodyComponent3d::applyWorldVertices(
    const std::vector<PhVector3f> &vertices) {
  Impl &d = *_impl;
  if (!node() || !d.soft || vertices.size() != d.soft->points().size() ||
      std::ranges::any_of(vertices, [](const PhVector3f &at) {
        return !at.toEigen().allFinite();
      }))
    return;
  d.now = vertices;
  d.alone = 0.0;
  std::vector<PhVector3f> points(vertices);
  for (PhVector3f &point : points)
    point = PhVector3f(point - d.origin);
  std::vector<PhMesh3d::Vertex> drawn;
  d.soft->place(points, drawn);
  // From the world to where the node is by now.
  const Eigen::Matrix4f world = node()->worldMatrix().toEigen();
  const Eigen::Matrix3f linear = world.topLeftCorner<3, 3>();
  if (!(std::abs(linear.determinant()) > 1e-15f))
    return;
  const Eigen::Matrix3f back = linear.inverse();
  const Eigen::Vector3f from =
      d.origin.toEigen() - world.topRightCorner<3, 1>();
  for (PhMesh3d::Vertex &vertex : drawn) {
    vertex.position =
        PhVector3f(Eigen::Vector3f(back * (vertex.position.toEigen() + from)));
    vertex.normal = PhVector3f(Eigen::Vector3f(
        (linear.transpose() * vertex.normal.toEigen()).stableNormalized()));
  }
  if (!d.drawn)
    d.drawn = std::make_shared<PhMesh3dResource>();
  d.drawn->setMesh(
      PhMeshParts::meshOf(drawn, d.soft->indices(), d.soft->ranges()));
  d.drawn->prepareGpuResources();
}

PhMesh3dResource *PhSoftBodyComponent3d::deformedMesh() const {
  return _impl->drawn.get();
}

void PhSoftBodyComponent3d::onUpdate(double deltaTime) {
  PhComponent3d::onUpdate(deltaTime);
  Impl &d = *_impl;
  if (!d.make(*this))
    return;
  if (isReplayed()) {
    d.status.ok("Played back by the Simulation Cache.");
    return;
  }
  d.alone += deltaTime;
  const size_t points = d.soft->points().size(), held = d.pins.size();
  if (d.alone > kNoPhysicsSeconds)
    d.status.warning("Nothing moves it: the scene needs a Physics World, and a "
                     "physics plugin that works out soft bodies.");
  else if (d.hold == PhSoftBodyHold::Picture && !d.holdPicture)
    d.status.info("Choose the picture that says what is held.");
  else if (d.hold != PhSoftBodyHold::Nothing && !d.isHeldKnown)
    d.status.info("Finding what is held.");
  else if (d.hold != PhSoftBodyHold::Nothing && held == 0)
    d.status.warning("Nothing of it is held, though Hold asks for it.");
  else if (held == points)
    d.status.warning("All of it is held, so none of it can move. A flat mesh "
                     "that lies has no upper edge: choose Area for Hold.");
  else
    d.status.ok(std::format("{} points, {} of them held.", points, held));
}

bool PhSoftBodyComponent3d::makeShape() { return _impl->make(*this); }

void PhSoftBodyComponent3d::onStop() {
  _impl->clear();
  _impl->status.info(kWaiting);
  PhComponent3d::onStop();
}

void PhSoftBodyComponent3d::onUnload() {
  _impl->clear();
  PhComponent3d::onUnload();
}

void PhSoftBodyComponent3d::onEnabledChanged(bool enabled) {
  PhComponent3d::onEnabledChanged(enabled);
  _impl->clear();
}

void PhSoftBodyComponent3d::renderGizmo(const PhEditorDrawContext &context) {
  if (!context.selected || _impl->hold != PhSoftBodyHold::Area || !node())
    return;
  const PhNode3d *area = _impl->holdWhere ? _impl->holdWhere.get() : node();
  const PhMatrix4f world = area->worldMatrix();
  PhShapeOutline3d{context.batch, world, kGizmoSelectedColor}.box(
      _impl->holdSize);
}

PH_REGISTRATION {
  PhEnum<PhSoftBodyKind>("SoftBodyKind")
      .module("Scene3d")
      .value("Cloth", PhSoftBodyKind::Cloth)
      .value("Silk", PhSoftBodyKind::Silk)
      .value("Leather", PhSoftBodyKind::Leather)
      .value("Rubber", PhSoftBodyKind::Rubber)
      .value("Cushion", PhSoftBodyKind::Cushion)
      .value("Jelly", PhSoftBodyKind::Jelly)
      .value("Rope", PhSoftBodyKind::Rope);
  PhEnum<PhSoftBodyHold>("SoftBodyHold")
      .module("Scene3d")
      .value("Nothing", PhSoftBodyHold::Nothing)
      .value("Top", PhSoftBodyHold::Top)
      .value("Area", PhSoftBodyHold::Area)
      .value("Picture", PhSoftBodyHold::Picture);

  using C = PhSoftBodyComponent3d;
  PhType<C>("SoftBodyComponent3d")
      .module("Scene3d")
      .constructor<>()
      .base<PhComponent3d>()
      .typeMeta(PhMeta::Label, "Soft Body")
      .typeMeta(PhMeta::PresetCategory, "Physics")
      .typeMeta(PhMeta::RequiresComponents, "MeshComponent3d")
      .typeMeta(PhMeta::RequiresFeature, "Deformables")
      .typeMeta(PhMeta::Unique)
      .typeMeta(PhMeta::Description,
                "Makes the Mesh beside it cloth, rubber, a cushion or a rope: "
                "it hangs, folds and is blown about while the scene plays, and "
                "what is held of it goes with a node.")
      .property("kind", &C::kind, &C::setKind)
      .meta(
          PhMeta::Description,
          "What it is made of. Cloth, Silk, Leather and Rubber are the "
          "surface of the mesh, Cushion and Jelly what is within it, and Rope "
          "goes the way it is longest.")
      .property("hold", &C::hold, &C::setHold)
      .meta(PhMeta::Description,
            "What of it stays where it is held: its upper edge, what is in a "
            "box, or where a picture on it is white.")
      .property("heldBy", &C::heldBy, &C::setHeldBy)
      .meta(PhMeta::Description,
            "The node what is held goes with, such as a hand or a pole. With "
            "none, this one.")
      .property("holdWhere", &C::holdWhere, &C::setHoldWhere)
      .meta(PhMeta::EditorVisibleWhen, "hold")
      .meta(PhMeta::EditorVisibleEquals, PhSoftBodyHold::Area)
      .meta(PhMeta::Description,
            "The node the box lies about, to be moved, turned and sized with "
            "it. With none, this one.")
      .property("holdSize", &C::holdSize, &C::setHoldSize)
      .meta(PhMeta::EditorVisibleWhen, "hold")
      .meta(PhMeta::EditorVisibleEquals, PhSoftBodyHold::Area)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Step, 0.05)
      .meta(PhMeta::Unit, "m")
      .meta(PhMeta::Description, "The box's, from side to side.")
      .property("holdPicture", &C::holdPicture, &C::setHoldPicture)
      .meta(PhMeta::EditorVisibleWhen, "hold")
      .meta(PhMeta::EditorVisibleEquals, PhSoftBodyHold::Picture)
      .meta(PhMeta::Description,
            "Laid on by the mesh's texture coordinates: what is white is held.")
      .property("stiffness", &C::stiffness, &C::setStiffness)
      .meta(PhMeta::Min, 0.001)
      .meta(PhMeta::Step, 0.1)
      .meta(PhMeta::Unit, "x")
      .meta(PhMeta::Description,
            "How much stiffer than is usual for its kind. A Rope does not get "
            "longer, whatever this is.")
      .property("weight", &C::weight, &C::setWeight)
      .meta(PhMeta::Min, 0.001)
      .meta(PhMeta::Step, 0.1)
      .meta(PhMeta::Unit, "x")
      .meta(PhMeta::Description,
            "How much heavier than is usual for its kind and size.")
      .property("thickness", &C::thickness, &C::setThickness)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Step, 0.005)
      .meta(PhMeta::Unit, "m")
      .meta(PhMeta::Description,
            "How far it keeps from what it lies on. More, where something "
            "shows through it.")
      .property("damping", &C::damping, &C::setDamping)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Step, 0.1)
      .meta(PhMeta::Unit, "/s")
      .meta(PhMeta::Description, "How soon it comes to rest.")
      .property("friction", &C::friction, &C::setFriction)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Step, 0.05)
      .property("meetsItself", &C::meetsItself, &C::setMeetsItself)
      .meta(PhMeta::Label, "Meets Itself")
      .meta(PhMeta::Description,
            "Its folds do not go through one another. Takes much longer, and "
            "Jolt does not have it.")
      .property("pointCount", &C::pointCount, &C::setPointCount)
      .meta(PhMeta::Label, "Points")
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, C::MostPoints)
      .meta(PhMeta::Description,
            "How many points of it are worked out at most: more for finer "
            "folds, fewer to be quicker. 0 chooses for its kind.")
      .property("forceMask", &C::forceMask, &C::setForceMask)
      .meta(PhMeta::RequiresFeature, "Forces")
      .meta(PhMeta::Description,
            "Which of the scene's Particle Forces move it, a bit for each "
            "group; 0 for none. They move each part of it as they are there.")
      .property("layer", &C::layer, &C::setLayer)
      .property("mask", &C::mask, &C::setMask)
      .method("reset", &C::reset)
      .meta(PhMeta::ComponentAction, "Start Again")
      .meta(PhMeta::Description, "Back to how the mesh stands, to start anew.")
      .readOnlyProperty("status", &C::status);
}
