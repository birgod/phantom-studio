#include "PhProjectorComponent3d.hpp"
#include "PhEngine.hpp"
#include "PhGpuDevice.hpp"
#include "PhGpuPrimitiveBatch.hpp"
#include "PhGpuSampler.hpp"
#include "PhGpuServer.hpp"
#include "PhGpuTexture.hpp"
#include "PhNode3d.hpp"
#include "PhProjection3d.hpp"
#include "PhReflection.hpp"
#include "PhResourceRef.hpp"
#include "PhTextureResource.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>

namespace {

constexpr float PROJECTOR_GIZMO_WIDTH_PX = 2.0f;
constexpr float PROJECTOR_PICK_RADIUS_PX = 8.0f;
const PhColor PROJECTOR_COLOR{1.0f, 1.0f, 1.0f, 1.0f};
const PhColor PROJECTOR_SELECTED_COLOR{1.0f, 0.6f, 0.1f, 1.0f};

PhProjection3d::Type
toProjectionType(PhProjectorComponent3d::ProjectionType type) {
  return type == PhProjectorComponent3d::ProjectionType::Orthographic
             ? PhProjection3d::Type::Orthographic
             : PhProjection3d::Type::Perspective;
}

float aspectRatioOf(const PhVector2i &resolution) {
  return static_cast<float>(resolution.x()) /
         static_cast<float>(resolution.y());
}

PhProjectorComponent3d::ProjectionType
toProjectorProjectionType(PhProjection3d::Type type) {
  return type == PhProjection3d::Type::Orthographic
             ? PhProjectorComponent3d::ProjectionType::Orthographic
             : PhProjectorComponent3d::ProjectionType::Perspective;
}

struct ProjectionVisualization {
  PhVector3f origin;
  std::array<PhVector3f, 4> corners;
  // Wide, flat rectangle on the top edge, distinguishing the projector gizmo
  // from the camera's triangular "up" marker.
  std::array<PhVector3f, 4> marker;
};

PhVector3f transformPoint(const PhMatrix4f &matrix, const PhVector3f &point) {
  const PhVector4f transformed(
      matrix * PhVector4f(point.x(), point.y(), point.z(), 1.0f));
  return {transformed.x(), transformed.y(), transformed.z()};
}

PhVector3f visualizationAxis(const PhMatrix4f &matrix, int column) {
  return PhVector3f(matrix(0, column), matrix(1, column), matrix(2, column))
      .normalized();
}

// Fixed real-world size of the projector gizmo (15 cm). A real-size marker is
// always 1:1, so it never balloons on zoom-in and does not change with the view
// camera's position.
constexpr float GIZMO_SIZE = 0.15f;

bool buildProjectionVisualization(const PhProjectorComponent3d &projector,
                                  float size,
                                  ProjectionVisualization &visualization) {
  if (!projector.getNode())
    return false;

  const float DISPLAY_DEPTH = size;
  const float MARKER_HALF_WIDTH = 0.3f * size;
  const float MARKER_BASE_OFFSET = 0.025f * size;
  const float MARKER_HEIGHT = 0.12f * size;

  const PhMatrix4f world = projector.getNode()->getWorldMatrix();
  const float fovRadians =
      projector.getFieldOfView() * (std::numbers::pi_v<float> / 180.0f);
  const float halfHeight = std::tan(fovRadians * 0.5f) * DISPLAY_DEPTH;
  const float halfWidth = halfHeight * projector.getAspectRatio();
  const PhVector2f lensShift = projector.getLensShift();
  const float shiftX = lensShift.x() * halfWidth;
  const float shiftY = lensShift.y() * halfHeight;

  visualization.origin = transformPoint(world, {0.0f, 0.0f, 0.0f});
  visualization.corners = {
      transformPoint(world,
                     {-halfWidth + shiftX, halfHeight + shiftY, DISPLAY_DEPTH}),
      transformPoint(world,
                     {halfWidth + shiftX, halfHeight + shiftY, DISPLAY_DEPTH}),
      transformPoint(world,
                     {halfWidth + shiftX, -halfHeight + shiftY, DISPLAY_DEPTH}),
      transformPoint(
          world, {-halfWidth + shiftX, -halfHeight + shiftY, DISPLAY_DEPTH}),
  };

  const PhVector3f topCenter =
      (visualization.corners[0] + visualization.corners[1]) * 0.5f;
  const PhVector3f right = visualizationAxis(world, 0);
  const PhVector3f up = visualizationAxis(world, 1);
  const PhVector3f markerBase = topCenter + up * MARKER_BASE_OFFSET;
  const PhVector3f markerTop = markerBase + up * MARKER_HEIGHT;
  visualization.marker = {
      markerBase - right * MARKER_HALF_WIDTH,
      markerBase + right * MARKER_HALF_WIDTH,
      markerTop + right * MARKER_HALF_WIDTH,
      markerTop - right * MARKER_HALF_WIDTH,
  };
  return true;
}

bool projectToScreen(const PhVector3f &point, const PhMatrix4f &viewProjection,
                     float viewportWidth, float viewportHeight,
                     PhVector2f &screen) {
  const PhVector4f clip(viewProjection *
                        PhVector4f(point.x(), point.y(), point.z(), 1.0f));
  if (clip.w() <= 1e-6f)
    return false;

  const float ndcZ = clip.z() / clip.w();
  if (ndcZ < 0.0f || ndcZ > 1.0f)
    return false;

  const float ndcX = clip.x() / clip.w();
  const float ndcY = clip.y() / clip.w();
  screen = {(ndcX * 0.5f + 0.5f) * viewportWidth,
            (0.5f - ndcY * 0.5f) * viewportHeight};
  return true;
}

float visualizationHitDistance(const ProjectionVisualization &visualization,
                               const PhVector2f &cursor,
                               const PhMatrix4f &viewProjection,
                               float viewportWidth, float viewportHeight,
                               const PhVector3f &rayOrigin,
                               const PhVector3f &rayDirection) {
  float bestT = -1.0f;
  const float radiusSquared =
      PROJECTOR_PICK_RADIUS_PX * PROJECTOR_PICK_RADIUS_PX;

  auto testSegment = [&](const PhVector3f &a, const PhVector3f &b) {
    PhVector2f screenA;
    PhVector2f screenB;
    if (!projectToScreen(a, viewProjection, viewportWidth, viewportHeight,
                         screenA) ||
        !projectToScreen(b, viewProjection, viewportWidth, viewportHeight,
                         screenB))
      return;

    const PhVector2f delta = screenB - screenA;
    const float lengthSquared = delta.squaredNorm();
    const float u =
        lengthSquared > 1e-6f
            ? std::clamp((cursor - screenA).dot(delta) / lengthSquared, 0.0f,
                         1.0f)
            : 0.0f;
    const PhVector2f closest = screenA + delta * u;
    if ((cursor - closest).squaredNorm() > radiusSquared)
      return;

    const PhVector3f worldPoint = a + (b - a) * u;
    const float t = (worldPoint - rayOrigin).dot(rayDirection);
    if (t > 0.0f && (bestT < 0.0f || t < bestT))
      bestT = t;
  };

  for (size_t i = 0; i < visualization.corners.size(); ++i) {
    testSegment(visualization.origin, visualization.corners[i]);
    testSegment(visualization.corners[i],
                visualization.corners[(i + 1) % visualization.corners.size()]);
  }
  for (size_t i = 0; i < visualization.marker.size(); ++i)
    testSegment(visualization.marker[i],
                visualization.marker[(i + 1) % visualization.marker.size()]);

  return bestT;
}

} // namespace

struct PhProjectorComponent3d::Impl {
  PhProjection3d projection;
  PhVector2i resolution = PhVector2i(1920, 1080);
  PhResourceRef<PhTextureResource> texture;
  PhColor color = PhColor(1.0f, 1.0f, 1.0f, 1.0f);
  float intensity = 1.0f;
  float opacity = 1.0f;
  float angleFadeStart = 0.05f;
  float angleFadeEnd = 0.25f;
  float occlusionBias = 0.001f;
  int occlusionMapSize = 1024;
  std::unique_ptr<PhGpuTexture> occlusionColorTarget;
  std::unique_ptr<PhGpuTexture> occlusionDepthTarget;
  std::unique_ptr<PhGpuSampler> occlusionDepthSampler;
  bool active = false;

  uint64_t occlusionSignature = 0;
  bool occlusionRendered = false;
};

PhProjectorComponent3d::PhProjectorComponent3d()
    : _impl(std::make_unique<Impl>()) {
  _impl->projection.setAspectRatio(aspectRatioOf(_impl->resolution));
}

PhProjectorComponent3d::~PhProjectorComponent3d() = default;

void PhProjectorComponent3d::setPerspective(float fieldOfView, float nearPlane,
                                            float farPlane) {
  if (_impl->projection.getType() == PhProjection3d::Type::Perspective &&
      _impl->projection.getFieldOfView() == fieldOfView &&
      _impl->projection.getNearPlane() == nearPlane &&
      _impl->projection.getFarPlane() == farPlane)
    return;
  _impl->projection.setPerspective(
      fieldOfView, aspectRatioOf(_impl->resolution), nearPlane, farPlane);
  notifyPropertyChanged("projection");
}

void PhProjectorComponent3d::setOrthographic(float left, float right,
                                             float bottom, float top,
                                             float nearPlane, float farPlane) {
  if (_impl->projection.getType() == PhProjection3d::Type::Orthographic &&
      _impl->projection.getOrthographicLeft() == left &&
      _impl->projection.getOrthographicRight() == right &&
      _impl->projection.getOrthographicBottom() == bottom &&
      _impl->projection.getOrthographicTop() == top &&
      _impl->projection.getNearPlane() == nearPlane &&
      _impl->projection.getFarPlane() == farPlane)
    return;
  _impl->projection.setOrthographic(left, right, bottom, top, nearPlane,
                                    farPlane);
  notifyPropertyChanged("projection");
}

void PhProjectorComponent3d::setProjectionType(ProjectionType type) {
  if (_impl->projection.getType() == toProjectionType(type))
    return;
  _impl->projection.setType(toProjectionType(type));
  notifyPropertyChanged("projectionType");
}

PhProjectorComponent3d::ProjectionType
PhProjectorComponent3d::getProjectionType() const {
  return toProjectorProjectionType(_impl->projection.getType());
}

PhMatrix4f PhProjectorComponent3d::getProjectionMatrix() const {
  return _impl->projection.getMatrix();
}

PhMatrix4f PhProjectorComponent3d::getViewMatrix() const {
  if (!getNode())
    return PhMatrix4f::Identity();
  return PhProjection3d::getGpuViewMatrix(getNode()->getWorldMatrix());
}

PhMatrix4f PhProjectorComponent3d::getViewProjectionMatrix() const {
  return getProjectionMatrix() * getViewMatrix();
}

void PhProjectorComponent3d::setFieldOfView(float fieldOfView) {
  if (_impl->projection.getFieldOfView() == fieldOfView)
    return;
  _impl->projection.setFieldOfView(fieldOfView);
  notifyPropertyChanged("fieldOfView");
}

float PhProjectorComponent3d::getFieldOfView() const {
  return _impl->projection.getFieldOfView();
}

void PhProjectorComponent3d::setResolution(const PhVector2i &resolution) {
  const PhVector2i clamped(std::max(resolution.x(), 1),
                           std::max(resolution.y(), 1));
  if (_impl->resolution == clamped)
    return;
  _impl->resolution = clamped;
  _impl->projection.setAspectRatio(aspectRatioOf(clamped));
  notifyPropertyChanged("resolution");
  notifyPropertyChanged("aspectRatio");
}

PhVector2i PhProjectorComponent3d::getResolution() const {
  return _impl->resolution;
}

float PhProjectorComponent3d::getAspectRatio() const {
  return _impl->projection.getAspectRatio();
}

void PhProjectorComponent3d::setNearPlane(float nearPlane) {
  if (_impl->projection.getNearPlane() == nearPlane)
    return;
  _impl->projection.setNearPlane(nearPlane);
  notifyPropertyChanged("nearPlane");
}

float PhProjectorComponent3d::getNearPlane() const {
  return _impl->projection.getNearPlane();
}

void PhProjectorComponent3d::setFarPlane(float farPlane) {
  if (_impl->projection.getFarPlane() == farPlane)
    return;
  _impl->projection.setFarPlane(farPlane);
  notifyPropertyChanged("farPlane");
}

float PhProjectorComponent3d::getFarPlane() const {
  return _impl->projection.getFarPlane();
}

void PhProjectorComponent3d::setLensShift(const PhVector2f &shift) {
  if (_impl->projection.getLensShift() == shift)
    return;
  _impl->projection.setLensShift(shift);
  notifyPropertyChanged("lensShift");
}

PhVector2f PhProjectorComponent3d::getLensShift() const {
  return _impl->projection.getLensShift();
}

void PhProjectorComponent3d::setTexture(
    PhSharedRef<PhTextureResource> texture) {
  if (_impl->texture.shared() == texture.shared())
    return;
  _impl->texture.set(texture.shared());
  _impl->texture.setActive(_impl->active);
  notifyPropertyChanged("texture");
}

PhSharedRef<PhTextureResource> PhProjectorComponent3d::getTexture() const {
  return _impl->texture.shared();
}

void PhProjectorComponent3d::setColor(const PhColor &color) {
  if (_impl->color == color)
    return;
  _impl->color = color;
  notifyPropertyChanged("color");
}

PhColor PhProjectorComponent3d::getColor() const { return _impl->color; }

void PhProjectorComponent3d::setIntensity(float intensity) {
  if (_impl->intensity == intensity)
    return;
  _impl->intensity = intensity;
  notifyPropertyChanged("intensity");
}

float PhProjectorComponent3d::getIntensity() const { return _impl->intensity; }

void PhProjectorComponent3d::setOpacity(float opacity) {
  if (_impl->opacity == opacity)
    return;
  _impl->opacity = opacity;
  notifyPropertyChanged("opacity");
}

float PhProjectorComponent3d::getOpacity() const { return _impl->opacity; }

void PhProjectorComponent3d::setAngleFadeStart(float angleFadeStart) {
  if (_impl->angleFadeStart == angleFadeStart)
    return;
  _impl->angleFadeStart = angleFadeStart;
  notifyPropertyChanged("angleFadeStart");
}

float PhProjectorComponent3d::getAngleFadeStart() const {
  return _impl->angleFadeStart;
}

void PhProjectorComponent3d::setAngleFadeEnd(float angleFadeEnd) {
  if (_impl->angleFadeEnd == angleFadeEnd)
    return;
  _impl->angleFadeEnd = angleFadeEnd;
  notifyPropertyChanged("angleFadeEnd");
}

float PhProjectorComponent3d::getAngleFadeEnd() const {
  return _impl->angleFadeEnd;
}

void PhProjectorComponent3d::setOcclusionBias(float bias) {
  if (_impl->occlusionBias == bias)
    return;
  _impl->occlusionBias = bias;
  notifyPropertyChanged("occlusionBias");
}

float PhProjectorComponent3d::getOcclusionBias() const {
  return _impl->occlusionBias;
}

void PhProjectorComponent3d::setOcclusionMapSize(int size) {
  if (_impl->occlusionMapSize == size)
    return;
  _impl->occlusionMapSize = size;
  _impl->occlusionColorTarget.reset();
  _impl->occlusionDepthTarget.reset();
  _impl->occlusionDepthSampler.reset();
  notifyPropertyChanged("occlusionMapSize");
}

int PhProjectorComponent3d::getOcclusionMapSize() const {
  return _impl->occlusionMapSize;
}

bool PhProjectorComponent3d::prepareOcclusionResources() {
  if (_impl->occlusionMapSize <= 0)
    return false;

  const uint32_t size = static_cast<uint32_t>(_impl->occlusionMapSize);
  const bool matches =
      _impl->occlusionColorTarget && _impl->occlusionColorTarget->isValid() &&
      _impl->occlusionColorTarget->width() == size &&
      _impl->occlusionColorTarget->height() == size &&
      _impl->occlusionDepthTarget && _impl->occlusionDepthTarget->isValid() &&
      _impl->occlusionDepthTarget->width() == size &&
      _impl->occlusionDepthTarget->height() == size &&
      _impl->occlusionDepthSampler && _impl->occlusionDepthSampler->isValid();
  if (matches)
    return true;

  auto *gs = PhEngine::getInstance().getSubsystem<PhGpuServer>();
  if (!gs || !gs->getDevice())
    return false;
  auto *device = gs->getDevice();

  auto color = device->newTexture();
  color->setType(PhGpuTextureType::Texture2D);
  color->setFormat(PhGpuTextureFormat::R8);
  color->setUsage(PhGpuTextureUsage::ColorTarget);
  color->setSize(size, size);
  color->setMipLevels(1);
  if (!color->create())
    return false;

  auto depth = device->newTexture();
  depth->setType(PhGpuTextureType::Texture2D);
  depth->setFormat(PhGpuTextureFormat::D32F);
  depth->setUsage(PhGpuTextureUsage::DepthStencilTarget |
                  PhGpuTextureUsage::Sampler);
  depth->setSize(size, size);
  depth->setMipLevels(1);
  if (!depth->create())
    return false;

  auto sampler = device->newSampler();
  sampler->setMinFilter(PhGpuSamplerFilter::Nearest);
  sampler->setMagFilter(PhGpuSamplerFilter::Nearest);
  sampler->setAddressModeU(PhGpuSamplerAddressMode::ClampToEdge);
  sampler->setAddressModeV(PhGpuSamplerAddressMode::ClampToEdge);
  sampler->setAddressModeW(PhGpuSamplerAddressMode::ClampToEdge);
  if (!sampler->create())
    return false;

  _impl->occlusionColorTarget = std::move(color);
  _impl->occlusionDepthTarget = std::move(depth);
  _impl->occlusionDepthSampler = std::move(sampler);
  // The fresh targets hold no depth yet, so nothing cached may be reused.
  _impl->occlusionRendered = false;
  return true;
}

bool PhProjectorComponent3d::occlusionMapMatches(uint64_t signature) const {
  return _impl->occlusionRendered && _impl->occlusionSignature == signature;
}

void PhProjectorComponent3d::markOcclusionMapRendered(uint64_t signature) {
  _impl->occlusionSignature = signature;
  _impl->occlusionRendered = true;
}

PhGpuTexture *PhProjectorComponent3d::getOcclusionColorTarget() const {
  return _impl->occlusionColorTarget.get();
}

PhGpuTexture *PhProjectorComponent3d::getOcclusionDepthTarget() const {
  return _impl->occlusionDepthTarget.get();
}

bool PhProjectorComponent3d::getRenderData(PhProjectorRenderData &out) {
  auto *texture = _impl->texture.get();
  if (!getNode() || !texture)
    return false;

  if (!texture->isGpuReady() || !texture->getGpuTexture() ||
      !texture->getGpuSampler())
    return false;

  const PhMatrix4f world = getNode()->getWorldMatrix();
  out.viewProjection = getViewProjectionMatrix();
  out.position = {world(0, 3), world(1, 3), world(2, 3)};
  out.color = _impl->color;
  out.intensity = _impl->intensity;
  out.opacity = _impl->opacity;
  out.angleFadeStart = _impl->angleFadeStart;
  out.angleFadeEnd = _impl->angleFadeEnd;
  out.occlusionBias = _impl->occlusionBias;
  out.texture = texture->getGpuTexture();
  out.sampler = texture->getGpuSampler();
  out.occlusionDepthTexture = _impl->occlusionDepthTarget.get();
  out.occlusionDepthSampler = _impl->occlusionDepthSampler.get();
  if (!out.occlusionDepthTexture || !out.occlusionDepthSampler)
    return false;
  return true;
}

void PhProjectorComponent3d::renderGizmo(const PhEditorDrawContext &context) {
  ProjectionVisualization visualization;
  if (!buildProjectionVisualization(*this, GIZMO_SIZE, visualization))
    return;

  const PhColor &color =
      context.selected ? PROJECTOR_SELECTED_COLOR : PROJECTOR_COLOR;
  context.batch.addFrustum(visualization.origin, visualization.corners.data(),
                           PROJECTOR_GIZMO_WIDTH_PX, color);

  const uint16_t indices[6] = {0, 1, 2, 0, 2, 3};
  context.batch.addTriangles(visualization.marker.data(),
                             visualization.marker.size(), indices, 6, color);
}

float PhProjectorComponent3d::pick(const PhPickContext &context) const {
  ProjectionVisualization visualization;
  if (!buildProjectionVisualization(*this, GIZMO_SIZE, visualization))
    return -1.0f;
  return visualizationHitDistance(visualization, context.cursor,
                                  context.viewProjection, context.viewportWidth,
                                  context.viewportHeight, context.rayOrigin,
                                  context.rayDirection);
}

void PhProjectorComponent3d::onLoad() {
  _impl->active = true;
  _impl->texture.setActive(true);
}

void PhProjectorComponent3d::onUnload() {
  _impl->active = false;
  _impl->texture.setActive(false);
}

void PhProjectorComponent3d::onUpdate(double deltaTime) {
  (void)deltaTime;
  if (_impl->texture)
    _impl->texture->update();
}

PH_REGISTRATION {
  PhType<PhProjectorComponent3d>("PhProjectorComponent3d")
      .module("Phantom.Scene3d")
      .constructor<>()
      .base_class<PhComponent3d>()
      .type_meta(PhMeta::NodePreset, "Projector")
      .type_meta(PhMeta::PresetCategory, "Rendering")
      .begin_enum<PhProjectorComponent3d::ProjectionType>("ProjectionType")
      .value("Perspective", PhProjectorComponent3d::ProjectionType::Perspective)
      .value("Orthographic",
             PhProjectorComponent3d::ProjectionType::Orthographic)
      .end_enum()
      .property("projectionType", &PhProjectorComponent3d::getProjectionType,
                &PhProjectorComponent3d::setProjectionType)
      .property("fieldOfView", &PhProjectorComponent3d::getFieldOfView,
                &PhProjectorComponent3d::setFieldOfView)
      .property_meta(PhMeta::Step, 1.0f)
      .property_meta(PhMeta::Min, 1.0f)
      .property_meta(PhMeta::Max, 179.0f)
      .property_meta(PhMeta::Widget, "slider")
      .property("resolution", &PhProjectorComponent3d::getResolution,
                &PhProjectorComponent3d::setResolution)
      .property_meta(PhMeta::Min, 1)
      .readonly_property(
          "aspectRatio",
          [](const PhProjectorComponent3d &p) { return p.getAspectRatio(); })
      .property("nearPlane", &PhProjectorComponent3d::getNearPlane,
                &PhProjectorComponent3d::setNearPlane)
      .property_meta(PhMeta::Step, 0.1f)
      .property_meta(PhMeta::Min, 0.001f)
      .property("farPlane", &PhProjectorComponent3d::getFarPlane,
                &PhProjectorComponent3d::setFarPlane)
      .property_meta(PhMeta::Step, 0.1f)
      .property_meta(PhMeta::Min, 0.1f)
      .property("lensShift", &PhProjectorComponent3d::getLensShift,
                &PhProjectorComponent3d::setLensShift)
      .property_meta(PhMeta::Step, 0.01f)
      .property("texture", &PhProjectorComponent3d::getTexture,
                &PhProjectorComponent3d::setTexture)
      .property("color", &PhProjectorComponent3d::getColor,
                &PhProjectorComponent3d::setColor)
      .property("intensity", &PhProjectorComponent3d::getIntensity,
                &PhProjectorComponent3d::setIntensity)
      .property_meta(PhMeta::Step, 0.1f)
      .property_meta(PhMeta::Min, 0.0f)
      .property("opacity", &PhProjectorComponent3d::getOpacity,
                &PhProjectorComponent3d::setOpacity)
      .property_meta(PhMeta::Step, 0.01f)
      .property_meta(PhMeta::Min, 0.0f)
      .property_meta(PhMeta::Max, 1.0f)
      .property("angleFadeStart", &PhProjectorComponent3d::getAngleFadeStart,
                &PhProjectorComponent3d::setAngleFadeStart)
      .property_meta(PhMeta::Step, 0.01f)
      .property_meta(PhMeta::Min, -1.0f)
      .property_meta(PhMeta::Max, 1.0f)
      .property("angleFadeEnd", &PhProjectorComponent3d::getAngleFadeEnd,
                &PhProjectorComponent3d::setAngleFadeEnd)
      .property_meta(PhMeta::Step, 0.01f)
      .property_meta(PhMeta::Min, -1.0f)
      .property_meta(PhMeta::Max, 1.0f)
      .property("occlusionBias", &PhProjectorComponent3d::getOcclusionBias,
                &PhProjectorComponent3d::setOcclusionBias)
      .property_meta(PhMeta::Step, 0.0001f)
      .property_meta(PhMeta::Min, 0.0f)
      .property("occlusionMapSize",
                &PhProjectorComponent3d::getOcclusionMapSize,
                &PhProjectorComponent3d::setOcclusionMapSize)
      .property_meta(PhMeta::Step, 128)
      .property_meta(PhMeta::Min, 64)
      .property_meta(PhMeta::Max, 4096);
}
