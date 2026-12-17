#include "scene/3d/components/PhProjectorComponent3d.hpp"

#include "PhEngine.hpp"
#include "gpu/PhGpuDevice.hpp"
#include "gpu/PhGpuSampler.hpp"
#include "gpu/PhGpuServer.hpp"
#include "gpu/PhGpuTexture.hpp"
#include "math/PhMath.hpp"
#include "math/PhProjection3d.hpp"
#include "math/PhTransform.hpp"
#include "reflection/PhReflection.hpp"
#include "render/PhPrimitiveBatch.hpp"
#include "resource/calibration/PhLensResource.hpp"
#include "resource/texture/PhTextureResource.hpp"
#include "scene/3d/PhLensedOptics.hpp"
#include "scene/3d/PhNode3d.hpp"
#include "scene/3d/components/PhCameraComponent3d.hpp"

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
  if (!projector.node())
    return false;

  const float DISPLAY_DEPTH = size;
  const float MARKER_HALF_WIDTH = 0.3f * size;
  const float MARKER_BASE_OFFSET = 0.025f * size;
  const float MARKER_HEIGHT = 0.12f * size;

  const PhMatrix4f world = projector.node()->worldMatrix();
  const float fovRadians =
      projector.fieldOfView() * (std::numbers::pi_v<float> / 180.0f);
  const float halfHeight = std::tan(fovRadians * 0.5f) * DISPLAY_DEPTH;
  const float halfWidth =
      halfHeight * projector.aspectRatio() / projector.pixelAspect();
  const PhVector2f lensShift = projector.lensShift();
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
  float fadeStartAngle = 75.0f;
  float fadeEndAngle = 87.0f;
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
  if (_impl->projection.type() == PhProjection3d::Type::Perspective &&
      _impl->projection.fieldOfView() == fieldOfView &&
      _impl->projection.nearPlane() == nearPlane &&
      _impl->projection.farPlane() == farPlane)
    return;
  _impl->projection.setPerspective(
      fieldOfView, aspectRatioOf(_impl->resolution), nearPlane, farPlane);
  notifyPropertyChanged("projection");
}

void PhProjectorComponent3d::setOrthographic(float left, float right,
                                             float bottom, float top,
                                             float nearPlane, float farPlane) {
  if (_impl->projection.type() == PhProjection3d::Type::Orthographic &&
      _impl->projection.orthographicLeft() == left &&
      _impl->projection.orthographicRight() == right &&
      _impl->projection.orthographicBottom() == bottom &&
      _impl->projection.orthographicTop() == top &&
      _impl->projection.nearPlane() == nearPlane &&
      _impl->projection.farPlane() == farPlane)
    return;
  _impl->projection.setOrthographic(left, right, bottom, top, nearPlane,
                                    farPlane);
  notifyPropertyChanged("projection");
}

void PhProjectorComponent3d::setProjectionType(ProjectionType type) {
  if (_impl->projection.type() == toProjectionType(type))
    return;
  _impl->projection.setType(toProjectionType(type));
  notifyPropertyChanged("projectionType");
}

PhProjectorComponent3d::ProjectionType
PhProjectorComponent3d::projectionType() const {
  return toProjectorProjectionType(_impl->projection.type());
}

PhMatrix4f PhProjectorComponent3d::projectionMatrix() const {
  return _impl->effective().matrix();
}

PhMatrix4f PhProjectorComponent3d::viewMatrix() const {
  if (!node())
    return PhMatrix4f::Identity();
  return PhProjection3d::getGpuViewMatrix(eyeMatrix());
}

PhMatrix4f PhProjectorComponent3d::eyeMatrix() const {
  if (!node())
    return PhMatrix4f::Identity();
  PhMatrix4f eye = node()->worldMatrix();
  const float offset = _impl->optics.state().nodalOffset;
  if (offset != 0.0f && _impl->optics.hasLens())
    for (int row = 0; row < 3; ++row)
      eye(row, 3) += eye(row, 2) * offset;
  return eye;
}

PhRef<PhLensResource> PhProjectorComponent3d::lens() const {
  return _impl->optics.lens();
}

void PhProjectorComponent3d::setLens(PhRef<PhLensResource> lens) {
  _impl->optics.setLens(std::move(lens));
  notifyPropertyChanged("lens");
}

float PhProjectorComponent3d::zoom() const { return _impl->optics.zoom(); }

void PhProjectorComponent3d::setZoom(float zoom) {
  if (_impl->optics.zoom() == zoom)
    return;
  _impl->optics.setZoom(zoom);
  notifyPropertyChanged("zoom");
}

float PhProjectorComponent3d::focus() const { return _impl->optics.focus(); }

void PhProjectorComponent3d::setFocus(float focus) {
  if (_impl->optics.focus() == focus)
    return;
  _impl->optics.setFocus(focus);
  notifyPropertyChanged("focus");
}

float PhProjectorComponent3d::typedFieldOfView() const {
  return _impl->projection.fieldOfView();
}

PhVector2f PhProjectorComponent3d::typedLensShift() const {
  return _impl->projection.lensShift();
}

float PhProjectorComponent3d::typedPixelAspect() const {
  return _impl->projection.pixelAspect();
}

bool PhProjectorComponent3d::isWithoutLens() const {
  return !_impl->optics.lens().get();
}

PhMatrix4f PhProjectorComponent3d::viewProjectionMatrix() const {
  return projectionMatrix() * viewMatrix();
}

void PhProjectorComponent3d::setFieldOfView(float fieldOfView) {
  if (_impl->projection.fieldOfView() == fieldOfView)
    return;
  _impl->projection.setFieldOfView(fieldOfView);
  notifyPropertyChanged("fieldOfView");
}

float PhProjectorComponent3d::fieldOfView() const {
  return _impl->effective().fieldOfView();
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

PhVector2i PhProjectorComponent3d::resolution() const {
  return _impl->resolution;
}

float PhProjectorComponent3d::aspectRatio() const {
  return _impl->effective().aspectRatio();
}

void PhProjectorComponent3d::setNearPlane(float nearPlane) {
  if (_impl->projection.nearPlane() == nearPlane)
    return;
  _impl->projection.setNearPlane(nearPlane);
  notifyPropertyChanged("nearPlane");
}

float PhProjectorComponent3d::nearPlane() const {
  return _impl->projection.nearPlane();
}

void PhProjectorComponent3d::setFarPlane(float farPlane) {
  if (_impl->projection.farPlane() == farPlane)
    return;
  _impl->projection.setFarPlane(farPlane);
  notifyPropertyChanged("farPlane");
}

float PhProjectorComponent3d::farPlane() const {
  return _impl->projection.farPlane();
}

void PhProjectorComponent3d::setLensShift(const PhVector2f &shift) {
  if (_impl->projection.lensShift() == shift)
    return;
  _impl->projection.setLensShift(shift);
  notifyPropertyChanged("lensShift");
}

PhVector2f PhProjectorComponent3d::lensShift() const {
  return _impl->effective().lensShift();
}

void PhProjectorComponent3d::setPixelAspect(float pixelAspect) {
  if (!(pixelAspect > 0.0f) || _impl->projection.pixelAspect() == pixelAspect)
    return;
  _impl->projection.setPixelAspect(pixelAspect);
  notifyPropertyChanged("pixelAspect");
}

float PhProjectorComponent3d::pixelAspect() const {
  return _impl->effective().pixelAspect();
}

void PhProjectorComponent3d::setIntrinsics(
    const PhCameraIntrinsics &intrinsics) {
  if (!intrinsics.isValid())
    return;
  _impl->resolution = PhVector2i(intrinsics.width, intrinsics.height);
  _impl->projection.setIntrinsics(intrinsics, _impl->projection.nearPlane(),
                                  _impl->projection.farPlane());
  _impl->distortion = intrinsics.distortion;
  _impl->coefficients = intrinsics.coeffs;
  for (const char *property :
       {"projectionType", "resolution", "fieldOfView", "lensShift",
        "pixelAspect", "aspectRatio", "distortion", "distortionCoefficients"})
    notifyPropertyChanged(property);
}

PhCameraIntrinsics PhProjectorComponent3d::intrinsics() const {
  if (_impl->projection.type() == PhProjection3d::Type::Perspective &&
      _impl->optics.hasLens())
    return _impl->optics.state().intrinsics.filling(_impl->resolution.x(),
                                                    _impl->resolution.y());
  PhCameraIntrinsics k = _impl->effective().getIntrinsics(
      _impl->resolution.x(), _impl->resolution.y());
  k.distortion = _impl->distortion;
  k.coeffs = _impl->coefficients;
  return k;
}

PhLensDistortion PhProjectorComponent3d::distortion() const {
  return _impl->distortion;
}

void PhProjectorComponent3d::setDistortion(PhLensDistortion model) {
  if (_impl->distortion == model)
    return;
  _impl->distortion = model;
  notifyPropertyChanged("distortion");
}

std::vector<float> PhProjectorComponent3d::distortionCoefficients() const {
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

bool PhProjectorComponent3d::drawDistortion() const {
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
  const PhMatrix4f straight = viewProjectionMatrix();
  if (!_impl->drawDistortion ||
      _impl->projection.type() != PhProjection3d::Type::Perspective)
    return straight;
  PhMatrix4f overscan;
  out = phProjectorLensBend(intrinsics(), overscan);
  return overscan * straight;
}

void PhProjectorComponent3d::setTexture(PhRef<PhTextureResource> texture) {
  if (_impl->texture.shared() == texture.shared())
    return;
  _impl->texture = texture.shared();
  notifyPropertyChanged("texture");
}

PhRef<PhTextureResource> PhProjectorComponent3d::texture() const {
  return _impl->texture.shared();
}

void PhProjectorComponent3d::setColor(const PhColor &color) {
  if (_impl->color == color)
    return;
  _impl->color = color;
  notifyPropertyChanged("color");
}

PhColor PhProjectorComponent3d::color() const { return _impl->color; }

void PhProjectorComponent3d::setIntensity(float intensity) {
  if (_impl->intensity == intensity)
    return;
  _impl->intensity = intensity;
  notifyPropertyChanged("intensity");
}

float PhProjectorComponent3d::intensity() const { return _impl->intensity; }

void PhProjectorComponent3d::setOpacity(float opacity) {
  if (_impl->opacity == opacity)
    return;
  _impl->opacity = opacity;
  notifyPropertyChanged("opacity");
}

float PhProjectorComponent3d::opacity() const { return _impl->opacity; }

void PhProjectorComponent3d::setFadeStartAngle(float degrees) {
  if (_impl->fadeStartAngle == degrees)
    return;
  _impl->fadeStartAngle = degrees;
  notifyPropertyChanged("fadeStartAngle");
}

float PhProjectorComponent3d::fadeStartAngle() const {
  return _impl->fadeStartAngle;
}

void PhProjectorComponent3d::setFadeEndAngle(float degrees) {
  if (_impl->fadeEndAngle == degrees)
    return;
  _impl->fadeEndAngle = degrees;
  notifyPropertyChanged("fadeEndAngle");
}

float PhProjectorComponent3d::fadeEndAngle() const {
  return _impl->fadeEndAngle;
}

void PhProjectorComponent3d::setOcclusionBias(float bias) {
  if (_impl->occlusionBias == bias)
    return;
  _impl->occlusionBias = bias;
  notifyPropertyChanged("occlusionBias");
}

float PhProjectorComponent3d::occlusionBias() const {
  return _impl->occlusionBias;
}

void PhProjectorComponent3d::setShadingMode(ShadingMode mode) {
  if (_impl->shadingMode == mode)
    return;
  _impl->shadingMode = mode;
  notifyPropertyChanged("shadingMode");
}

PhProjectorComponent3d::ShadingMode
PhProjectorComponent3d::shadingMode() const {
  return _impl->shadingMode;
}

void PhProjectorComponent3d::setBlendMode(BlendMode mode) {
  if (_impl->blendMode == mode)
    return;
  _impl->blendMode = mode;
  notifyPropertyChanged("blendMode");
}

PhProjectorComponent3d::BlendMode PhProjectorComponent3d::blendMode() const {
  return _impl->blendMode;
}

bool PhProjectorComponent3d::getDepthMapMatrix(const PhAABB &, uint32_t,
                                               PhMatrix4f &out) const {
  if (!node())
    return false;
  // What it lights is what it sees: the same frustum, the wider one if its
  // lens bends.
  out = getLightMatrix();
  return true;
}

PhGpuTexture *PhProjectorComponent3d::cookieTexture() const {
  auto *texture = _impl->texture.get();
  if (!texture || !texture->isGpuReady())
    return nullptr;
  return texture->gpuTexture();
}

bool PhProjectorComponent3d::getLightData(PhLightRenderData &out) const {
  if (_impl->shadingMode != ShadingMode::Light || !node())
    return false;

  const PhMatrix4f world = node()->worldMatrix();
  out.kind = PhLightKind::Projector;
  out.position = {world(0, 3), world(1, 3), world(2, 3)};
  out.direction =
      PhVector3f(world(0, 2), world(1, 2), world(2, 2)).normalized();
  out.color = _impl->color;
  out.intensity = _impl->intensity;
  // A projector has no range of its own; its far plane is where it stops being
  // aimed at anything, which is the same statement.
  out.range = farPlane();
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
  if (!node() || !texture)
    return false;

  if (!texture->isGpuReady() || !texture->gpuTexture() ||
      !texture->gpuSampler())
    return false;

  const PhMatrix4f world = node()->worldMatrix();
  out.viewProjection = getLightMatrix(&out.lensBend);
  out.position = {world(0, 3), world(1, 3), world(2, 3)};
  out.color = _impl->color;
  out.intensity = _impl->intensity;
  out.opacity = _impl->opacity;
  // The shader ramps on how squarely the beam meets the surface (a cosine):
  // from none at the end angle to all of it at the start angle.
  out.angleFadeStart = std::cos(deg2rad(_impl->fadeEndAngle));
  out.angleFadeEnd = std::cos(deg2rad(_impl->fadeStartAngle));
  out.occlusionBias = _impl->occlusionBias;
  out.blendMode = static_cast<int>(_impl->blendMode);
  out.texture = texture->gpuTexture();
  out.sampler = texture->gpuSampler();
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
  if (!node())
    return false;
  const PhMatrix4f world = node()->worldMatrix();
  return context.containsPoint(
      PhVector3f(world(0, 3), world(1, 3), world(2, 3)));
}

void PhProjectorComponent3d::onUpdate(double deltaTime) {
  (void)deltaTime;
  if (_impl->texture)
    _impl->texture->update();
}

void PhProjectorComponent3d::aimEye(PhNode3d &rig,
                                    PhCameraComponent3d &eye) const {
  rig.transform() = PhTransformf(eyeMatrix());
  eye.setResolution(resolution());
  eye.setPerspective(fieldOfView(), nearPlane(), farPlane());
  eye.setLensShift(lensShift());
  eye.setPixelAspect(pixelAspect());
  // A projector is a camera run backwards: to land straight through a lens,
  // it is sent what a camera with that lens would see.
  const PhCameraIntrinsics lens = intrinsics();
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
      .begin_enum<PhProjectorComponent3d::BlendMode>("ProjectorBlendMode")
      .value("Normal", PhProjectorComponent3d::BlendMode::Normal)
      .value("Additive", PhProjectorComponent3d::BlendMode::Additive)
      .value("Multiply", PhProjectorComponent3d::BlendMode::Multiply)
      .end_enum()
      .property(
          "blendMode",
          [](const PhProjectorComponent3d &p) {
            return static_cast<int>(p.blendMode());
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
            return static_cast<int>(p.shadingMode());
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
      .property("projectionType", &PhProjectorComponent3d::projectionType,
                &PhProjectorComponent3d::setProjectionType)
      .property("lens", &PhProjectorComponent3d::lens,
                &PhProjectorComponent3d::setLens)
      .meta(PhMeta::NoClaim, true)
      .meta(PhMeta::Description,
            "A measured lens to throw through at the zoom and focus below.")
      .property("zoom", &PhProjectorComponent3d::zoom,
                &PhProjectorComponent3d::setZoom)
      .meta(PhMeta::Step, 0.01f)
      .meta(PhMeta::Min, 0.0f)
      .meta(PhMeta::Max, 1.0f)
      .meta(PhMeta::Widget, "slider")
      .meta(PhMeta::EditorVisibleWhen, "hasLens")
      .property("focus", &PhProjectorComponent3d::focus,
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
      .property("fieldOfView", &PhProjectorComponent3d::typedFieldOfView,
                &PhProjectorComponent3d::setFieldOfView)
      .meta(PhMeta::Unit, "deg")
      .meta(PhMeta::Step, 1.0f)
      .meta(PhMeta::Min, 1.0f)
      .meta(PhMeta::Max, 179.0f)
      .meta(PhMeta::Widget, "slider")
      .meta(PhMeta::EditorVisibleWhen, "withoutLens")
      .property("resolution", &PhProjectorComponent3d::resolution,
                &PhProjectorComponent3d::setResolution)
      .meta(PhMeta::Min, 1)
      .readonly_property(
          "aspectRatio",
          [](const PhProjectorComponent3d &p) { return p.aspectRatio(); })
      .property("nearPlane", &PhProjectorComponent3d::nearPlane,
                &PhProjectorComponent3d::setNearPlane)
      .meta(PhMeta::Step, 0.1f)
      .meta(PhMeta::Min, 0.001f)
      .property("farPlane", &PhProjectorComponent3d::farPlane,
                &PhProjectorComponent3d::setFarPlane)
      .meta(PhMeta::Step, 0.1f)
      .meta(PhMeta::Min, 0.1f)
      .property("lensShift", &PhProjectorComponent3d::typedLensShift,
                &PhProjectorComponent3d::setLensShift)
      .meta(PhMeta::Step, 0.01f)
      .meta(PhMeta::EditorVisibleWhen, "withoutLens")
      .property("pixelAspect", &PhProjectorComponent3d::typedPixelAspect,
                &PhProjectorComponent3d::setPixelAspect)
      .meta(PhMeta::Step, 0.01f)
      .meta(PhMeta::Min, 0.01f)
      .meta(PhMeta::EditorVisibleWhen, "withoutLens")
      .meta(PhMeta::Description, "fx / fy: how much wider a pixel is than it "
                                 "is tall. One but for anamorphic lenses and "
                                 "what a calibration measures.")
      .property("distortion", &PhProjectorComponent3d::distortion,
                &PhProjectorComponent3d::setDistortion)
      .meta(PhMeta::EditorVisibleWhen, "withoutLens")
      .property("distortionCoefficients",
                &PhProjectorComponent3d::distortionCoefficients,
                &PhProjectorComponent3d::setDistortionCoefficients)
      .meta(PhMeta::EditorVisibleWhen, "withoutLens")
      .property("drawDistortion", &PhProjectorComponent3d::drawDistortion,
                &PhProjectorComponent3d::setDrawDistortion)
      .meta(PhMeta::Description,
            "Whether the lens's bending is drawn: where its light lands, and "
            "the picture rendered for it, which is bent so that what lands is "
            "straight. Costs a pass for the picture.")
      .property("intrinsics", &PhProjectorComponent3d::intrinsics,
                &PhProjectorComponent3d::setIntrinsics)
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::EditorVisible, false)
      .property("texture", &PhProjectorComponent3d::texture,
                &PhProjectorComponent3d::setTexture)
      .property("color", &PhProjectorComponent3d::color,
                &PhProjectorComponent3d::setColor)
      .property("intensity", &PhProjectorComponent3d::intensity,
                &PhProjectorComponent3d::setIntensity)
      .meta(PhMeta::Step, 0.1f)
      .meta(PhMeta::Min, 0.0f)
      .property("opacity", &PhProjectorComponent3d::opacity,
                &PhProjectorComponent3d::setOpacity)
      .meta(PhMeta::Step, 0.01f)
      .meta(PhMeta::Min, 0.0f)
      .meta(PhMeta::Max, 1.0f)
      .property("fadeStartAngle", &PhProjectorComponent3d::fadeStartAngle,
                &PhProjectorComponent3d::setFadeStartAngle)
      .meta(PhMeta::Unit, "deg")
      .meta(PhMeta::Min, 0.0f)
      .meta(PhMeta::Max, 180.0f)
      .meta(PhMeta::Description,
            "How far a surface can turn from the beam before it starts to "
            "lose the light, in degrees (0 facing it, 90 grazing).")
      .property("fadeEndAngle", &PhProjectorComponent3d::fadeEndAngle,
                &PhProjectorComponent3d::setFadeEndAngle)
      .meta(PhMeta::Unit, "deg")
      .meta(PhMeta::Min, 0.0f)
      .meta(PhMeta::Max, 180.0f)
      .meta(PhMeta::Description,
            "Where a surface turned away from the beam has no light left, in "
            "degrees.")
      .property("occlusionBias", &PhProjectorComponent3d::occlusionBias,
                &PhProjectorComponent3d::setOcclusionBias)
      .meta(PhMeta::Step, 0.0001f)
      .meta(PhMeta::Min, 0.0f)
      .meta(PhMeta::Step, 128)
      .meta(PhMeta::Min, 64)
      .meta(PhMeta::Max, 4096);
}
