#include "PhCameraComponent3d.hpp"
#include "PhCameraPairCalibratorResource.hpp"
#include "PhComponent3d.hpp"
#include "PhHandEyeCalibratorResource.hpp"
#include "PhLensCalibratorResource.hpp"
#include "PhLensResource.hpp"
#include "PhLensedOptics.hpp"
#include "PhMultiCameraCalibratorResource.hpp"
#include "PhNode3d.hpp"
#include "PhPointAlignResource.hpp"
#include "PhPrimitiveBatch.hpp"
#include "PhProjection3d.hpp"
#include "PhReflection.hpp"
#include "PhRenderTextureResource.hpp"
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <numbers>

namespace {

constexpr float CAMERA_GIZMO_WIDTH_PX = 2.0f;
constexpr float CAMERA_PICK_RADIUS_PX = 8.0f;
const PhColor CAMERA_COLOR{1.0f, 1.0f, 1.0f, 1.0f};
const PhColor CAMERA_SELECTED_COLOR{1.0f, 0.6f, 0.1f, 1.0f};

PhProjection3d::Type
toProjectionType(PhCameraComponent3d::ProjectionType type) {
  return type == PhCameraComponent3d::ProjectionType::Orthographic
             ? PhProjection3d::Type::Orthographic
             : PhProjection3d::Type::Perspective;
}

PhCameraComponent3d::ProjectionType
toCameraProjectionType(PhProjection3d::Type type) {
  return type == PhProjection3d::Type::Orthographic
             ? PhCameraComponent3d::ProjectionType::Orthographic
             : PhCameraComponent3d::ProjectionType::Perspective;
}

// Wireframe shape of the camera frustum plus a triangular "up" marker, used by
// both the editor gizmo and the viewport pick. Built in world space.
struct CameraVisualization {
  PhVector3f origin;
  std::array<PhVector3f, 4> corners;
  std::array<PhVector3f, 3> marker;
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

// Fixed real-world size of the camera gizmo (15 cm). A real-size marker is
// always 1:1, so it never balloons on zoom-in and does not change with the view
// camera's position.
constexpr float GIZMO_SIZE = 0.15f;

bool buildCameraVisualization(const PhCameraComponent3d &camera, float size,
                              CameraVisualization &visualization) {
  if (!camera.getNode())
    return false;

  const float DISPLAY_DEPTH = size;
  const float MARKER_HALF_WIDTH = 0.25f * size;
  const float MARKER_BASE_OFFSET = 0.025f * size;
  const float MARKER_HEIGHT = 0.3f * size;

  const PhMatrix4f world = camera.getEyeMatrix();
  const float fovRadians =
      camera.getFieldOfView() * (std::numbers::pi_v<float> / 180.0f);
  const float halfHeight = std::tan(fovRadians * 0.5f) * DISPLAY_DEPTH;
  const float halfWidth =
      halfHeight * camera.getAspectRatio() / camera.getPixelAspect();

  // Lens shift moves the frustum centre off-axis by a fraction of the frame
  // half-extent, matching the off-axis projection matrix.
  const PhVector2f lensShift = camera.getLensShift();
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
  visualization.marker = {
      topCenter + right * MARKER_HALF_WIDTH + up * MARKER_BASE_OFFSET,
      topCenter + up * MARKER_HEIGHT,
      topCenter - right * MARKER_HALF_WIDTH + up * MARKER_BASE_OFFSET,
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

float cameraVisualizationHitDistance(const CameraVisualization &visualization,
                                     const PhVector2f &cursor,
                                     const PhMatrix4f &viewProjection,
                                     float viewportWidth, float viewportHeight,
                                     const PhVector3f &rayOrigin,
                                     const PhVector3f &rayDirection) {
  float bestT = -1.0f;
  const float radiusSquared = CAMERA_PICK_RADIUS_PX * CAMERA_PICK_RADIUS_PX;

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

  PhVector2f markerScreen[3];
  bool markerVisible = true;
  for (size_t i = 0; i < visualization.marker.size(); ++i)
    markerVisible &=
        projectToScreen(visualization.marker[i], viewProjection, viewportWidth,
                        viewportHeight, markerScreen[i]);

  if (markerVisible) {
    const PhVector2f v0 = markerScreen[1] - markerScreen[0];
    const PhVector2f v1 = markerScreen[2] - markerScreen[0];
    const PhVector2f v2 = cursor - markerScreen[0];
    const float denominator = v0.x() * v1.y() - v1.x() * v0.y();
    if (std::abs(denominator) > 1e-6f) {
      const float u = (v2.x() * v1.y() - v1.x() * v2.y()) / denominator;
      const float v = (v0.x() * v2.y() - v2.x() * v0.y()) / denominator;
      if (u >= 0.0f && v >= 0.0f && u + v <= 1.0f) {
        const PhVector3f worldPoint =
            visualization.marker[0] +
            (visualization.marker[1] - visualization.marker[0]) * u +
            (visualization.marker[2] - visualization.marker[0]) * v;
        const float t = (worldPoint - rayOrigin).dot(rayDirection);
        if (t > 0.0f && (bestT < 0.0f || t < bestT))
          bestT = t;
      }
    }
  }

  return bestT;
}

float aspectRatioOf(const PhVector2i &resolution) {
  return static_cast<float>(resolution.x()) /
         static_cast<float>(resolution.y());
}

} // namespace

struct PhCameraComponent3d::Impl {
  PhRef<PhHandEyeCalibratorResource> handEye;
  PhRef<PhCameraPairCalibratorResource> cameraPair;
  PhRef<PhMultiCameraCalibratorResource> multiCamera;
  PhRef<PhPointAlignResource> pointAlign;
  PhProjection3d projection; // as typed
  PhVector2i resolution = PhVector2i(1920, 1080);
  PhLensedOptics optics;
  PhLensDistortion distortion = PhLensDistortion::None;
  std::array<float, 8> coefficients{};
  bool drawDistortion = true;

  // What is in effect: the typed one, or what the lens makes of it.
  const PhProjection3d &effective() const {
    return optics.projection(projection, resolution);
  }

  // Viewport (normalized 0-1)
  PhVector4f viewport = PhVector4f(0.0f, 0.0f, 1.0f, 1.0f);

  // Culling
  bool cullingEnabled = true;
  // Read by the scene's render thread while the editor may set it.
  std::atomic<AntiAliasing> antiAliasing{AntiAliasing::FXAA};

  // Render target (null = main viewport)
  PhRef<PhRenderTextureResource> targetTexture;
  PhRef<PhLensCalibratorResource> calibrator;
};

PhCameraComponent3d::PhCameraComponent3d() : _impl(std::make_unique<Impl>()) {
  _impl->projection.setAspectRatio(aspectRatioOf(_impl->resolution));
}

PhCameraComponent3d::~PhCameraComponent3d() = default;

void PhCameraComponent3d::setPerspective(float fov, float nearPlane,
                                         float farPlane) {
  if (_impl->projection.getType() == PhProjection3d::Type::Perspective &&
      _impl->projection.getFieldOfView() == fov &&
      _impl->projection.getNearPlane() == nearPlane &&
      _impl->projection.getFarPlane() == farPlane) {
    return;
  }
  _impl->projection.setPerspective(fov, aspectRatioOf(_impl->resolution),
                                   nearPlane, farPlane);
  notifyPropertyChanged("projection");
}

void PhCameraComponent3d::setOrthographic(float left, float right, float bottom,
                                          float top, float nearPlane,
                                          float farPlane) {
  if (_impl->projection.getType() == PhProjection3d::Type::Orthographic &&
      _impl->projection.getOrthographicLeft() == left &&
      _impl->projection.getOrthographicRight() == right &&
      _impl->projection.getOrthographicBottom() == bottom &&
      _impl->projection.getOrthographicTop() == top &&
      _impl->projection.getNearPlane() == nearPlane &&
      _impl->projection.getFarPlane() == farPlane) {
    return;
  }
  _impl->projection.setOrthographic(left, right, bottom, top, nearPlane,
                                    farPlane);
  notifyPropertyChanged("projection");
}

PhCameraComponent3d::ProjectionType
PhCameraComponent3d::getProjectionType() const {
  return toCameraProjectionType(_impl->projection.getType());
}

void PhCameraComponent3d::setProjectionType(ProjectionType type) {
  if (_impl->projection.getType() == toProjectionType(type)) {
    return;
  }
  _impl->projection.setType(toProjectionType(type));
  notifyPropertyChanged("projectionType");
}

PhMatrix4f PhCameraComponent3d::getProjectionMatrix() const {
  return _impl->effective().getMatrix();
}

PhMatrix4f PhCameraComponent3d::getViewMatrix() const {
  if (!getNode()) {
    return PhMatrix4f::Identity();
  }

  return PhProjection3d::getGpuViewMatrix(getEyeMatrix());
}

PhRef<PhPointAlignResource> PhCameraComponent3d::getPointAlign() const {
  return _impl->pointAlign;
}

void PhCameraComponent3d::setPointAlign(PhRef<PhPointAlignResource> align) {
  _impl->pointAlign = std::move(align);
  notifyPropertyChanged("pointAlign");
}

PhMatrix4f PhCameraComponent3d::getEyeMatrix() const {
  if (!getNode())
    return PhMatrix4f::Identity();
  PhMatrix4f eye = getNode()->getWorldMatrix();
  const float offset = _impl->optics.state().nodalOffset;
  if (offset != 0.0f && _impl->optics.hasLens())
    for (int row = 0; row < 3; ++row)
      eye(row, 3) += eye(row, 2) * offset;
  return eye;
}

PhMatrix4f PhCameraComponent3d::getViewProjectionMatrix() const {
  return getProjectionMatrix() * getViewMatrix();
}

PhMatrix4f
PhCameraComponent3d::getViewProjectionMatrix(float aspectRatio) const {
  // Cropped in clip space, after the projection: whatever the projection is --
  // perspective or orthographic, shifted or not -- the middle of its frame
  // stays the middle, and the picture is only ever a part of what it frames.
  const float own = getAspectRatio();
  PhMatrix4f crop = PhMatrix4f::Identity();
  if (aspectRatio > own)
    crop(1, 1) = aspectRatio / own; // wider: the frame's top and bottom go
  else if (aspectRatio > 0.0f && aspectRatio < own)
    crop(0, 0) = own / aspectRatio; // taller: its sides go
  return crop * getViewProjectionMatrix();
}

void PhCameraComponent3d::setFieldOfView(float fov) {
  if (_impl->projection.getFieldOfView() == fov) {
    return;
  }
  _impl->projection.setFieldOfView(fov);
  notifyPropertyChanged("fieldOfView");
}

float PhCameraComponent3d::getFieldOfView() const {
  return _impl->effective().getFieldOfView();
}

float PhCameraComponent3d::getTypedFieldOfView() const {
  return _impl->projection.getFieldOfView();
}

void PhCameraComponent3d::setResolution(const PhVector2i &resolution) {
  const PhVector2i clamped(std::max(resolution.x(), 1),
                           std::max(resolution.y(), 1));
  if (_impl->resolution == clamped) {
    return;
  }
  _impl->resolution = clamped;
  _impl->projection.setAspectRatio(aspectRatioOf(clamped));
  notifyPropertyChanged("resolution");
  notifyPropertyChanged("aspectRatio");
}

PhVector2i PhCameraComponent3d::getResolution() const {
  return _impl->resolution;
}

float PhCameraComponent3d::getAspectRatio() const {
  return _impl->effective().getAspectRatio();
}

void PhCameraComponent3d::setNearPlane(float nearPlane) {
  if (_impl->projection.getNearPlane() == nearPlane) {
    return;
  }
  _impl->projection.setNearPlane(nearPlane);
  notifyPropertyChanged("nearPlane");
}

float PhCameraComponent3d::getNearPlane() const {
  return _impl->projection.getNearPlane();
}

void PhCameraComponent3d::setFarPlane(float farPlane) {
  if (_impl->projection.getFarPlane() == farPlane) {
    return;
  }
  _impl->projection.setFarPlane(farPlane);
  notifyPropertyChanged("farPlane");
}

float PhCameraComponent3d::getFarPlane() const {
  return _impl->projection.getFarPlane();
}

void PhCameraComponent3d::setLensShift(const PhVector2f &shift) {
  if (_impl->projection.getLensShift() == shift) {
    return;
  }
  _impl->projection.setLensShift(shift);
  notifyPropertyChanged("lensShift");
}

PhVector2f PhCameraComponent3d::getLensShift() const {
  return _impl->effective().getLensShift();
}

PhVector2f PhCameraComponent3d::getTypedLensShift() const {
  return _impl->projection.getLensShift();
}

void PhCameraComponent3d::setPixelAspect(float pixelAspect) {
  if (!(pixelAspect > 0.0f) ||
      _impl->projection.getPixelAspect() == pixelAspect)
    return;
  _impl->projection.setPixelAspect(pixelAspect);
  notifyPropertyChanged("pixelAspect");
}

float PhCameraComponent3d::getPixelAspect() const {
  return _impl->effective().getPixelAspect();
}

float PhCameraComponent3d::getTypedPixelAspect() const {
  return _impl->projection.getPixelAspect();
}

void PhCameraComponent3d::setIntrinsics(const PhCameraIntrinsics &intrinsics) {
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

PhCameraIntrinsics PhCameraComponent3d::getIntrinsics() const {
  if (_impl->projection.getType() == PhProjection3d::Type::Perspective &&
      _impl->optics.hasLens())
    return _impl->optics.state().intrinsics.filling(_impl->resolution.x(),
                                                    _impl->resolution.y());
  PhCameraIntrinsics k = _impl->projection.getIntrinsics(_impl->resolution.x(),
                                                         _impl->resolution.y());
  k.distortion = _impl->distortion;
  k.coeffs = _impl->coefficients;
  return k;
}

PhRef<PhLensResource> PhCameraComponent3d::getLens() const {
  return _impl->optics.getLens();
}

void PhCameraComponent3d::setLens(PhRef<PhLensResource> lens) {
  _impl->optics.setLens(std::move(lens));
  notifyPropertyChanged("lens");
}

float PhCameraComponent3d::getZoom() const { return _impl->optics.getZoom(); }

void PhCameraComponent3d::setZoom(float zoom) {
  if (_impl->optics.getZoom() == zoom)
    return;
  _impl->optics.setZoom(zoom);
  notifyPropertyChanged("zoom");
}

float PhCameraComponent3d::getFocus() const { return _impl->optics.getFocus(); }

float PhCameraComponent3d::getZoomInEffect() const {
  return _impl->optics.zoomInEffect();
}
float PhCameraComponent3d::getFocusInEffect() const {
  return _impl->optics.focusInEffect();
}
float PhCameraComponent3d::getIrisInEffect() const {
  return _impl->optics.irisInEffect();
}

void PhCameraComponent3d::setFocus(float focus) {
  if (_impl->optics.getFocus() == focus)
    return;
  _impl->optics.setFocus(focus);
  notifyPropertyChanged("focus");
}

float PhCameraComponent3d::getIris() const { return _impl->optics.getIris(); }

void PhCameraComponent3d::setIris(float iris) {
  if (_impl->optics.getIris() == iris)
    return;
  _impl->optics.setIris(iris);
  notifyPropertyChanged("iris");
}

void PhCameraComponent3d::setLiveRings(float zoom, float focus,
                                       const std::optional<float> &iris) {
  _impl->optics.setLiveRings(zoom, focus, iris);
}

void PhCameraComponent3d::clearLiveRings() { _impl->optics.clearLiveRings(); }

float PhCameraComponent3d::getFocusDistance() const {
  return _impl->optics.state().focusDistance;
}

float PhCameraComponent3d::getAperture() const {
  return _impl->optics.state().aperture;
}

PhLensDistortion PhCameraComponent3d::getDistortion() const {
  return _impl->distortion;
}

void PhCameraComponent3d::setDistortion(PhLensDistortion model) {
  if (_impl->distortion == model)
    return;
  _impl->distortion = model;
  notifyPropertyChanged("distortion");
}

std::vector<float> PhCameraComponent3d::getDistortionCoefficients() const {
  return {_impl->coefficients.begin(), _impl->coefficients.end()};
}

void PhCameraComponent3d::setDistortionCoefficients(
    const std::vector<float> &coefficients) {
  _impl->coefficients.fill(0.0f);
  std::copy_n(coefficients.begin(),
              std::min(coefficients.size(), _impl->coefficients.size()),
              _impl->coefficients.begin());
  notifyPropertyChanged("distortionCoefficients");
}

bool PhCameraComponent3d::getDrawDistortion() const {
  return _impl->drawDistortion;
}

void PhCameraComponent3d::setDrawDistortion(bool draw) {
  if (_impl->drawDistortion == draw)
    return;
  _impl->drawDistortion = draw;
  notifyPropertyChanged("drawDistortion");
}

bool PhCameraComponent3d::bendsPicture() const {
  return _impl->drawDistortion && getIntrinsics().hasDistortion();
}

bool PhCameraComponent3d::isWithoutLens() const {
  return !_impl->optics.getLens().get();
}

PhRef<PhLensCalibratorResource> PhCameraComponent3d::getCalibrator() const {
  return _impl->calibrator;
}

void PhCameraComponent3d::setCalibrator(
    PhRef<PhLensCalibratorResource> calibrator) {
  _impl->calibrator = std::move(calibrator);
  notifyPropertyChanged("calibrator");
}

void PhCameraComponent3d::setViewport(float x, float y, float width,
                                      float height) {
  PhVector4f viewport(x, y, width, height);
  if (_impl->viewport == viewport) {
    return;
  }
  _impl->viewport = viewport;
  notifyPropertyChanged("viewport");
}

PhVector4f PhCameraComponent3d::getViewport() const { return _impl->viewport; }

void PhCameraComponent3d::setCullingEnabled(bool enabled) {
  if (_impl->cullingEnabled == enabled) {
    return;
  }
  _impl->cullingEnabled = enabled;
  notifyPropertyChanged("cullingEnabled");
}

bool PhCameraComponent3d::isCullingEnabled() const {
  return _impl->cullingEnabled;
}

void PhCameraComponent3d::setAntiAliasing(AntiAliasing mode) {
  if (_impl->antiAliasing.exchange(mode) == mode)
    return;
  notifyPropertyChanged("antiAliasing");
}

PhCameraComponent3d::AntiAliasing PhCameraComponent3d::getAntiAliasing() const {
  return _impl->antiAliasing.load();
}

bool PhCameraComponent3d::usesFxaa() const {
  return getAntiAliasing() == AntiAliasing::FXAA;
}

PhGpuSampleCount PhCameraComponent3d::getSampleCount() const {
  switch (getAntiAliasing()) {
  case AntiAliasing::MSAA2x:
    return PhGpuSampleCount::Count2;
  case AntiAliasing::MSAA4x:
    return PhGpuSampleCount::Count4;
  case AntiAliasing::MSAA8x:
    return PhGpuSampleCount::Count8;
  default:
    return PhGpuSampleCount::Count1;
  }
}

void PhCameraComponent3d::setTargetTexture(
    PhRef<PhRenderTextureResource> texture) {
  _impl->targetTexture = std::move(texture);
  notifyPropertyChanged("targetTexture");
}

PhRef<PhRenderTextureResource> PhCameraComponent3d::getTargetTexture() const {
  return _impl->targetTexture;
}

void PhCameraComponent3d::renderGizmo(const PhEditorDrawContext &context) {
  CameraVisualization visualization;
  if (!buildCameraVisualization(*this, GIZMO_SIZE, visualization))
    return;

  const PhColor &color =
      context.selected ? CAMERA_SELECTED_COLOR : CAMERA_COLOR;
  context.batch.addFrustum(visualization.origin, visualization.corners.data(),
                           CAMERA_GIZMO_WIDTH_PX, color);

  const uint16_t indices[3] = {0, 1, 2};
  context.batch.addTriangles(visualization.marker.data(),
                             visualization.marker.size(), indices, 3, color);
}

float PhCameraComponent3d::pick(const PhPickContext &context) const {
  CameraVisualization visualization;
  if (!buildCameraVisualization(*this, GIZMO_SIZE, visualization))
    return -1.0f;

  return cameraVisualizationHitDistance(
      visualization, context.cursor, context.viewProjection,
      context.viewportWidth, context.viewportHeight, context.rayOrigin,
      context.rayDirection);
}

// A marquee takes it by where it stands: the node's origin, where its gizmo is
// centred.
bool PhCameraComponent3d::pickRect(const PhRectPickContext &context) const {
  if (!getNode())
    return false;
  const PhMatrix4f world = getNode()->getWorldMatrix();
  return context.containsPoint(
      PhVector3f(world(0, 3), world(1, 3), world(2, 3)));
}

void PhCameraComponent3d::onUpdate(double deltaTime) { (void)deltaTime; }

PhRef<PhCameraPairCalibratorResource>
PhCameraComponent3d::getCameraPair() const {
  return _impl->cameraPair;
}

void PhCameraComponent3d::setCameraPair(
    PhRef<PhCameraPairCalibratorResource> pair) {
  _impl->cameraPair = std::move(pair);
  notifyPropertyChanged("cameraPair");
}

PhRef<PhMultiCameraCalibratorResource>
PhCameraComponent3d::getMultiCamera() const {
  return _impl->multiCamera;
}

void PhCameraComponent3d::setMultiCamera(
    PhRef<PhMultiCameraCalibratorResource> group) {
  _impl->multiCamera = std::move(group);
  notifyPropertyChanged("multiCamera");
}

PhRef<PhHandEyeCalibratorResource> PhCameraComponent3d::getHandEye() const {
  return _impl->handEye;
}

void PhCameraComponent3d::setHandEye(
    PhRef<PhHandEyeCalibratorResource> calibrator) {
  _impl->handEye = std::move(calibrator);
  notifyPropertyChanged("handEye");
}

PH_REGISTRATION {
  PhType<PhCameraComponent3d>("CameraComponent3d")
      .module("Scene3d")
      .constructor<>()
      .base_class<PhComponent3d>()
      .type_meta(PhMeta::NodePreset, "Camera")
      .type_meta(PhMeta::PresetCategory, "Rendering")
      .type_meta(PhMeta::Unique, true)
      .type_meta(PhMeta::ComponentCommands,
                 "ApplyLensCalibrationCommand PlaceCameraFromBoardCommand "
                 "PlaceFromPointsCommand PlaceCameraOnCarrierCommand "
                 "PlaceCameraFromPairCommand PlaceCameraFromGroupCommand")
      .begin_enum<PhCameraComponent3d::ProjectionType>("ProjectionType")
      .value("Perspective", PhCameraComponent3d::ProjectionType::Perspective)
      .value("Orthographic", PhCameraComponent3d::ProjectionType::Orthographic)
      .end_enum()
      .property("projectionType", &PhCameraComponent3d::getProjectionType,
                &PhCameraComponent3d::setProjectionType)
      .property("lens", &PhCameraComponent3d::getLens,
                &PhCameraComponent3d::setLens)
      .meta(PhMeta::NoClaim, true)
      .meta(PhMeta::Description,
            "A measured lens to look through at the zoom and focus below. The "
            "field of view, lens shift and distortion come from it.")
      .property("zoom", &PhCameraComponent3d::getZoom,
                &PhCameraComponent3d::setZoom)
      .meta(PhMeta::Step, 0.01f)
      .meta(PhMeta::Min, 0.0f)
      .meta(PhMeta::Max, 1.0f)
      .meta(PhMeta::Widget, "slider")
      .meta(PhMeta::EditorVisibleWhen, "hasLens")
      .property("focus", &PhCameraComponent3d::getFocus,
                &PhCameraComponent3d::setFocus)
      .meta(PhMeta::Step, 0.01f)
      .meta(PhMeta::Min, 0.0f)
      .meta(PhMeta::Max, 1.0f)
      .meta(PhMeta::Widget, "slider")
      .meta(PhMeta::EditorVisibleWhen, "hasLens")
      .property("iris", &PhCameraComponent3d::getIris,
                &PhCameraComponent3d::setIris)
      .meta(PhMeta::Step, 0.01f)
      .meta(PhMeta::Min, 0.0f)
      .meta(PhMeta::Max, 1.0f)
      .meta(PhMeta::Widget, "slider")
      .meta(PhMeta::EditorVisibleWhen, "hasLens")
      .readonly_property("focusDistance",
                         &PhCameraComponent3d::getFocusDistance)
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::EditorVisibleWhen, "hasLens")
      .readonly_property("aperture", &PhCameraComponent3d::getAperture)
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::EditorVisibleWhen, "hasLens")
      .readonly_property(
          "hasLens",
          [](const PhCameraComponent3d &c) { return !c.isWithoutLens(); })
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::EditorVisible, false)
      .readonly_property("withoutLens", &PhCameraComponent3d::isWithoutLens)
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::EditorVisible, false)
      .property(
          "fieldOfView",
          [](const PhCameraComponent3d &c) { return c.getTypedFieldOfView(); },
          [](PhCameraComponent3d &c, float v) { c.setFieldOfView(v); })
      .meta(PhMeta::Step, 1.0f)
      .meta(PhMeta::Min, 1.0f)
      .meta(PhMeta::Max, 179.0f)
      .meta(PhMeta::Widget, "slider")
      .meta(PhMeta::EditorVisibleWhen, "withoutLens")
      .property("resolution", &PhCameraComponent3d::getResolution,
                &PhCameraComponent3d::setResolution)
      .meta(PhMeta::Min, 1)
      .property(
          "nearPlane",
          [](const PhCameraComponent3d &c) { return c.getNearPlane(); },
          [](PhCameraComponent3d &c, float v) { c.setNearPlane(v); })
      .meta(PhMeta::Step, 0.1f)
      .meta(PhMeta::Min, 0.001f)
      .property(
          "farPlane",
          [](const PhCameraComponent3d &c) { return c.getFarPlane(); },
          [](PhCameraComponent3d &c, float v) { c.setFarPlane(v); })
      .meta(PhMeta::Step, 0.1f)
      .meta(PhMeta::Min, 0.1f)
      .property(
          "lensShift",
          [](const PhCameraComponent3d &c) { return c.getTypedLensShift(); },
          [](PhCameraComponent3d &c, const PhVector2f &v) {
            c.setLensShift(v);
          })
      .meta(PhMeta::Step, 0.01f)
      .meta(PhMeta::EditorVisibleWhen, "withoutLens")
      .property("pixelAspect", &PhCameraComponent3d::getTypedPixelAspect,
                &PhCameraComponent3d::setPixelAspect)
      .meta(PhMeta::Step, 0.01f)
      .meta(PhMeta::Min, 0.01f)
      .meta(PhMeta::EditorVisibleWhen, "withoutLens")
      .meta(PhMeta::Description, "fx / fy: how much wider a pixel is than it "
                                 "is tall. One but for anamorphic lenses and "
                                 "what a calibration measures.")
      .property("distortion", &PhCameraComponent3d::getDistortion,
                &PhCameraComponent3d::setDistortion)
      .meta(PhMeta::EditorVisibleWhen, "withoutLens")
      .property("distortionCoefficients",
                &PhCameraComponent3d::getDistortionCoefficients,
                &PhCameraComponent3d::setDistortionCoefficients)
      .meta(PhMeta::EditorVisibleWhen, "withoutLens")
      .property("drawDistortion", &PhCameraComponent3d::getDrawDistortion,
                &PhCameraComponent3d::setDrawDistortion)
      .meta(
          PhMeta::Description,
          "Whether pictures of this camera bend as the lens does, to lie over "
          "what the real lens saw. Costs a pass.")
      .property("intrinsics", &PhCameraComponent3d::getIntrinsics,
                &PhCameraComponent3d::setIntrinsics)
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::EditorVisible, false)
      .readonly_property(
          "aspectRatio",
          [](const PhCameraComponent3d &c) { return c.getAspectRatio(); })
      .property(
          "cullingEnabled",
          [](const PhCameraComponent3d &c) { return c.isCullingEnabled(); },
          [](PhCameraComponent3d &c, bool v) { c.setCullingEnabled(v); })
      .begin_enum<PhCameraComponent3d::AntiAliasing>("CameraAntiAliasing")
      .value("None", PhCameraComponent3d::AntiAliasing::None)
      .value("FXAA", PhCameraComponent3d::AntiAliasing::FXAA)
      .value("MSAA2x", PhCameraComponent3d::AntiAliasing::MSAA2x)
      .value("MSAA4x", PhCameraComponent3d::AntiAliasing::MSAA4x)
      .value("MSAA8x", PhCameraComponent3d::AntiAliasing::MSAA8x)
      .end_enum()
      .property("antiAliasing", &PhCameraComponent3d::getAntiAliasing,
                &PhCameraComponent3d::setAntiAliasing)
      .meta(PhMeta::Description,
            "How jagged polygon edges are smoothed in what this camera "
            "renders into a texture or a 2D layer. FXAA is cheap but also "
            "smears text and thin lines painted in textures. MSAA smooths "
            "only the edges of the geometry and leaves textures sharp -- the "
            "one for projection mapping -- at the cost of memory: 4x on a "
            "1920x1200 camera takes about 110 MB more.")
      .property("targetTexture", &PhCameraComponent3d::getTargetTexture,
                &PhCameraComponent3d::setTargetTexture)
      .meta(PhMeta::NoClaim, true)
      .property("handEye", &PhCameraComponent3d::getHandEye,
                &PhCameraComponent3d::setHandEye)
      .meta(PhMeta::NoClaim, true)
      .meta(PhMeta::Description,
            "Where the card's Place On Carrier takes its answer. Nothing "
            "follows it by itself.")
      .property("cameraPair", &PhCameraComponent3d::getCameraPair,
                &PhCameraComponent3d::setCameraPair)
      .meta(PhMeta::NoClaim, true)
      .meta(PhMeta::Description,
            "Where the card's Place From Pair takes its answer. Nothing "
            "follows it by itself.")
      .property("multiCamera", &PhCameraComponent3d::getMultiCamera,
                &PhCameraComponent3d::setMultiCamera)
      .meta(PhMeta::NoClaim, true)
      .meta(PhMeta::Description,
            "Where the card's Place From Multi-Camera takes its answer: this "
            "camera's place among its lenses is this camera's Lens "
            "Calibrator's. Nothing follows it by itself.")
      .property("pointAlign", &PhCameraComponent3d::getPointAlign,
                &PhCameraComponent3d::setPointAlign)
      .meta(PhMeta::NoClaim, true)
      .meta(PhMeta::Description,
            "Where the card's Place From Points takes its answer. Nothing "
            "follows it by itself.")
      .property("calibrator", &PhCameraComponent3d::getCalibrator,
                &PhCameraComponent3d::setCalibrator)
      .meta(PhMeta::NoClaim, true)
      .meta(PhMeta::Description,
            "Where the card's Apply Calibration and Place From Board take "
            "their answers. Nothing follows it by itself.");
}
