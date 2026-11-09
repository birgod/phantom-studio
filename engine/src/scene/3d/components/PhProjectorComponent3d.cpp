#include "PhProjectorComponent3d.hpp"
#include "PhCameraComponent3d.hpp"
#include "PhEngine.hpp"
#include "PhGpuDevice.hpp"
#include "PhGpuSampler.hpp"
#include "PhGpuServer.hpp"
#include "PhGpuTexture.hpp"
#include "PhLensResource.hpp"
#include "PhLensedOptics.hpp"
#include "PhNode3d.hpp"
#include "PhPointAlignResource.hpp"
#include "PhPrimitiveBatch.hpp"
#include "PhProjection3d.hpp"
#include "PhProjectorCalibratorResource.hpp"
#include "PhReflection.hpp"
#include "PhStructuredLightResource.hpp"
#include "PhTextureResource.hpp"
#include "PhTransform.hpp"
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
  const float halfWidth =
      halfHeight * projector.getAspectRatio() / projector.getPixelAspect();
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
  PhRef<PhStructuredLightResource> structuredLight;
  PhRef<PhNode3d> scanCamera;
  bool scanSolvesLens = false;
  PhRef<PhProjectorCalibratorResource> calibrator;
  PhRef<PhPointAlignResource> pointAlign;
  PhProjection3d projection;
  PhLensedOptics optics;
  const PhProjection3d &effective() const {
    return optics.projection(projection, resolution);
  }
  PhVector2i resolution = PhVector2i(1920, 1080);
  PhLensDistortion distortion = PhLensDistortion::None;
  std::array<float, 8> coefficients{};
  bool drawDistortion = true;
  PhRef<PhTextureResource> texture;
  PhColor color = PhColor(1.0f, 1.0f, 1.0f, 1.0f);
  float intensity = 1.0f;
  float opacity = 1.0f;
  float angleFadeStart = 0.05f;
  float angleFadeEnd = 0.25f;
  float occlusionBias = 0.001f;
  // What a projector is. Decal is the other way of looking at the same device.
  PhProjectorComponent3d::ShadingMode shadingMode =
      PhProjectorComponent3d::ShadingMode::Light;
  PhProjectorComponent3d::BlendMode blendMode =
      PhProjectorComponent3d::BlendMode::Normal;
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
  return _impl->effective().getMatrix();
}

PhMatrix4f PhProjectorComponent3d::getViewMatrix() const {
  if (!getNode())
    return PhMatrix4f::Identity();
  return PhProjection3d::getGpuViewMatrix(getEyeMatrix());
}

PhRef<PhPointAlignResource> PhProjectorComponent3d::getPointAlign() const {
  return _impl->pointAlign;
}

void PhProjectorComponent3d::setPointAlign(PhRef<PhPointAlignResource> align) {
  _impl->pointAlign = std::move(align);
  notifyPropertyChanged("pointAlign");
}

PhMatrix4f PhProjectorComponent3d::getEyeMatrix() const {
  if (!getNode())
    return PhMatrix4f::Identity();
  PhMatrix4f eye = getNode()->getWorldMatrix();
  const float offset = _impl->optics.state().nodalOffset;
  if (offset != 0.0f && _impl->optics.hasLens())
    for (int row = 0; row < 3; ++row)
      eye(row, 3) += eye(row, 2) * offset;
  return eye;
}

PhRef<PhLensResource> PhProjectorComponent3d::getLens() const {
  return _impl->optics.getLens();
}

void PhProjectorComponent3d::setLens(PhRef<PhLensResource> lens) {
  _impl->optics.setLens(std::move(lens));
  notifyPropertyChanged("lens");
}

float PhProjectorComponent3d::getZoom() const {
  return _impl->optics.getZoom();
}

void PhProjectorComponent3d::setZoom(float zoom) {
  if (_impl->optics.getZoom() == zoom)
    return;
  _impl->optics.setZoom(zoom);
  notifyPropertyChanged("zoom");
}

float PhProjectorComponent3d::getFocus() const {
  return _impl->optics.getFocus();
}

void PhProjectorComponent3d::setFocus(float focus) {
  if (_impl->optics.getFocus() == focus)
    return;
  _impl->optics.setFocus(focus);
  notifyPropertyChanged("focus");
}

float PhProjectorComponent3d::getTypedFieldOfView() const {
  return _impl->projection.getFieldOfView();
}

PhVector2f PhProjectorComponent3d::getTypedLensShift() const {
  return _impl->projection.getLensShift();
}

float PhProjectorComponent3d::getTypedPixelAspect() const {
  return _impl->projection.getPixelAspect();
}

bool PhProjectorComponent3d::isWithoutLens() const {
  return !_impl->optics.getLens().get();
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
  return _impl->effective().getFieldOfView();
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
  return _impl->effective().getAspectRatio();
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
  return _impl->effective().getLensShift();
}

void PhProjectorComponent3d::setPixelAspect(float pixelAspect) {
  if (!(pixelAspect > 0.0f) ||
      _impl->projection.getPixelAspect() == pixelAspect)
    return;
  _impl->projection.setPixelAspect(pixelAspect);
  notifyPropertyChanged("pixelAspect");
}

float PhProjectorComponent3d::getPixelAspect() const {
  return _impl->effective().getPixelAspect();
}

void PhProjectorComponent3d::setIntrinsics(
    const PhCameraIntrinsics &intrinsics) {
  if (!intrinsics.isValid())
    return;
  _impl->resolution = PhVector2i(intrinsics.width, intrinsics.height);
  _impl->projection.setIntrinsics(intrinsics, _impl->projection.getNearPlane(),
                                  _impl->projection.getFarPlane());
  _impl->distortion = intrinsics.distortion;
  _impl->coefficients = intrinsics.coeffs;
  for (const char *property :
       {"projectionType", "resolution", "fieldOfView", "lensShift",
        "pixelAspect", "aspectRatio", "distortion", "distortionCoefficients"})
    notifyPropertyChanged(property);
}

PhCameraIntrinsics PhProjectorComponent3d::getIntrinsics() const {
  if (_impl->projection.getType() == PhProjection3d::Type::Perspective &&
      _impl->optics.hasLens())
    return _impl->optics.state().intrinsics.filling(_impl->resolution.x(),
                                                    _impl->resolution.y());
  PhCameraIntrinsics k = _impl->effective().getIntrinsics(
      _impl->resolution.x(), _impl->resolution.y());
  k.distortion = _impl->distortion;
  k.coeffs = _impl->coefficients;
  return k;
}

PhLensDistortion PhProjectorComponent3d::getDistortion() const {
  return _impl->distortion;
}

void PhProjectorComponent3d::setDistortion(PhLensDistortion model) {
  if (_impl->distortion == model)
    return;
  _impl->distortion = model;
  notifyPropertyChanged("distortion");
}

std::vector<float> PhProjectorComponent3d::getDistortionCoefficients() const {
  return {_impl->coefficients.begin(), _impl->coefficients.end()};
}

void PhProjectorComponent3d::setDistortionCoefficients(
    const std::vector<float> &coefficients) {
  _impl->coefficients.fill(0.0f);
  std::copy_n(coefficients.begin(),
              std::min(coefficients.size(), _impl->coefficients.size()),
              _impl->coefficients.begin());
  notifyPropertyChanged("distortionCoefficients");
}

bool PhProjectorComponent3d::getDrawDistortion() const {
  return _impl->drawDistortion;
}

void PhProjectorComponent3d::setDrawDistortion(bool draw) {
  if (_impl->drawDistortion == draw)
    return;
  _impl->drawDistortion = draw;
  notifyPropertyChanged("drawDistortion");
}

PhMatrix4f
PhProjectorComponent3d::getLightMatrix(PhProjectorLensBend *bend) const {
  PhProjectorLensBend none;
  PhProjectorLensBend &out = bend ? *bend : none;
  out = {};
  const PhMatrix4f straight = getViewProjectionMatrix();
  if (!_impl->drawDistortion ||
      _impl->projection.getType() != PhProjection3d::Type::Perspective)
    return straight;
  PhMatrix4f overscan;
  out = phProjectorLensBend(getIntrinsics(), overscan);
  return overscan * straight;
}

void PhProjectorComponent3d::setTexture(PhRef<PhTextureResource> texture) {
  if (_impl->texture.shared() == texture.shared())
    return;
  _impl->texture = texture.shared();
  notifyPropertyChanged("texture");
}

PhRef<PhTextureResource> PhProjectorComponent3d::getTexture() const {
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

void PhProjectorComponent3d::setShadingMode(ShadingMode mode) {
  if (_impl->shadingMode == mode)
    return;
  _impl->shadingMode = mode;
  notifyPropertyChanged("shadingMode");
}

PhProjectorComponent3d::ShadingMode
PhProjectorComponent3d::getShadingMode() const {
  return _impl->shadingMode;
}

void PhProjectorComponent3d::setBlendMode(BlendMode mode) {
  if (_impl->blendMode == mode)
    return;
  _impl->blendMode = mode;
  notifyPropertyChanged("blendMode");
}

PhProjectorComponent3d::BlendMode PhProjectorComponent3d::getBlendMode() const {
  return _impl->blendMode;
}

bool PhProjectorComponent3d::getDepthMapMatrix(const PhAABB &, uint32_t,
                                               PhMatrix4f &out) const {
  if (!getNode())
    return false;
  // What it lights is what it sees: the same frustum, the wider one if its
  // lens bends.
  out = getLightMatrix();
  return true;
}

PhGpuTexture *PhProjectorComponent3d::getCookieTexture() const {
  auto *texture = _impl->texture.get();
  if (!texture || !texture->isGpuReady())
    return nullptr;
  return texture->getGpuTexture();
}

bool PhProjectorComponent3d::getLightData(PhLightRenderData &out) const {
  if (_impl->shadingMode != ShadingMode::Light || !getNode())
    return false;

  const PhMatrix4f world = getNode()->getWorldMatrix();
  out.kind = PhLightKind::Projector;
  out.position = {world(0, 3), world(1, 3), world(2, 3)};
  out.direction =
      PhVector3f(world(0, 2), world(1, 2), world(2, 2)).normalized();
  out.color = _impl->color;
  out.intensity = _impl->intensity;
  // A projector has no range of its own; its far plane is where it stops being
  // aimed at anything, which is the same statement.
  out.range = getFarPlane();
  // The frustum is rectangular, so the cone cosines say nothing. The shader
  // reads the matrix instead, and that is also the shadow map's, because for a
  // projector "what I light" and "what I can see" are one frustum.
  out.frustum = getLightMatrix(&out.lensBend);
  return true;
}

bool PhProjectorComponent3d::getRenderData(PhProjectorRenderData &out) {
  if (_impl->shadingMode != ShadingMode::Decal)
    return false;

  auto *texture = _impl->texture.get();
  if (!getNode() || !texture)
    return false;

  if (!texture->isGpuReady() || !texture->getGpuTexture() ||
      !texture->getGpuSampler())
    return false;

  const PhMatrix4f world = getNode()->getWorldMatrix();
  out.viewProjection = getLightMatrix(&out.lensBend);
  out.position = {world(0, 3), world(1, 3), world(2, 3)};
  out.color = _impl->color;
  out.intensity = _impl->intensity;
  out.opacity = _impl->opacity;
  out.angleFadeStart = _impl->angleFadeStart;
  out.angleFadeEnd = _impl->angleFadeEnd;
  out.occlusionBias = _impl->occlusionBias;
  out.blendMode = static_cast<int>(_impl->blendMode);
  out.texture = texture->getGpuTexture();
  out.sampler = texture->getGpuSampler();
  // occlusionTile is filled by the scene, which knows where in the shared
  // atlas this projector's map went.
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

// A marquee takes it by where it stands: the node's origin, where its gizmo is
// centred.
bool PhProjectorComponent3d::pickRect(const PhRectPickContext &context) const {
  if (!getNode())
    return false;
  const PhMatrix4f world = getNode()->getWorldMatrix();
  return context.containsPoint(
      PhVector3f(world(0, 3), world(1, 3), world(2, 3)));
}

void PhProjectorComponent3d::onUpdate(double deltaTime) {
  (void)deltaTime;
  if (_impl->texture)
    _impl->texture->update();
}

PhRef<PhProjectorCalibratorResource>
PhProjectorComponent3d::getCalibrator() const {
  return _impl->calibrator;
}

void PhProjectorComponent3d::setCalibrator(
    PhRef<PhProjectorCalibratorResource> calibrator) {
  _impl->calibrator = std::move(calibrator);
  notifyPropertyChanged("calibrator");
}

PhRef<PhStructuredLightResource>
PhProjectorComponent3d::getStructuredLight() const {
  return _impl->structuredLight;
}

void PhProjectorComponent3d::setStructuredLight(
    PhRef<PhStructuredLightResource> scanner) {
  if (_impl->structuredLight.shared() == scanner.shared())
    return;
  _impl->structuredLight = std::move(scanner);
  notifyPropertyChanged("structuredLight");
}

PhRef<PhNode3d> PhProjectorComponent3d::getScanCamera() const {
  return _impl->scanCamera;
}

void PhProjectorComponent3d::setScanCamera(PhRef<PhNode3d> camera) {
  _impl->scanCamera = std::move(camera);
  notifyPropertyChanged("scanCamera");
}

bool PhProjectorComponent3d::getScanSolvesLens() const {
  return _impl->scanSolvesLens;
}

void PhProjectorComponent3d::setScanSolvesLens(bool solves) {
  if (_impl->scanSolvesLens == solves)
    return;
  _impl->scanSolvesLens = solves;
  notifyPropertyChanged("scanSolvesLens");
}

void PhProjectorComponent3d::aimEye(PhNode3d &rig,
                                    PhCameraComponent3d &eye) const {
  rig.transform() = PhTransformf(getEyeMatrix());
  eye.setResolution(getResolution());
  eye.setPerspective(getFieldOfView(), getNearPlane(), getFarPlane());
  eye.setLensShift(getLensShift());
  eye.setPixelAspect(getPixelAspect());
  // A projector is a camera run backwards: to land straight through a lens,
  // it is sent what a camera with that lens would see.
  const PhCameraIntrinsics lens = getIntrinsics();
  eye.setDistortion(lens.distortion);
  eye.setDistortionCoefficients({lens.coeffs.begin(), lens.coeffs.end()});
  eye.setDrawDistortion(_impl->drawDistortion);
}

PH_REGISTRATION {
  PhType<PhProjectorComponent3d>("ProjectorComponent3d")
      .module("Scene3d")
      .constructor<>()
      .base_class<PhLightSource3d>()
      .type_meta(PhMeta::NodePreset, "Projector")
      .type_meta(PhMeta::PresetCategory, "Rendering")
      .type_meta(PhMeta::ComponentCommands,
                 "ApplyProjectorCalibrationCommand PlaceFromPointsCommand "
                 "PlaceProjectorFromScanCommand BakeScanToUvCommand")
      .property("structuredLight", &PhProjectorComponent3d::getStructuredLight,
                &PhProjectorComponent3d::setStructuredLight)
      .meta(PhMeta::NoClaim, true)
      .meta(PhMeta::Description,
            "A scan of this projector, for Place From Scan and Bake Scan To "
            "UV. Nothing follows it by itself.")
      .property("scanCamera", &PhProjectorComponent3d::getScanCamera,
                &PhProjectorComponent3d::setScanCamera)
      .meta(PhMeta::Description,
            "The node of the camera the scan looked through, placed where it "
            "was in the room this scene models. A Camera, or a Panoramic "
            "Camera for a 360 degree one.")
      .property("scanSolvesLens", &PhProjectorComponent3d::getScanSolvesLens,
                &PhProjectorComponent3d::setScanSolvesLens)
      .meta(PhMeta::Description,
            "Place From Scan works out the lens too. Needs a model with depth: "
            "on one flat wall a lens cannot be told from a distance.")
      .property("calibrator", &PhProjectorComponent3d::getCalibrator,
                &PhProjectorComponent3d::setCalibrator)
      .meta(PhMeta::NoClaim, true)
      .meta(PhMeta::Description,
            "Where the card's Apply Calibration takes its answer. Nothing "
            "follows it by itself.")
      .property("pointAlign", &PhProjectorComponent3d::getPointAlign,
                &PhProjectorComponent3d::setPointAlign)
      .meta(PhMeta::NoClaim, true)
      .meta(PhMeta::Description,
            "Where the card's Place From Points takes its answer. Nothing "
            "follows it by itself.")
      .begin_enum<PhProjectorComponent3d::BlendMode>("ProjectorBlendMode")
      .value("Normal", PhProjectorComponent3d::BlendMode::Normal)
      .value("Additive", PhProjectorComponent3d::BlendMode::Additive)
      .value("Multiply", PhProjectorComponent3d::BlendMode::Multiply)
      .end_enum()
      .property(
          "blendMode",
          [](const PhProjectorComponent3d &p) {
            return static_cast<int>(p.getBlendMode());
          },
          [](PhProjectorComponent3d &p, int v) {
            p.setBlendMode(static_cast<PhProjectorComponent3d::BlendMode>(v));
          })
      .meta(PhMeta::Enum, "ProjectorBlendMode")
      .begin_enum<PhProjectorComponent3d::ShadingMode>("ProjectorShadingMode")
      .value("Light", PhProjectorComponent3d::ShadingMode::Light)
      .value("Decal", PhProjectorComponent3d::ShadingMode::Decal)
      .end_enum()
      .property(
          "shadingMode",
          [](const PhProjectorComponent3d &p) {
            return static_cast<int>(p.getShadingMode());
          },
          [](PhProjectorComponent3d &p, int v) {
            p.setShadingMode(
                static_cast<PhProjectorComponent3d::ShadingMode>(v));
          })
      .meta(PhMeta::Enum, "ProjectorShadingMode")
      .begin_enum<PhProjectorComponent3d::ProjectionType>(
          "ProjectorProjectionType")
      .value("Perspective", PhProjectorComponent3d::ProjectionType::Perspective)
      .value("Orthographic",
             PhProjectorComponent3d::ProjectionType::Orthographic)
      .end_enum()
      .property("projectionType", &PhProjectorComponent3d::getProjectionType,
                &PhProjectorComponent3d::setProjectionType)
      .property("lens", &PhProjectorComponent3d::getLens,
                &PhProjectorComponent3d::setLens)
      .meta(PhMeta::NoClaim, true)
      .meta(PhMeta::Description,
            "A measured lens to throw through at the zoom and focus below.")
      .property("zoom", &PhProjectorComponent3d::getZoom,
                &PhProjectorComponent3d::setZoom)
      .meta(PhMeta::Step, 0.01f)
      .meta(PhMeta::Min, 0.0f)
      .meta(PhMeta::Max, 1.0f)
      .meta(PhMeta::Widget, "slider")
      .meta(PhMeta::EditorVisibleWhen, "hasLens")
      .property("focus", &PhProjectorComponent3d::getFocus,
                &PhProjectorComponent3d::setFocus)
      .meta(PhMeta::Step, 0.01f)
      .meta(PhMeta::Min, 0.0f)
      .meta(PhMeta::Max, 1.0f)
      .meta(PhMeta::Widget, "slider")
      .meta(PhMeta::EditorVisibleWhen, "hasLens")
      .readonly_property(
          "hasLens",
          [](const PhProjectorComponent3d &p) { return !p.isWithoutLens(); })
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::EditorVisible, false)
      .readonly_property("withoutLens", &PhProjectorComponent3d::isWithoutLens)
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::EditorVisible, false)
      .property("fieldOfView", &PhProjectorComponent3d::getTypedFieldOfView,
                &PhProjectorComponent3d::setFieldOfView)
      .meta(PhMeta::Step, 1.0f)
      .meta(PhMeta::Min, 1.0f)
      .meta(PhMeta::Max, 179.0f)
      .meta(PhMeta::Widget, "slider")
      .meta(PhMeta::EditorVisibleWhen, "withoutLens")
      .property("resolution", &PhProjectorComponent3d::getResolution,
                &PhProjectorComponent3d::setResolution)
      .meta(PhMeta::Min, 1)
      .readonly_property(
          "aspectRatio",
          [](const PhProjectorComponent3d &p) { return p.getAspectRatio(); })
      .property("nearPlane", &PhProjectorComponent3d::getNearPlane,
                &PhProjectorComponent3d::setNearPlane)
      .meta(PhMeta::Step, 0.1f)
      .meta(PhMeta::Min, 0.001f)
      .property("farPlane", &PhProjectorComponent3d::getFarPlane,
                &PhProjectorComponent3d::setFarPlane)
      .meta(PhMeta::Step, 0.1f)
      .meta(PhMeta::Min, 0.1f)
      .property("lensShift", &PhProjectorComponent3d::getTypedLensShift,
                &PhProjectorComponent3d::setLensShift)
      .meta(PhMeta::Step, 0.01f)
      .meta(PhMeta::EditorVisibleWhen, "withoutLens")
      .property("pixelAspect", &PhProjectorComponent3d::getTypedPixelAspect,
                &PhProjectorComponent3d::setPixelAspect)
      .meta(PhMeta::Step, 0.01f)
      .meta(PhMeta::Min, 0.01f)
      .meta(PhMeta::EditorVisibleWhen, "withoutLens")
      .meta(PhMeta::Description, "fx / fy: how much wider a pixel is than it "
                                 "is tall. One but for anamorphic lenses and "
                                 "what a calibration measures.")
      .property("distortion", &PhProjectorComponent3d::getDistortion,
                &PhProjectorComponent3d::setDistortion)
      .meta(PhMeta::EditorVisibleWhen, "withoutLens")
      .property("distortionCoefficients",
                &PhProjectorComponent3d::getDistortionCoefficients,
                &PhProjectorComponent3d::setDistortionCoefficients)
      .meta(PhMeta::EditorVisibleWhen, "withoutLens")
      .property("drawDistortion", &PhProjectorComponent3d::getDrawDistortion,
                &PhProjectorComponent3d::setDrawDistortion)
      .meta(PhMeta::Description,
            "Whether the lens's bending is drawn: where its light lands, and "
            "the picture rendered for it, which is bent so that what lands is "
            "straight. Costs a pass for the picture.")
      .property("intrinsics", &PhProjectorComponent3d::getIntrinsics,
                &PhProjectorComponent3d::setIntrinsics)
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::EditorVisible, false)
      .property("texture", &PhProjectorComponent3d::getTexture,
                &PhProjectorComponent3d::setTexture)
      .property("color", &PhProjectorComponent3d::getColor,
                &PhProjectorComponent3d::setColor)
      .property("intensity", &PhProjectorComponent3d::getIntensity,
                &PhProjectorComponent3d::setIntensity)
      .meta(PhMeta::Step, 0.1f)
      .meta(PhMeta::Min, 0.0f)
      .property("opacity", &PhProjectorComponent3d::getOpacity,
                &PhProjectorComponent3d::setOpacity)
      .meta(PhMeta::Step, 0.01f)
      .meta(PhMeta::Min, 0.0f)
      .meta(PhMeta::Max, 1.0f)
      .property("angleFadeStart", &PhProjectorComponent3d::getAngleFadeStart,
                &PhProjectorComponent3d::setAngleFadeStart)
      .meta(PhMeta::Step, 0.01f)
      .meta(PhMeta::Min, -1.0f)
      .meta(PhMeta::Max, 1.0f)
      .property("angleFadeEnd", &PhProjectorComponent3d::getAngleFadeEnd,
                &PhProjectorComponent3d::setAngleFadeEnd)
      .meta(PhMeta::Step, 0.01f)
      .meta(PhMeta::Min, -1.0f)
      .meta(PhMeta::Max, 1.0f)
      .property("occlusionBias", &PhProjectorComponent3d::getOcclusionBias,
                &PhProjectorComponent3d::setOcclusionBias)
      .meta(PhMeta::Step, 0.0001f)
      .meta(PhMeta::Min, 0.0f)
      .meta(PhMeta::Step, 128)
      .meta(PhMeta::Min, 64)
      .meta(PhMeta::Max, 4096);
}
