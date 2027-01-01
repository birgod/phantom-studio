#include "scene/3d/components/PhWaterSurfaceComponent3d.hpp"

#include "gpu/PhGpuCommandBuffer.hpp"
#include "reflection/PhReflection.hpp"
#include "render/PhMeshDepth.hpp"
#include "resource/3d/PhPointCloudResource.hpp"
#include "resource/3d/PhSurfaceMaterial3dResource.hpp"
#include "scene/3d/PhNode3d.hpp"
#include "scene/3d/PhParticleSurroundings3d.hpp"
#include "scene/3d/PhPointerEvent3d.hpp"
#include "scene/3d/PhShapeOutline3d.hpp"
#include "scene/3d/PhShownPoints3d.hpp"
#include "scene/3d/PhWaterFloat3d.hpp"
#include "scene/3d/components/PhParticleComponent3d.hpp"
#include "scene/PhScene.hpp"
#include "scene/PhSceneMeta.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <format>
#include <span>
#include <utility>

namespace {

const PhColor kGizmoColor{0.2f, 0.7f, 1.0f, 1.0f};
constexpr float kSmallest = 0.05f; // metres

PhColor linearOf(const PhColor &color) {
  const auto part = [](float value) {
    return std::pow(std::max(value, 0.0f), 2.2f);
  };
  return {part(color.r), part(color.g), part(color.b), color.a};
}

} // namespace

PhWaterSurfaceComponent3d::PhWaterSurfaceComponent3d() {
  _status.setOwner(this);
  _playback.setWaves(_waves);
  _look.color = {0.05f, 0.25f, 0.28f, 1.0f};
  _look.foamColor = {0.95f, 0.97f, 0.98f, 1.0f};
}
PhWaterSurfaceComponent3d::~PhWaterSurfaceComponent3d() {
  PhWaterFloat3d::leave(this);
}

PhRef<PhSurfaceMaterial3dResource> PhWaterSurfaceComponent3d::material() const {
  return _material;
}
void PhWaterSurfaceComponent3d::setMaterial(
    PhRef<PhSurfaceMaterial3dResource> material) {
  if (_material.shared() == material.shared())
    return;
  _material = std::move(material);
  notifyPropertyChanged("material");
}
void PhWaterSurfaceComponent3d::setDetail(int cells) {
  set(_detail,
      std::clamp(cells, int(PhWaterMesh::LeastCells),
                 int(PhWaterMesh::MostCells)),
      "detail");
}
void PhWaterSurfaceComponent3d::setBuoyancy(float times) {
  set(_buoyancy, std::clamp(times, 0.0f, 10.0f), "buoyancy");
}
void PhWaterSurfaceComponent3d::setDrag(float drag) {
  set(_drag, std::max(drag, 0.0f), "drag");
}
bool PhWaterSurfaceComponent3d::floats() const {
  return _buoyancy > 0.0f && isEnabled() &&
         !hasFlag(PhComponentFlag::EditorOnly) && node() &&
         node()->isActiveInHierarchy();
}
void PhWaterSurfaceComponent3d::setCollisionMask(uint32_t mask) {
  set(_collisionMask, mask, "collisionMask");
}
void PhWaterSurfaceComponent3d::setSource(PhRef<PhNode3d> source) {
  if (_source.get() == source.get())
    return;
  _source = std::move(source);
  notifyPropertyChanged("source");
}
void PhWaterSurfaceComponent3d::setSourceRadius(float metres) {
  set(_sourceRadius, std::max(metres, 0.001f), "sourceRadius");
}
void PhWaterSurfaceComponent3d::setTouchable(bool touchable) {
  set(_touchable, touchable, "touchable");
}
void PhWaterSurfaceComponent3d::setTouchRadius(float metres) {
  set(_touchRadius, std::max(metres, 0.001f), "touchRadius");
}

void PhWaterSurfaceComponent3d::splash(const PhVector3f &position, float radius,
                                       float depth) {
  if (const auto at = inWater(position))
    _playback.add({{at->x(), at->z()}, radius, depth * _ripples.strength});
}

float PhWaterSurfaceComponent3d::heightAt(const PhVector3f &position) const {
  const auto at = inWater(position);
  return at ? _playback.waves().heightAt({at->x(), at->z()},
                                         _playback.position())
            : 0.0f;
}

void PhWaterSurfaceComponent3d::setPlaybackRate(double rate) {
  if (playbackRate() == rate)
    return;
  _playback.setRate(rate);
  notifyPropertyChanged("playbackRate");
}
void PhWaterSurfaceComponent3d::setPlayOnStart(bool playOnStart) {
  set(_playOnStart, playOnStart, "playOnStart");
}
void PhWaterSurfaceComponent3d::setPlaying(bool playing) {
  playing ? play() : pause();
}
void PhWaterSurfaceComponent3d::play() {
  _playback.play();
  notifyPropertyChanged("playing");
}
void PhWaterSurfaceComponent3d::pause() {
  _playback.pause();
  notifyPropertyChanged("playing");
}
void PhWaterSurfaceComponent3d::stop() {
  _playback.stop();
  _touches.clear();
  notifyPropertyChanged("playing");
}
void PhWaterSurfaceComponent3d::seek(double seconds) {
  _playback.seek(seconds);
  notifyPropertyChanged("position");
}

void PhWaterSurfaceComponent3d::onLoad() {
  PhComponent3d::onLoad();
  if (node())
    PhWaterFloat3d::enter(node()->scene(), this);
}

void PhWaterSurfaceComponent3d::onUnload() {
  PhWaterFloat3d::leave(this);
  PhComponent3d::onUnload();
}

void PhWaterSurfaceComponent3d::onStart() {
  PhComponent3d::onStart();
  _playback.stop();
  if (_playOnStart)
    play();
}

void PhWaterSurfaceComponent3d::onStop() {
  stop();
  _playback.release();
  PhComponent3d::onStop();
}

void PhWaterSurfaceComponent3d::onUpdate(double deltaTime) {
  PhComponent3d::onUpdate(deltaTime);
  _playback.advance(deltaTime);
}

// No time passes for it while it is not shown.
void PhWaterSurfaceComponent3d::onActiveInHierarchyChanged(bool active) {
  PhComponent3d::onActiveInHierarchyChanged(active);
  _lastMoment.reset();
  _touches.clear();
}

bool PhWaterSurfaceComponent3d::hasLiveContent() const {
  return _playback.isLive() || (_material && _material->hasLiveTexture());
}

void PhWaterSurfaceComponent3d::onUpdateContent() {
  PhComponent3d::onUpdateContent();
  const PhScene *scene = node() ? node()->scene() : nullptr;
  if (!scene)
    return;
  const double now = scene->contentTime();
  // A scene that plays says itself how much time passed (onUpdate), and none
  // does while it is paused.
  if (_lastMoment && !isStarted())
    _playback.advance(now - *_lastMoment);
  _lastMoment = now;
  if (_material)
    _material->updateTextures();
}

PhWaterRipples::Points PhWaterSurfaceComponent3d::pointsOfSource() {
  PhWaterRipples::Points points;
  _points.reset();
  const PhNode3d *const shown = _source.get();
  if (!shown || !node() || !shown->isActiveInHierarchy())
    return points;
  const PhMatrix4f toWater = node()->worldMatrix().inverse();
  points.radius = _sourceRadius;
  if (auto *particles = shown->getComponent<PhParticleComponent3d>()) {
    const auto all = particles->points();
    points.buffer = all.buffer;
    points.count = all.count;
    points.layout = PhPointLayout::Full;
    points.toWater = toWater * particles->modelMatrix();
  } else if (const auto [cloud, toWorld] = PhShownPoints3d::of(*shown); cloud) {
    const auto draw = cloud->takeDraw();
    _points = draw.buffer;
    points.buffer = _points.get();
    points.count = draw.count;
    points.layout = draw.layout;
    points.toWater = toWater * toWorld;
  }
  return points;
}

void PhWaterSurfaceComponent3d::lateUpdateContent() {
  PhComponent3d::lateUpdateContent();
  if (!node())
    return;
  PhWaterPlayback::Around around;
  if (_playback.playbackState() != PhPlaybackState::Stopped) {
    if (_collisionMask != 0)
      around.colliders =
          phCollidersNear(*node(), _collisionMask, node()->worldMatrix());
    around.points = pointsOfSource();
  }
  const bool isSourceThere = around.points.buffer != nullptr;
  _playback.prepare(_ripples, std::move(around));
  _status.report(diagnostic(isSourceThere));
}

PhParticleSystem::Source::Water PhWaterSurfaceComponent3d::splashes() {
  const PhWaterChurn &churn = _playback.churn();
  const auto cells = PhWaterChurn::cellsOf(_ripples.size);
  PhParticleSystem::Source::Water water;
  water.places = churn.places();
  water.stirred = churn.stirred();
  water.count = cells[0] * cells[1];
  water.waves = &_playback.waves();
  water.ripples = &_playback.ripples();
  water.size = _ripples.size;
  return water;
}

PhDiagnostic PhWaterSurfaceComponent3d::diagnostic(bool isSourceThere) const {
  PhDiagnostic playing = _playback.diagnostic();
  if (playing.severity == PhSeverity::Error)
    return playing;
  const auto grid = PhWaterRipples::gridOf(_ripples);
  if (_source.get() && !isSourceThere &&
      _playback.playbackState() != PhPlaybackState::Stopped)
    return PhDiagnostic::warning(
        "The Source shows no points and no particles just now.");
  if (const float cell = std::max(grid.cell.x(), grid.cell.y());
      cell > _ripples.cellSize * 1.01f)
    return PhDiagnostic::info(std::format(
        "Ripples have cells of {:.3g} m: smaller ones would be more than {} "
        "along a side.",
        cell, PhWaterRipples::MostCells));
  if (grid.speed < _ripples.speed * 0.999f)
    return PhDiagnostic::info(std::format(
        "Ripples go {:.3g} m/s, as fast as cells this small let them.",
        grid.speed));
  return playing;
}

std::optional<PhVector3f>
PhWaterSurfaceComponent3d::inWater(const PhVector3f &position) const {
  if (!node())
    return std::nullopt;
  const Eigen::Matrix4f toWater = node()->worldMatrix().toEigen().inverse();
  if (!toWater.allFinite())
    return std::nullopt;
  return PhVector3f(
      Eigen::Vector3f((toWater * position.toEigen().homogeneous()).head<3>()));
}

// ── Drawing ─────────────────────────────────────────────────────────────────

PhSurfaceMaterial3dResource &PhWaterSurfaceComponent3d::drawnWith() {
  if (_material)
    return *_material;
  _own.look = _look;
  _own.look.color = linearOf(_look.color);
  _own.look.foamColor = linearOf(_look.foamColor);
  _own.size = _ripples.size;
  _own.waves = &_playback.waves();
  _own.ripples = &_playback.ripples();
  return _own;
}

// Whatever its material: only there is a view's own mesh made in time.
bool PhWaterSurfaceComponent3d::drawsInPass(PhRender3dPass pass) const {
  return pass == PhRender3dPass::Transparent;
}
bool PhWaterSurfaceComponent3d::readsSceneDepth() const {
  return !_material || _material->readsSceneDepth();
}
bool PhWaterSurfaceComponent3d::readsSceneColor() const {
  return !_material || _material->readsSceneColor();
}
bool PhWaterSurfaceComponent3d::replacesWhatIsBehind() const {
  return !_material || !_material->isTransparent() ||
         _material->replacesWhatIsBehind();
}
int PhWaterSurfaceComponent3d::transparentOrder() const {
  return _material ? _material->renderOrder() : 0;
}

void PhWaterSurfaceComponent3d::prepareView3d(
    const PhRender3dContext &context) {
  if (const auto eye = inWater(context.cameraPosition))
    _mesh.make(context.commandBuffer, _ripples.size, uint32_t(_detail), *eye,
               &_playback.waves(), &_playback.ripples());
}

void PhWaterSurfaceComponent3d::render3d(const PhRender3dContext &context) {
  const PhMesh3dResource::View surface = _mesh.view();
  if (!surface || !node() || context.onlyScattering)
    return;
  PhSurfaceMaterial3dResource &look = drawnWith();
  PhMaterialRenderContext drawn;
  drawn.modelMatrix = node()->worldMatrix();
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
  PhGpuCommandBuffer &commands = context.commandBuffer;
  commands.bindVertexBuffer(0, *surface.vertexBuffer(), 0);
  commands.bindIndexBuffer(*surface.indexBuffer(), 0, false);
  look.eachTurn(drawn, [&] {
    if (look.bind(commands, drawn))
      surface.draw(commands, 0, 1);
  });
}

// In a view's masks alone: it casts no shadow, and what is seen through is in
// no view's depth.
void PhWaterSurfaceComponent3d::renderDepth3d(
    const PhDepthRender3dContext &context) {
  if (!context.mark || !_mesh.view() || !node())
    return;
  phDrawMeshDepth(
      context.commandBuffer, _mesh.view(), context.viewProjection,
      node()->worldMatrix(), [this](size_t) { return &drawnWith(); },
      context.time, context.forView, context.mark);
}

PhAABB PhWaterSurfaceComponent3d::drawnBounds() const {
  PhAABB bounds;
  if (!node())
    return bounds;
  const PhMatrix4f world = node()->worldMatrix();
  // The highest wave, and as much as a splash may add.
  const float high = _playback.waves().mostHeight() + 0.5f;
  for (int i = 0; i < 8; ++i) {
    const auto at =
        world * PhVector4f(_ripples.size.x() * ((i & 1) ? 0.5f : -0.5f),
                           (i & 2) ? high : -high,
                           _ripples.size.y() * ((i & 4) ? 0.5f : -0.5f), 1.0f);
    bounds.expand(PhVector3f(at(0), at(1), at(2)));
  }
  return bounds;
}

// ── Touching ────────────────────────────────────────────────────────────────

float PhWaterSurfaceComponent3d::meets(const PhVector3f &from,
                                       const PhVector3f &along) const {
  const auto a = inWater(from), b = inWater(PhVector3f(from + along));
  if (!a || !b)
    return -1.0f;
  const float fall = a->y() - b->y();
  if (std::abs(fall) < 1e-9f)
    return -1.0f;
  const float t = a->y() / fall;
  const float x = a->x() + (b->x() - a->x()) * t;
  const float z = a->z() + (b->z() - a->z()) * t;
  return t > 0.0f && std::abs(x) <= 0.5f * _ripples.size.x() &&
                 std::abs(z) <= 0.5f * _ripples.size.y()
             ? t
             : -1.0f;
}

PhTouch3d PhWaterSurfaceComponent3d::touch(const PhPictureRay3d &ray) const {
  PhTouch3d touch;
  if (!_touchable || !node())
    return touch;
  const float t = meets(ray.origin, ray.direction);
  if (t < 0.0f || t > ray.length)
    return touch;
  touch.t = t;
  const Eigen::Vector3f up = node()
                                 ->worldMatrix()
                                 .toEigen()
                                 .topLeftCorner<3, 3>()
                                 .inverse()
                                 .transpose()
                                 .col(1);
  touch.normal = PhVector3f(Eigen::Vector3f(up.normalized()));
  if (const auto at = inWater(PhVector3f(ray.origin + ray.direction * t)))
    touch.uv = {at->x() / _ripples.size.x() + 0.5f,
                at->z() / _ripples.size.y() + 0.5f};
  return touch;
}

void PhWaterSurfaceComponent3d::onPointerDown(const PhPointerEvent3d &event) {
  PhComponent3d::onPointerDown(event);
  if (!_touchable || !event.onSurface || event.hitNode() != node())
    return;
  _touches[event.pointer] = event.position;
  splash(event.position, _touchRadius, 0.4f * _touchRadius);
}

void PhWaterSurfaceComponent3d::onPointerMove(const PhPointerEvent3d &event) {
  PhComponent3d::onPointerMove(event);
  const auto held = _touches.find(event.pointer);
  if (held == _touches.end())
    return;
  // Off it, it is where the line through the pointer meets the water.
  const float t = meets(event.rayOrigin, event.rayDirection);
  if (t < 0.0f)
    return;
  const PhVector3f to(event.rayOrigin + event.rayDirection * t);
  const PhVector3f from = held->second;
  const float far = PhVector3f(to - from).norm();
  // A furrow, of hollows that run into one another.
  const float apart = 0.5f * _touchRadius;
  const int count = std::min(int(far / apart), 16);
  if (count == 0)
    return;
  for (int i = 1; i <= count; ++i)
    splash(PhVector3f(from + (to - from) * (float(i) / float(count))),
           _touchRadius, 0.12f * _touchRadius);
  held->second = to;
}

void PhWaterSurfaceComponent3d::onPointerUp(const PhPointerEvent3d &event) {
  PhComponent3d::onPointerUp(event);
  _touches.erase(event.pointer);
}

// ── In the editor ───────────────────────────────────────────────────────────

void PhWaterSurfaceComponent3d::renderGizmo(
    const PhEditorDrawContext &context) {
  if (context.selected && node())
    PhShapeOutline3d{context.batch, node()->worldMatrix(), kGizmoColor}.box(
        {_ripples.size.x(), 0.0f, _ripples.size.y()});
}

float PhWaterSurfaceComponent3d::pick(const PhPickContext &context) const {
  return hasFlag(PhComponentFlag::EditorOnly)
             ? -1.0f
             : meets(context.rayOrigin, context.rayDirection);
}

bool PhWaterSurfaceComponent3d::pickRect(
    const PhRectPickContext &context) const {
  if (hasFlag(PhComponentFlag::EditorOnly) || !node())
    return false;
  const PhMatrix4f world = node()->worldMatrix();
  std::array<PhVector3f, 4> corners;
  static constexpr float kCorners[4][2] = {
      {-0.5f, -0.5f}, {0.5f, -0.5f}, {0.5f, 0.5f}, {-0.5f, 0.5f}};
  for (size_t i = 0; i < 4; ++i) {
    const auto at =
        world * PhVector4f(_ripples.size.x() * kCorners[i][0], 0.0f,
                           _ripples.size.y() * kCorners[i][1], 1.0f);
    corners[i] = PhVector3f(at(0), at(1), at(2));
  }
  return context.overlaps(std::span<const PhVector3f>(corners));
}

PH_REGISTRATION {
  using C = PhWaterSurfaceComponent3d;
  using Waves = C::Waves;
  using Ripples = C::Ripples;
  using Look = C::Look;
  PhType<C>("WaterSurfaceComponent3d")
      .module("Scene3d")
      .constructor<>()
      .base<PhComponent3d>()
      .typeMeta(PhMeta::NodePreset, "Water Surface")
      .typeMeta(PhMeta::PresetCategory, "Rendering")
      .typeMeta(PhMeta::Description,
                "Water that ripples where things, particles or a pointer go "
                "into it, from a still pool to a sea with the wind on it.")
      .property("playing", &C::isPlaying, &C::setPlaying)
      .meta(PhMeta::Transient)
      .meta(PhMeta::Description,
            "Whether time passes for it. Works while the scene is stopped, to "
            "try it out.")
      .readOnlyProperty("status", &C::status)
      .meta(PhMeta::Description, "How the water is doing.")
      .property(
          "size", [](const C &c) { return c.ripples().size; },
          [](C &c, const PhVector2f &size) {
            c.change(&Ripples::size,
                     PhVector2f(std::max(size.x(), kSmallest),
                                std::max(size.y(), kSmallest)),
                     "size");
          })
      .meta(PhMeta::Unit, "m")
      .meta(PhMeta::Description,
            "Its sides, along x and z. A sea may be some thousand metres.")
      .property("detail", &C::detail, &C::setDetail)
      .meta(PhMeta::Min, 16)
      .meta(PhMeta::Max, 1024)
      .meta(PhMeta::Description,
            "How many cells of its mesh go along each side. They are smaller "
            "near the camera. Twice as many are four times the work.")
      .property(
          "wind", [](const C &c) { return c.waves().wind; },
          [](C &c, float value) {
            c.change(&Waves::wind, std::clamp(value, 0.0f, 40.0f), "wind");
          })
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 40)
      .meta(PhMeta::Step, 0.5)
      .meta(PhMeta::Unit, "m/s")
      .meta(PhMeta::Description, "How strong the wind on it is: 0 leaves it "
                                 "still, 3 is a breeze and 15 a rough sea.")
      .property(
          "windDirection", [](const C &c) { return c.waves().direction; },
          [](C &c, float value) {
            c.change(&Waves::direction, value, "windDirection");
          })
      .meta(PhMeta::Step, 5)
      .meta(PhMeta::Unit, "deg")
      .meta(PhMeta::Description,
            "Where the wind blows to, from along x towards z.")
      .property(
          "openWater", [](const C &c) { return c.waves().reach; },
          [](C &c, float value) {
            c.change(&Waves::reach, std::max(value, 1.0f), "openWater");
          })
      .meta(PhMeta::Min, 1)
      .meta(PhMeta::Step, 100)
      .meta(PhMeta::Unit, "m")
      .meta(PhMeta::Description,
            "How far the wind has blown over water before it gets here. A pond "
            "has short waves and an ocean, 100000 or more, long and high ones.")
      .property(
          "waveHeight", [](const C &c) { return c.waves().height; },
          [](C &c, float value) {
            c.change(&Waves::height, std::clamp(value, 0.0f, 10.0f),
                     "waveHeight");
          })
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 10)
      .meta(PhMeta::Step, 0.05)
      .meta(PhMeta::Description, "Times how high the wind makes the waves.")
      .property(
          "choppiness", [](const C &c) { return c.waves().choppiness; },
          [](C &c, float value) {
            c.change(&Waves::choppiness, std::clamp(value, 0.0f, 2.0f),
                     "choppiness");
          })
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 2)
      .meta(PhMeta::Step, 0.05)
      .meta(PhMeta::Description,
            "How pointed their crests are. 0 is round ones.")
      .property(
          "depth", [](const C &c) { return c.waves().depth; },
          [](C &c, float value) {
            c.change(&Waves::depth, std::max(value, 0.05f), "depth");
          })
      .meta(PhMeta::Min, 0.05)
      .meta(PhMeta::Step, 1)
      .meta(PhMeta::Unit, "m")
      .meta(
          PhMeta::Description,
          "How deep the water is for them: they go slower and stay lower where "
          "it is shallow. What is further down does not float. It changes "
          "nothing "
          "of what is seen through it.")
      .property(
          "loopSeconds", [](const C &c) { return c.waves().loop; },
          [](C &c, float value) {
            c.change(&Waves::loop, std::max(value, 0.0f), "loopSeconds");
          })
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Step, 1)
      .meta(PhMeta::Unit, "s")
      .meta(PhMeta::Description,
            "After how long the wind's waves are as they were, for a film "
            "without a seam; 0 for never.")
      .property(
          "seed", [](const C &c) { return static_cast<int>(c.waves().seed); },
          [](C &c, int value) {
            c.change(&Waves::seed, static_cast<uint32_t>(std::max(value, 0)),
                     "seed");
          })
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Description,
            "Another number is another sea of the same kind.")
      .property(
          "rippleDetail", [](const C &c) { return c.ripples().cellSize; },
          [](C &c, float value) {
            c.change(&Ripples::cellSize, std::max(value, 0.002f),
                     "rippleDetail");
          })
      .meta(PhMeta::Min, 0.002)
      .meta(PhMeta::Step, 0.005)
      .meta(PhMeta::Unit, "m")
      .meta(PhMeta::Description,
            "How fine the ripples are. Half as large is four times the work.")
      .property(
          "rippleSpeed", [](const C &c) { return c.ripples().speed; },
          [](C &c, float value) {
            c.change(&Ripples::speed, std::max(value, 0.0f), "rippleSpeed");
          })
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Step, 0.1)
      .meta(PhMeta::Unit, "m/s")
      .meta(PhMeta::Description, "How fast a ripple goes.")
      .property(
          "settling", [](const C &c) { return c.ripples().settling; },
          [](C &c, float value) {
            c.change(&Ripples::settling, std::max(value, 0.0f), "settling");
          })
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Step, 0.1)
      .meta(PhMeta::Description,
            "How fast ripples die down. 0 hardly lets them.")
      .property(
          "closed", [](const C &c) { return c.ripples().closed; },
          [](C &c, bool value) { c.change(&Ripples::closed, value, "closed"); })
      .meta(PhMeta::Description, "Its edges throw ripples back, as the walls "
                                 "of a pool. Off, they run out there.")
      .property(
          "rippleStrength", [](const C &c) { return c.ripples().strength; },
          [](C &c, float value) {
            c.change(&Ripples::strength, std::clamp(value, 0.0f, 10.0f),
                     "rippleStrength");
          })
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 10)
      .meta(PhMeta::Step, 0.1)
      .meta(PhMeta::Description, "How much what goes in stirs it.")
      .property(
          "rain", [](const C &c) { return c.ripples().rain; },
          [](C &c, float value) {
            c.change(&Ripples::rain, std::max(value, 0.0f), "rain");
          })
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Step, 1)
      .meta(PhMeta::Unit, "/m²/s")
      .meta(PhMeta::Description,
            "How many drops of rain fall on each square metre a second.")
      .property(
          "rainSize", [](const C &c) { return c.ripples().rainSize; },
          [](C &c, float value) {
            c.change(&Ripples::rainSize, std::max(value, 0.001f), "rainSize");
          })
      .meta(PhMeta::Min, 0.001)
      .meta(PhMeta::Step, 0.005)
      .meta(PhMeta::Unit, "m")
      .meta(PhMeta::Description, "How large the hollow a drop makes is.")
      .property("collisionMask", &C::collisionMask, &C::setCollisionMask)
      .meta(PhMeta::Description,
            "Which layers' colliders stir it and float in it, a bit each; 0 "
            "for none.")
      .property("buoyancy", &C::buoyancy, &C::setBuoyancy)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 10)
      .meta(PhMeta::Step, 0.1)
      .meta(PhMeta::Description,
            "How well things float: 2 leaves half of them out of the water, 1 "
            "just holds them, and at 0 all sink. Times the Buoyancy Scale of "
            "each Rigid Body.")
      .property("drag", &C::drag, &C::setDrag)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Step, 0.1)
      .meta(PhMeta::Description,
            "How much the water holds back what moves in it.")
      .property("source", &C::source, &C::setSource)
      .meta(PhMeta::Description,
            "A node whose points stir it as well: its particles, its point "
            "cloud, or what its sensor measures, people walking through it.")
      .property("sourceRadius", &C::sourceRadius, &C::setSourceRadius)
      .meta(PhMeta::Min, 0.001)
      .meta(PhMeta::Step, 0.01)
      .meta(PhMeta::Unit, "m")
      .meta(PhMeta::Description, "How large each of those is.")
      .property("touchable", &C::touchable, &C::setTouchable)
      .meta(PhMeta::Description,
            "A mouse or a finger on the picture stirs it while the scene "
            "plays.")
      .property("touchRadius", &C::touchRadius, &C::setTouchRadius)
      .meta(PhMeta::Min, 0.001)
      .meta(PhMeta::Step, 0.01)
      .meta(PhMeta::Unit, "m")
      .meta(PhMeta::Description, "How large that finger is.")
      .property("material", &C::material, &C::setMaterial)
      .meta(PhMeta::Description,
            "Drawn with this in place of its own look, which all that follows "
            "is about. A metre of the water is 1 of its texture coordinates.")
      .property(
          "color", [](const C &c) { return c.look().color; },
          [](C &c, const PhColor &value) {
            c.change(&Look::color, value, "color");
          })
      .meta(PhMeta::Description, "The water's own colour, where it is deep.")
      .property(
          "clarity", [](const C &c) { return c.look().clarity; },
          [](C &c, float value) {
            c.change(&Look::clarity, std::max(value, 0.01f), "clarity");
          })
      .meta(PhMeta::Min, 0.01)
      .meta(PhMeta::Step, 0.1)
      .meta(PhMeta::Unit, "m")
      .meta(PhMeta::Description, "How far one sees into it: what is that much "
                                 "below is dimmed to about half.")
      .property(
          "roughness", [](const C &c) { return c.look().roughness; },
          [](C &c, float value) {
            c.change(&Look::roughness, std::clamp(value, 0.0f, 1.0f),
                     "roughness");
          })
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 1)
      .meta(PhMeta::Step, 0.01)
      .meta(PhMeta::Description,
            "How dull the surface itself is, besides its waves.")
      .property(
          "refraction", [](const C &c) { return c.look().refraction; },
          [](C &c, float value) {
            c.change(&Look::refraction, std::clamp(value, 0.0f, 3.0f),
                     "refraction");
          })
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 3)
      .meta(PhMeta::Step, 0.05)
      .meta(PhMeta::Description, "How much what is below it seems to move with "
                                 "the waves. 1 is as water does it.")
      .property(
          "foam", [](const C &c) { return c.waves().foam; },
          [](C &c, float value) {
            c.change(&Waves::foam, std::clamp(value, 0.0f, 1.0f), "foam");
          })
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 1)
      .meta(PhMeta::Step, 0.05)
      .meta(PhMeta::Description,
            "How soon the crests of the wind's waves break and are white.")
      .property(
          "foamAmount", [](const C &c) { return c.look().foam; },
          [](C &c, float value) {
            c.change(&Look::foam, std::clamp(value, 0.0f, 1.0f), "foamAmount");
          })
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 1)
      .meta(PhMeta::Step, 0.05)
      .meta(PhMeta::Description,
            "How much is seen of all the foam, that of ripples as well.")
      .property(
          "foamColor", [](const C &c) { return c.look().foamColor; },
          [](C &c, const PhColor &value) {
            c.change(&Look::foamColor, value, "foamColor");
          })
      .meta(PhMeta::Description, "The colour of the foam.")
      .property(
          "shoreFoam", [](const C &c) { return c.look().shoreFoam; },
          [](C &c, float value) {
            c.change(&Look::shoreFoam, std::max(value, 0.0f), "shoreFoam");
          })
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Step, 0.05)
      .meta(PhMeta::Unit, "m")
      .meta(PhMeta::Description,
            "Foam where it is shallower than this, round what stands in it.")
      .property("playbackRate", &C::playbackRate, &C::setPlaybackRate)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Step, 0.05)
      .meta(PhMeta::Description, "How fast its time goes: 0.5 is slow motion.")
      .property("playOnStart", &C::playOnStart, &C::setPlayOnStart)
      .meta(PhMeta::Description, "Begins when the scene does.")
      .readOnlyProperty("position", &C::position)
      .meta(PhMeta::Unit, "s")
      .meta(PhMeta::Description, "How long it has been playing.")
      .method("play", &C::play)
      .meta(PhMeta::Description, "Begins, or goes on from a pause.")
      .method("pause", &C::pause)
      .meta(PhMeta::Description, "Holds it where it is.")
      .method("stop", &C::stop)
      .meta(PhMeta::Description, "Lies still, as at the start.")
      .method("seek", &C::seek)
      .params({"seconds"})
      .meta(PhMeta::Description,
            "Shows the wind's waves as they are that long after the start. "
            "Ripples begin anew.")
      .method("splash", &C::splash)
      .params({"position", "radius", "depth"})
      .meta(PhMeta::Description,
            "Something so large falls in at that place of the world, and "
            "leaves a hollow so deep, in metres.")
      .method("heightAt", &C::heightAt)
      .params({"position"})
      .meta(PhMeta::Description,
            "How high the wind's waves stand at that place of the world, over "
            "where the water lies when still, in metres. Ripples are not in "
            "it.");
}
