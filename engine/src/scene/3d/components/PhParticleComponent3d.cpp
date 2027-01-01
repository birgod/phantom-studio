#include "scene/3d/components/PhParticleComponent3d.hpp"

#include "PhEngine.hpp"
#include "core/PhHash.hpp"
#include "gpu/PhGpuCommandBuffer.hpp"
#include "gpu/PhGpuDevice.hpp"
#include "gpu/PhGpuServer.hpp"
#include "reflection/PhReflection.hpp"
#include "render/PhMeshDepth.hpp"
#include "render/PhMeshPlacements.hpp"
#include "render/PhParticleRecord.hpp"
#include "render/PhPrimitiveBatch.hpp"
#include "resource/3d/PhMesh3dResource.hpp"
#include "resource/3d/PhPbrMaterial3dResource.hpp"
#include "resource/3d/PhPointCloudResource.hpp"
#include "resource/3d/PhSurfaceMaterial3dResource.hpp"
#include "scene/3d/PhNode3d.hpp"
#include "scene/3d/PhParticleSurroundings3d.hpp"
#include "scene/3d/PhPlacedMeshDraw3d.hpp"
#include "scene/3d/PhShapeOutline3d.hpp"
#include "scene/3d/PhShownPoints3d.hpp"
#include "scene/3d/components/PhMeshComponent3d.hpp"
#include "scene/3d/components/PhWaterSurfaceComponent3d.hpp"
#include "scene/PhSceneMeta.hpp"

#include <algorithm>
#include <cmath>
#include <functional>
#include <map>
#include <mutex>
#include <numbers>
#include <span>
#include <string>
#include <utility>

namespace {

// White, and the orange every selected gizmo turns.
const PhColor kGizmoColor{1.0f, 1.0f, 1.0f, 1.0f};
const PhColor kGizmoSelectedColor{1.0f, 0.6f, 0.1f, 1.0f};
constexpr float kGizmoWidthPx = 2.0f;
// The marker: a spray of dots, all of it clickable.
constexpr float kMarkerRadiusPx = 20.0f;
constexpr float kPi = std::numbers::pi_v<float>;

PhVector3f originOf(const PhMatrix4f &world) {
  return {world(0, 3), world(1, 3), world(2, 3)};
}

// Those born of another's particles, by their scene, for that one to find.
// Scenes run on threads of their own.
struct Roll {
  std::mutex mutex;
  std::map<PhParticleComponent3d *, const PhScene *> following;
};
Roll &roll() {
  static Roll roll;
  return roll;
}

// More than anybody would have born one of another.
constexpr int kMostInARow = 32;

// A shape's outline, in the emitter's own space.
struct Outline : PhShapeOutline3d {
  // Where those that set off from a circle of `radius`, leaning out as far as
  // `lean`, are after `length`.
  void launch(float radius, float lean, float length) const {
    const PhVector3f x = PhVector3f::UnitX(), y = PhVector3f::UnitY(),
                     z = PhVector3f::UnitZ();
    const float height = std::cos(lean) * length;
    const float reach = radius + std::sin(lean) * length;
    circle(PhVector3f::Zero(), x, z, radius);
    circle(y * height, x, z, reach);
    for (const PhVector3f &out : {x, z, PhVector3f(-x), PhVector3f(-z)})
      line(out * radius, out * reach + y * height);
  }
};

} // namespace

PhParticleComponent3d::PhParticleComponent3d()
    : _plain(std::make_shared<PhPbrMaterial3dResource>()) {}
PhParticleComponent3d::~PhParticleComponent3d() {
  const std::lock_guard lock(roll().mutex);
  roll().following.erase(this);
}

void PhParticleComponent3d::setSourceEvent(PhParticleEvent event) {
  if (_sourceEvent == event)
    return;
  _sourceEvent = event;
  sourceChanged("sourceEvent");
}

void PhParticleComponent3d::setInheritVelocity(float part) {
  if (_inheritVelocity == part)
    return;
  _inheritVelocity = part;
  sourceChanged("inheritVelocity");
}

void PhParticleComponent3d::setSplashSpeed(float speed) {
  speed = std::max(speed, 0.01f);
  if (_splashSpeed == speed)
    return;
  _splashSpeed = speed;
  sourceChanged("splashSpeed");
}

PhParticleComponent3d *PhParticleComponent3d::leader() const {
  auto *owner = source().get();
  if (!owner || owner->getComponent<PhMeshComponent3d>())
    return nullptr;
  auto *leader = owner->getComponent<PhParticleComponent3d>();
  return leader == this ? nullptr : leader;
}

bool PhParticleComponent3d::isShown() const {
  return isEnabled() && node() && node()->isActiveInHierarchy();
}

PhParticleComponent3d *PhParticleComponent3d::firstLeader() {
  PhParticleComponent3d *first = this;
  for (int i = 0; i < kMostInARow; ++i) {
    if (!first->isShown())
      return nullptr;
    auto *next = first->leader();
    if (!next)
      return first;
    first = next;
  }
  return nullptr;
}

std::vector<PhParticleComponent3d *> PhParticleComponent3d::followers() const {
  std::vector<PhParticleComponent3d *> found;
  if (!node())
    return found;
  {
    const std::lock_guard lock(roll().mutex);
    for (const auto &[each, scene] : roll().following)
      if (scene == node()->scene())
        found.push_back(each);
  }
  std::erase_if(found, [this](PhParticleComponent3d *each) {
    return !each->isShown() || each->isReplayed() || each->leader() != this;
  });
  return found;
}

PhParticlePlayback::Follow
PhParticleComponent3d::follow(const PhMatrix4f &leaderModel) {
  gatherSurroundings();
  const PhMatrix4f world = node()->worldMatrix();
  const bool local = space() == PhParticleSpace::Local;
  PhParticlePlayback::Follow follow =
      asFollower(local ? PhMatrix4f::Identity() : world,
                 modelMatrix().inverse() * leaderModel);
  follow.event = _sourceEvent;
  follow.inherit = _inheritVelocity;
  if (const auto *from = leader())
    follow.splashFrom = _splashSpeed / std::max(from->unit(), 1e-6f);
  for (auto *each : followers())
    follow.followers.push_back(each->follow(modelMatrix()));
  return follow;
}

void PhParticleComponent3d::followed() {
  const auto shown = particles();
  const bool each = _sourceEvent == PhParticleEvent::Death ||
                    _sourceEvent == PhParticleEvent::Hit;
  const auto *first = leader();
  const auto bearing = first ? first->particles() : nullptr;
  if (shown && _sourceEvent == PhParticleEvent::Splash && bearing &&
      !bearing->settings()->isLiquid())
    reportFollowed(PhDiagnostic::warning(
        "None come: only a liquid splashes (Matter, on the source's asset)."));
  else if (shown && each && shown->settings()->burst == 0)
    reportFollowed(PhDiagnostic::warning(
        "None come: the asset's Burst says how many do at each event."));
  else if (shown && !each && shown->settings()->rate == 0.0f)
    reportFollowed(PhDiagnostic::warning(
        "None come: the asset's Rate says how many do of each a second."));
  else
    reportFollowed();
  makeShown();
  for (auto *next : followers())
    next->followed();
}

void PhParticleComponent3d::gatherSurroundings() {
  const auto shown = particles();
  if (shown && shown->settings()->collision != PhParticleCollision::None)
    setColliders(colliders(), sizeOfOne(), unit());
  else
    setColliders({}, 1.0f, unit());
  setForces(forces());
}

void PhParticleComponent3d::setCastShadows(bool cast) {
  if (_castShadows == cast)
    return;
  _castShadows = cast;
  notifyPropertyChanged("castShadows");
}

void PhParticleComponent3d::setDrawn(bool drawn) {
  if (_drawn == drawn)
    return;
  _drawn = drawn;
  notifyPropertyChanged("drawn");
}

const PhParticleSystem *PhParticleComponent3d::placed() {
  if (!isShown())
    return nullptr;
  placeParticles(modelMatrix());
  return &system();
}

PhParticleComponent3d::Made PhParticleComponent3d::madeOf() {
  Made made;
  if (!isShown() || !_drawn || !isMade())
    return made;
  if (hasSurface()) {
    made.liquid = &_liquid;
    made.toWorld = modelMatrix();
  } else {
    placeParticles(modelMatrix());
    made.mesh = mesh();
    made.placements = system().placements();
  }
  made.material = material();
  return made;
}

void PhParticleComponent3d::setCollisionMask(uint32_t mask) {
  if (_collisionMask == mask)
    return;
  _collisionMask = mask;
  notifyPropertyChanged("collisionMask");
}

std::shared_ptr<PhMesh3dResource> PhParticleComponent3d::mesh() const {
  const auto shown = particles();
  return shown ? shown->mesh().shared() : nullptr;
}

bool PhParticleComponent3d::hasSurface() const {
  const auto shown = particles();
  return shown && !shown->mesh() && shown->settings()->hasMatter() &&
         shown->settings()->liquidSurface;
}

bool PhParticleComponent3d::hasBands() const {
  const auto shown = particles();
  return shown && (shown->settings()->trail > 0.0f ||
                   shown->settings()->linkDistance > 0.0f);
}

std::shared_ptr<PhSurfaceMaterial3dResource>
PhParticleComponent3d::material() const {
  const auto shown = particles();
  auto given = shown ? shown->material().shared() : nullptr;
  return given ? given : _plain;
}

PhMatrix4f PhParticleComponent3d::modelMatrix() const {
  return node() && space() == PhParticleSpace::Local ? node()->worldMatrix()
                                                     : PhMatrix4f::Identity();
}

float PhParticleComponent3d::unit() const {
  return std::cbrt(
      std::abs(modelMatrix().toEigen().topLeftCorner<3, 3>().determinant()));
}

float PhParticleComponent3d::sizeOfOne() const {
  float size = unit();
  if (const auto shown = mesh())
    if (const PhAABB &bounds = shown->localBounds(); bounds.isValid())
      size *= (bounds.max - bounds.min).maxCoeff();
  return size;
}

std::vector<PhParticleSystem::Collider>
PhParticleComponent3d::colliders() const {
  return node() ? phCollidersNear(*node(), _collisionMask, modelMatrix())
                : std::vector<PhParticleSystem::Collider>{};
}

std::vector<PhParticleSystem::Force> PhParticleComponent3d::forces() const {
  return node() ? phForcesOn(*node(), forceMask(), modelMatrix())
                : std::vector<PhParticleSystem::Force>{};
}

bool PhParticleComponent3d::hasLiveContent() const {
  return PhParticleHost::hasLiveContent() ||
         (isMade() && material()->hasLiveTexture());
}

void PhParticleComponent3d::onUpdateContent() {
  PhParticleHost::onUpdateContent();
  if (isMade())
    material()->updateTextures();
  const bool follows = node() && leader();
  const std::lock_guard lock(roll().mutex);
  if (follows)
    roll().following[this] = node()->scene();
  else
    roll().following.erase(this);
}

bool PhParticleComponent3d::drawsInPass(PhRender3dPass pass) const {
  if (!_drawn)
    return false;
  if (pass == PhRender3dPass::Transparent)
    return !isMade() || material()->isTransparent() || hasBands();
  return pass == PhRender3dPass::Opaque && isMade() &&
         !material()->isTransparent();
}

void PhParticleComponent3d::lateUpdateContent() {
  using Kind = PhParticleSystem::Source::Kind;
  if (isReplayed())
    return; // showRecord() has done it all
  if (const auto *first = leader()) {
    if (first->isReplayed()) {
      stopFollowing(PhDiagnostic::warning(
          "What they are born of is played back by a Simulation Cache, and "
          "nothing is born of that. Record these too."));
      return;
    }
    // The first of them prepares them all.
    if (!firstLeader())
      stopFollowing(PhDiagnostic::warning(
          "What they are born of is not shown, or is born of them."));
    return;
  }
  const PhMatrix4f world =
      node() ? node()->worldMatrix() : PhMatrix4f::Identity();
  const bool local = space() == PhParticleSpace::Local;
  PhParticleSystem::Source from;
  PhMatrix4f fromWorld = world;
  // Held until the particles are prepared.
  PhMesh3dResource::View surface;
  PhPointCloudResource::Draw points;
  PhWaterSurfaceComponent3d *water = nullptr;
  if (auto *owner = source().get()) {
    fromWorld = owner->worldMatrix();
    from.kind = Kind::Mesh;
    if (auto *shape = owner->getComponent<PhMeshComponent3d>()) {
      // The surface as it rests, where a skin or blend shapes move the same
      // vertices; a soft body's is its own, and one made of balls or of more
      // triangles.
      auto *drawn = shape->renderMesh();
      auto *rest = shape->mesh().get();
      if (drawn)
        surface = drawn->view();
      if (drawn && (!rest || rest->vertexCount() != drawn->vertexCount()))
        rest = drawn;
      if (rest && surface && _surface.update(rest->mesh())) {
        from.vertices = surface.vertexBuffer();
        from.vertexLayout = surface.vertexLayout();
        from.triangles = _surface.buffer();
        from.count = _surface.triangleCount();
      }
    } else if (water = owner->getComponent<PhWaterSurfaceComponent3d>();
               water) {
      from.kind = Kind::Water;
      from.water = water->splashes();
      from.water.splashFrom = _splashSpeed;
      from.water.inherit = _inheritVelocity;
    } else {
      from.kind = Kind::Points;
      const auto [cloud, toWorld] = PhShownPoints3d::of(*owner);
      if (cloud)
        points = cloud->takeDraw();
      fromWorld = toWorld;
      from.points = points.buffer.get();
      from.layout = points.layout;
      from.count = points.count;
    }
  } else if (sourceTexture()) {
    from = textureSource();
    const float aspect = from.texture
                             ? float(from.texture->width()) /
                                   float(std::max(from.texture->height(), 1u))
                             : 1.0f;
    const Eigen::Affine3f upright =
        Eigen::Translation3f(-0.5f * aspect, -0.5f, 0.0f) *
        Eigen::Scaling(aspect, 1.0f, 1.0f);
    fromWorld = world * PhMatrix4f(upright.matrix());
  }
  gatherSurroundings();
  const auto born = followers();
  std::vector<PhParticlePlayback::Follow> follows;
  for (auto *each : born)
    follows.push_back(each->follow(modelMatrix()));
  prepareParticles(local ? PhMatrix4f::Identity() : world, from,
                   local ? world.inverse() * fromWorld : fromWorld, nullptr,
                   follows);
  if (const auto shown = particles(); water && shown && !from.isReady())
    reportFollowed(PhDiagnostic::info(
        "None come: the water they are to be born of does not play."));
  else if (water && shown && shown->settings()->rate == 0.0f)
    reportFollowed(PhDiagnostic::warning(
        "None come: the asset's Rate says how many do of each square metre of "
        "the water that splashes, a second."));
  makeShown();
  for (auto *each : born)
    each->followed();
}

uint32_t PhParticleComponent3d::recordStride() const {
  return PhParticleRecord::Stride;
}

PhCachedSimulation3d::Record
PhParticleComponent3d::takeRecord(const PhMatrix4f &fromWorld) {
  auto state =
      std::make_shared<const PhParticleSystem::State>(system().takeState());
  Record record;
  record.held = state->particles.size() * sizeof(PhParticleSystem::Particle) +
                state->trails.size() * sizeof(PhVector3f);
  record.pack = [state, fromWorld, isLocal = space() == PhParticleSpace::Local](
                    std::vector<uint8_t> &bytes) {
    bytes = PhParticleRecord::pack(*state, isLocal ? nullptr : &fromWorld);
  };
  return record;
}

bool PhParticleComponent3d::showRecord(const Replay &replay) {
  if (!isReplayed())
    return false;
  const auto state = PhParticleRecord::unpack(
      replay.from,
      space() == PhParticleSpace::Local ? nullptr : &replay.toWorld);
  if (!state || !showParticles(*state, replay.later))
    return false;
  reportFollowed(PhDiagnostic::ok("Played back by the Simulation Cache."));
  makeShown();
  return true;
}

void PhParticleComponent3d::makeShown() {
  if (!_drawn)
    return;
  if (mesh())
    placeParticles(modelMatrix());
  if (!hasSurface()) {
    if (std::exchange(_liquidOf, 0) != 0)
      _liquid.release();
    return;
  }
  const PhParticleSystem::Points there = points();
  const auto settings = particles()->settings();
  PhLiquidSurface::Making making;
  making.points = there.buffer;
  making.count = there.count;
  making.room = static_cast<uint32_t>(std::max(settings->maxParticles, 0));
  making.spacing = settings->liquidSpacing;
  making.detail = settings->surfaceDetail;
  making.smoothing = settings->surfaceSmoothing;
  if (node() && space() == PhParticleSpace::World)
    making.about = originOf(node()->worldMatrix());
  uint64_t of = 1;
  PhHash::combine(of, system().pointsVersion());
  PhHash::combine(of, there.count);
  PhHash::combine(of, static_cast<uint64_t>(making.smoothing));
  const float sizes[] = {making.spacing, making.detail, making.about.x(),
                         making.about.y(), making.about.z()};
  PhHash::combineFloats(of, sizes, std::size(sizes));
  if (std::exchange(_liquidOf, of) != of) {
    ++_liquidVersion;
    auto *server = PhEngine::instance().findSubsystem<PhGpuServer>();
    const auto commands = there.buffer && server && server->device()
                              ? server->device()->acquireCommandBuffer()
                              : nullptr;
    if (!commands || !_liquid.make(*commands, making) ||
        !commands->submit(false))
      _liquidOf = 0;
  }
  if (_liquid.isOverflowing())
    reportFollowed(PhDiagnostic::warning(
        "The surface has holes: it is in too many drops. A larger "
        "Spacing or Surface Detail takes less."));
}

void PhParticleComponent3d::prepareView3d(const PhRender3dContext &context) {
  const auto shown = particles();
  // Light added comes to the same in any order.
  if (_drawn && shown && !hasSurface() &&
      (mesh() ? material()->isTransparent()
              : shown->settings()->blend == PhParticleBlend::Alpha))
    sortParticles(context.commandBuffer, viewOf(context));
}

bool PhParticleComponent3d::readsSceneDepth() const {
  const auto shown = particles();
  if (!_drawn || !shown || liveCount() == 0)
    return false;
  if (isMade() && material()->isTransparent() && material()->readsSceneDepth())
    return true;
  return shown->settings()->softness > 0.0f && (!isMade() || hasBands());
}

bool PhParticleComponent3d::readsSceneColor() const {
  return _drawn && particles() && liveCount() > 0 && isMade() &&
         material()->isTransparent() && material()->readsSceneColor();
}

bool PhParticleComponent3d::replacesWhatIsBehind() const {
  return isMade() && material()->isTransparent() &&
         material()->replacesWhatIsBehind();
}

bool PhParticleComponent3d::scattersLight() const {
  return isMade() && !material()->isTransparent() &&
         material()->scattersLight();
}

void PhParticleComponent3d::render3d(const PhRender3dContext &context) {
  const bool made = isMade();
  if (context.pass == PhRender3dPass::Transparent && (!made || hasBands())) {
    PhParticleSystem::View view = viewOf(context);
    view.bandsOnly = made;
    drawParticles(context.commandBuffer, view);
  }
  if (hasSurface())
    drawSurface(context);
  else if (made)
    drawMeshes(context);
}

void PhParticleComponent3d::drawSurface(const PhRender3dContext &context) {
  const auto look = material();
  const PhMesh3dResource::View surface = _liquid.mesh();
  const bool transparent = context.pass == PhRender3dPass::Transparent;
  if (!surface || liveCount() == 0 || look->isTransparent() != transparent ||
      (context.onlyScattering && !look->scattersLight()))
    return;
  PhMaterialRenderContext drawn;
  drawn.modelMatrix = modelMatrix();
  drawn.mvp = context.viewProjection * drawn.modelMatrix;
  drawn.viewProjection = context.viewProjection;
  drawn.cameraPosition = context.cameraPosition;
  drawn.time = context.time;
  drawn.fog = context.fog;
  drawn.lighting = context.lighting;
  drawn.shadingMode = context.shadingMode;
  drawn.sampleCount = context.sampleCount;
  drawn.vertexLayout = surface.vertexLayout();
  drawn.mirrored = drawn.modelMatrix.determinant() < 0.0f;
  drawn.viewport = context.viewport();
  drawn.sceneDepth = context.sceneDepth;
  drawn.sceneColor = context.sceneColor;
  drawn.given = context.given;
  PhGpuCommandBuffer &commands = context.commandBuffer;
  commands.bindVertexBuffer(0, *surface.vertexBuffer(), 0);
  commands.bindIndexBuffer(*surface.indexBuffer(), 0, false);
  look->eachTurn(drawn, [&] {
    if (look->bind(commands, drawn))
      surface.draw(commands, 0, 1);
  });
}

void PhParticleComponent3d::drawMeshes(const PhRender3dContext &context) {
  const auto resource = mesh();
  const auto look = material();
  phDrawPlacedMesh(context, resource->view(), system().placements(),
                   modelMatrix().determinant() < 0.0f, 1,
                   [&](size_t) { return look.get(); });
}

uint64_t PhParticleComponent3d::depthSignature() const {
  if (hasSurface()) {
    if (!_drawn || !_castShadows || !_liquid.mesh() || liveCount() == 0)
      return 0;
    uint64_t signature = 0;
    PhHash::combine(signature, reinterpret_cast<uintptr_t>(this));
    PhHash::combine(signature, _liquidVersion);
    const PhMatrix4f model = modelMatrix();
    PhHash::combineFloats(signature, model.data(), 16);
    phCombineMeshDepth(signature, *material(), contentTime());
    return signature;
  }
  const auto resource = mesh();
  if (!_drawn || !_castShadows || !resource || !system().placements())
    return 0;
  uint64_t signature = 0;
  PhHash::combine(signature, reinterpret_cast<uintptr_t>(resource.get()));
  PhHash::combine(signature, resource->version());
  PhHash::combine(signature, reinterpret_cast<uintptr_t>(this));
  PhHash::combine(signature, system().placementsVersion());
  phCombineMeshDepth(signature, *material(), contentTime());
  return signature;
}

std::optional<PhParticleCaster> PhParticleComponent3d::shadowCaster() {
  const auto shown = particles();
  const bool made = isMade();
  if (!_drawn || !_castShadows || !shown || !node() || liveCount() == 0 ||
      shown->settings()->blend != PhParticleBlend::Alpha ||
      (made && !(shown->settings()->trail > 0.0f)))
    return std::nullopt;
  PhParticleCaster caster;
  caster.layers = node()->shownLayers();
  caster.draw = [this, made](PhGpuCommandBuffer &commands,
                             const PhMatrix4f &viewProjection,
                             const PhVector3f &position, int size,
                             PhGpuTexture *ends) {
    PhParticleSystem::View view;
    view.colorFormat = PhParticleSystem::ShadowFormat;
    view.hasDepth = false;
    view.model = modelMatrix();
    view.viewProjection = viewProjection;
    view.cameraPosition = position;
    view.viewportHeight = static_cast<float>(size);
    view.bandsOnly = made;
    view.forShadow = true;
    view.shadowEnds = ends;
    drawParticles(commands, view);
  };
  return caster;
}

void PhParticleComponent3d::renderDepth3d(
    const PhDepthRender3dContext &context) {
  if (const bool made = isMade(); context.mark && (!made || hasBands())) {
    PhParticleSystem::View view;
    view.colorFormat = PhGpuTextureFormat::R8;
    view.model = modelMatrix();
    view.viewProjection = context.viewProjection;
    view.cameraPosition = context.cameraPosition;
    view.viewportHeight = context.height;
    view.sceneDepth = context.sceneDepth;
    view.fog = context.fog;
    view.bandsOnly = made;
    view.mark = context.mark;
    drawParticles(context.commandBuffer, view);
  }
  const bool mirrored = modelMatrix().determinant() < 0.0f;
  if (hasSurface()) {
    if (_drawn && (_castShadows || context.forView) && liveCount() > 0)
      phDrawMeshDepth(
          context.commandBuffer, _liquid.mesh(), context.viewProjection,
          modelMatrix(), [look = material()](size_t) { return look.get(); },
          context.time, context.forView, context.mark);
    return;
  }
  if (const auto resource = mesh();
      _drawn && (_castShadows || context.forView) && resource)
    phDrawMeshDepth(
        context.commandBuffer, resource->view(), context.viewProjection,
        system().placements(),
        [look = material()](size_t) { return look.get(); }, context.time,
        context.forView, context.mark, mirrored);
}

PhParticleSystem::View
PhParticleComponent3d::viewOf(const PhRender3dContext &context) const {
  PhParticleSystem::View view;
  view.model = modelMatrix();
  view.viewProjection = context.viewProjection;
  view.cameraPosition = context.cameraPosition;
  view.viewportHeight = context.viewportHeight;
  view.sampleCount = context.sampleCount;
  view.sceneDepth = context.sceneDepth;
  view.fog = context.fog;
  view.lighting = context.lighting;
  return view;
}

bool PhParticleComponent3d::takeMotion3d(PhGpuCommandBuffer &commandBuffer,
                                         double time, double previousTime) {
  if (!mesh())
    return false;
  const PhParticleSystem::Slots slots = system().slots();
  return _motion.step(commandBuffer, time, previousTime, system().placements(),
                      system().placementsVersion(), slots.oldest, slots.count);
}

void PhParticleComponent3d::renderMotion3d(PhGpuCommandBuffer &commandBuffer,
                                           const PhMotionView &view) {
  if (const auto resource = mesh())
    phDrawMeshMotion(commandBuffer, resource->view(), view,
                     system().placements(), _motion);
}

void PhParticleComponent3d::renderGizmo(const PhEditorDrawContext &context) {
  if (!node())
    return;
  const PhMatrix4f world = node()->worldMatrix();
  const PhVector3f origin = originOf(world);
  const PhColor &color = context.selected ? kGizmoSelectedColor : kGizmoColor;

  const float pixel = context.worldPerPixel(origin);
  context.batch.addPoint(origin, 5.0f, color);
  for (int row = 1; row <= 2; ++row)
    for (int i = -1; i <= 1; ++i) {
      const float angle = float(i) * 0.7f;
      const PhVector3f out = context.cameraRight * std::sin(angle) +
                             context.cameraUp * std::cos(angle);
      context.batch.addPoint(origin + out * (float(row) * 8.0f * pixel),
                             5.0f - float(row), color);
    }

  const auto shown = particles();
  if (!context.selected || !shown)
    return;
  if (source() || sourceTexture())
    return;
  // Where they are born, and which way they set off: as far as the fastest
  // comes in half a second.
  const auto settings = shown->settings();
  const Outline outline{{context.batch, world, color, kGizmoWidthPx}};
  const PhVector3f &size = settings->shapeSize;
  const float lean = settings->spread * kPi / 180.0f;
  const float length =
      settings->speed.cwiseAbs().maxCoeff() * std::abs(speedScale()) * 0.5f;
  switch (settings->shape) {
  case PhParticleShape::Point:
    outline.launch(0.0f, lean, length);
    break;
  case PhParticleShape::Cone:
  case PhParticleShape::Circle:
    outline.launch(size.x(), lean, length);
    break;
  case PhParticleShape::Sphere: {
    const PhVector3f axes[] = {PhVector3f::UnitX(), PhVector3f::UnitY(),
                               PhVector3f::UnitZ()};
    for (int i = 0; i < 3; ++i) {
      const PhVector3f &right = axes[i], &up = axes[(i + 1) % 3];
      outline.circle(PhVector3f::Zero(), right, up, size.x());
      // Outwards, however they lean from there.
      outline.line(right * size.x(), right * (size.x() + length));
      outline.line(right * -size.x(), right * -(size.x() + length));
    }
    break;
  }
  case PhParticleShape::Box:
    outline.box(size);
    outline.launch(0.0f, lean, length);
    break;
  case PhParticleShape::Line:
    outline.line(PhVector3f::UnitX() * (size.x() * -0.5f),
                 PhVector3f::UnitX() * (size.x() * 0.5f));
    outline.launch(0.0f, lean, length);
    break;
  }
}

float PhParticleComponent3d::pick(const PhPickContext &context) const {
  return node() ? context.hitMarker(originOf(node()->worldMatrix()),
                                    kMarkerRadiusPx)
                : -1.0f;
}

bool PhParticleComponent3d::pickRect(const PhRectPickContext &context) const {
  return node() && context.containsPoint(originOf(node()->worldMatrix()));
}

PH_REGISTRATION {
  PhType<PhParticleComponent3d> type("ParticleComponent3d");
  type.module("Scene3d").constructor<>().base<PhComponent3d>().typeMeta(
      PhMeta::PresetCategory, "Rendering");
  phRegisterParticleHost(
      type, "A node to send them out from in place of the asset's shape: the "
            "surface of its mesh, its point cloud, what its sensor measures, "
            "the particles it sends out itself (Source Event), or where its "
            "water surface splashes: where a wave breaks or something falls "
            "in, the asset's Rate a second of each square metre that does.");
  type.property("sourceEvent", &PhParticleComponent3d::sourceEvent,
                &PhParticleComponent3d::setSourceEvent)
      .meta(PhMeta::Description,
            "Where the source sends out particles: Alive leaves these behind "
            "each of them, the asset's Rate a second; Death has the asset's "
            "Burst of them come where one dies, Hit where one runs into "
            "something. Splash has them come where a liquid is whipped up, "
            "the asset's Rate a second of each of its particles that is: they "
            "fly as spray, lie on the liquid as foam and rise in it as "
            "bubbles. Rate Scale is a factor on any. They play when the "
            "source does.")
      .property("inheritVelocity", &PhParticleComponent3d::inheritVelocity,
                &PhParticleComponent3d::setInheritVelocity)
      .meta(PhMeta::Step, 0.05)
      .meta(PhMeta::Description,
            "How much of the velocity of the particle they are born of they "
            "take along: 0 none, 1 all of it.")
      .readOnlyProperty(
          "splashes",
          [](const PhParticleComponent3d &particles) {
            const auto *of = particles.source().get();
            return particles.sourceEvent() == PhParticleEvent::Splash ||
                   (of && of->getComponent<PhWaterSurfaceComponent3d>());
          })
      .meta(PhMeta::Transient)
      .meta(PhMeta::EditorVisible, false)
      .property("splashSpeed", &PhParticleComponent3d::splashSpeed,
                &PhParticleComponent3d::setSplashSpeed)
      .meta(PhMeta::EditorVisibleWhen, "splashes")
      .meta(PhMeta::Min, 0.01)
      .meta(PhMeta::Step, 0.05)
      .meta(PhMeta::Unit, "m/s")
      .meta(PhMeta::Description,
            "With Splash, or of a water surface, how fast it has to be whipped "
            "up for the first to come. At three times that there are as many "
            "as can be.")
      .property("drawn", &PhParticleComponent3d::drawn,
                &PhParticleComponent3d::setDrawn)
      .meta(PhMeta::Description,
            "Off, they are not seen themselves, only what goes by them: Mesh "
            "Copies on them, smoke from them, what is born of them.")
      .property("castShadows", &PhParticleComponent3d::castShadows,
                &PhParticleComponent3d::setCastShadows)
      .meta(PhMeta::Description,
            "They cast shadows, for each light that does: copies of the "
            "asset's mesh and the surface of a liquid as things do, pictures "
            "and trails as thin or thick as they cover what is behind them. "
            "Those that add their light cast none.")
      .property("collisionMask", &PhParticleComponent3d::collisionMask,
                &PhParticleComponent3d::setCollisionMask)
      .meta(PhMeta::Description,
            "The layers of the colliders they run into, a bit each, where the "
            "asset says they collide.");
}
