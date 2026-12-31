#include "scene/3d/components/PhCameraComponent3d.hpp"

#include "core/PhObjectMeta.hpp"
#include "math/PhProjection3d.hpp"
#include "reflection/PhReflection.hpp"
#include "render/PhPrimitiveBatch.hpp"
#include "resource/calibration/PhLensResource.hpp"
#include "resource/texture/PhRenderTextureResource.hpp"
#include "scene/3d/PhComponent3d.hpp"
#include "scene/3d/PhLensedOptics.hpp"
#include "scene/3d/PhNode3d.hpp"
#include "scene/PhSceneMeta.hpp"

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
  if (!camera.node())
    return false;

  const float DISPLAY_DEPTH = size;
  const float MARKER_HALF_WIDTH = 0.25f * size;
  const float MARKER_BASE_OFFSET = 0.025f * size;
  const float MARKER_HEIGHT = 0.3f * size;

  const PhMatrix4f world = camera.eyeMatrix();
  const float fovRadians =
      camera.fieldOfView() * (std::numbers::pi_v<float> / 180.0f);
  const float halfHeight = std::tan(fovRadians * 0.5f) * DISPLAY_DEPTH;
  const float halfWidth =
      halfHeight * camera.aspectRatio() / camera.pixelAspect();

  // Lens shift moves the frustum centre off-axis by a fraction of the frame
  // half-extent, matching the off-axis projection matrix.
  const PhVector2f lensShift = camera.lensShift();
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
  bool takesPointer = true;
  uint32_t cullingMask = 0xffffffffu;
  bool manualExposure = false;
  float fNumber = 16.0f;
  float shutterTime = 1.0f / 125.0f;
  float sensitivity = 100.0f;
  // Read by the scene's render thread while the editor may set it.
  std::atomic<AntiAliasing> antiAliasing{AntiAliasing::FXAA};

  PhStereoLayout stereoLayout = PhStereoLayout::None;
  bool squeezed = false;
  float eyeDistance = 0.064f;
  float convergenceDistance = 3.0f;

  // Render target (null = main viewport)
  PhRef<PhRenderTextureResource> targetTexture;
};

PhCameraComponent3d::PhCameraComponent3d() : _impl(std::make_unique<Impl>()) {
  _impl->projection.setAspectRatio(aspectRatioOf(_impl->resolution));
}

PhCameraComponent3d::~PhCameraComponent3d() = default;

void PhCameraComponent3d::setPerspective(float fov, float nearPlane,
                                         float farPlane) {
  if (_impl->projection.type() == PhProjection3d::Type::Perspective &&
      _impl->projection.fieldOfView() == fov &&
      _impl->projection.nearPlane() == nearPlane &&
      _impl->projection.farPlane() == farPlane) {
    return;
  }
  _impl->projection.setPerspective(fov, aspectRatioOf(_impl->resolution),
                                   nearPlane, farPlane);
  notifyPropertyChanged("projection");
}

void PhCameraComponent3d::setOrthographic(float left, float right, float bottom,
                                          float top, float nearPlane,
                                          float farPlane) {
  if (_impl->projection.type() == PhProjection3d::Type::Orthographic &&
      _impl->projection.orthographicLeft() == left &&
      _impl->projection.orthographicRight() == right &&
      _impl->projection.orthographicBottom() == bottom &&
      _impl->projection.orthographicTop() == top &&
      _impl->projection.nearPlane() == nearPlane &&
      _impl->projection.farPlane() == farPlane) {
    return;
  }
  _impl->projection.setOrthographic(left, right, bottom, top, nearPlane,
                                    farPlane);
  notifyPropertyChanged("projection");
}

PhCameraComponent3d::ProjectionType
PhCameraComponent3d::projectionType() const {
  return toCameraProjectionType(_impl->projection.type());
}

void PhCameraComponent3d::setProjectionType(ProjectionType type) {
  if (_impl->projection.type() == toProjectionType(type)) {
    return;
  }
  _impl->projection.setType(toProjectionType(type));
  notifyPropertyChanged("projectionType");
}

PhMatrix4f PhCameraComponent3d::projectionMatrix() const {
  return _impl->effective().matrix();
}

PhMatrix4f PhCameraComponent3d::viewMatrix() const {
  if (!node()) {
    return PhMatrix4f::Identity();
  }

  return PhProjection3d::getGpuViewMatrix(eyeMatrix());
}

PhMatrix4f PhCameraComponent3d::eyeMatrix() const {
  if (!node())
    return PhMatrix4f::Identity();
  PhMatrix4f eye = node()->worldMatrix();
  const float offset = _impl->optics.state().nodalOffset;
  if (offset != 0.0f && _impl->optics.hasLens())
    for (int row = 0; row < 3; ++row)
      eye(row, 3) += eye(row, 2) * offset;
  return eye;
}

PhMatrix4f PhCameraComponent3d::viewProjectionMatrix() const {
  return projectionMatrix() * viewMatrix();
}

PhMatrix4f
PhCameraComponent3d::getViewProjectionMatrix(float aspectRatio) const {
  // Cropped in clip space, after the projection: whatever the projection is --
  // perspective or orthographic, shifted or not -- the middle of its frame
  // stays the middle, and the picture is only ever a part of what it frames.
  const float own = this->aspectRatio();
  PhMatrix4f crop = PhMatrix4f::Identity();
  if (aspectRatio > own)
    crop(1, 1) = aspectRatio / own; // wider: the frame's top and bottom go
  else if (aspectRatio > 0.0f && aspectRatio < own)
    crop(0, 0) = own / aspectRatio; // taller: its sides go
  return crop * viewProjectionMatrix();
}

namespace {

std::optional<PhPictureRay3d> rayThrough(const PhMatrix4f &viewProjection,
                                         const PhVector2f &uv) {
  const PhMatrix4f toWorld = viewProjection.inverse();
  const auto at = [&](float x, float y, float depth) {
    const PhVector4f p(toWorld * PhVector4f(x, y, depth, 1.0f));
    return PhVector3f(p(0) / p(3), p(1) / p(3), p(2) / p(3));
  };
  const float x = 2.0f * uv.x() - 1.0f;
  const float y = 1.0f - 2.0f * uv.y();
  PhPictureRay3d ray;
  ray.origin = at(x, y, 0.0f);
  const PhVector3f way = at(x, y, 1.0f) - ray.origin;
  ray.length = way.norm();
  if (!std::isfinite(ray.length) || ray.length <= 0.0f)
    return std::nullopt;
  ray.direction = way / ray.length;
  // Across what is all as near as can be.
  const PhVector3f middle = at(0.0f, 0.0f, 0.0f);
  const PhVector3f across = (at(1.0f, 0.0f, 0.0f) - middle)
                                .cross(at(0.0f, 1.0f, 0.0f) - middle)
                                .normalized();
  ray.forward = across.dot(ray.direction) < 0.0f ? -across : across;
  return ray;
}

} // namespace

std::optional<PhPictureRay3d>
PhCameraComponent3d::pictureToRay(const PhVector2f &uv, float aspect) const {
  if (aspect <= 0.0f)
    aspect = aspectRatio();
  // In whose picture it is, and where there. Both eyes are all over the others:
  // there it is seen from between them.
  const PhStereoLayout layout = stereoLayout();
  bool right = layout == PhStereoLayout::RightEye;
  PhVector2f at = uv;
  if (phHalvesPicture(layout)) {
    const bool across = layout == PhStereoLayout::SideBySide;
    float &along = across ? at.x() : at.y();
    right = along >= 0.5f;
    along = 2.0f * along - (right ? 1.0f : 0.0f);
    if (!isSqueezed())
      aspect *= across ? 0.5f : 2.0f;
  }
  const bool isOneEyes = phHalvesPicture(layout) ||
                         layout == PhStereoLayout::LeftEye ||
                         layout == PhStereoLayout::RightEye;
  PhVector2f straight = at;
  if (bendsPicture()) {
    // Back through the lens to where it is in the straight picture the bent one
    // was made from (PhLensWarp).
    const int height = resolution().y();
    const int width = std::max(
        1, static_cast<int>(std::lround(static_cast<float>(height) * aspect)));
    const PhCameraIntrinsics lens = intrinsics().filling(width, height);
    if (!lens.isValid())
      return std::nullopt;
    const PhVector2f ideal = lens.undistort(
        {(at.x() * static_cast<float>(width) - 0.5f - lens.cx) / lens.fx,
         (at.y() * static_cast<float>(height) - 0.5f - lens.cy) / lens.fy});
    const PhIdealFrame frame = lens.straightFrame();
    straight = {(ideal.x() - frame.left) / frame.width(),
                (ideal.y() - frame.top) / frame.height()};
  }
  PhMatrix4f viewProjection = getViewProjectionMatrix(aspect);
  if (isOneEyes)
    viewProjection = viewProjection * eye(right).aside;
  return rayThrough(viewProjection, straight);
}

std::optional<PhPictureRay3d>
PhCameraComponent3d::viewToRay(const PhVector2f &uv) const {
  return rayThrough(viewProjectionMatrix(), uv);
}

bool PhCameraComponent3d::takesPointer() const { return _impl->takesPointer; }

void PhCameraComponent3d::setTakesPointer(bool takes) {
  if (_impl->takesPointer == takes)
    return;
  _impl->takesPointer = takes;
  notifyPropertyChanged("takesPointer");
}

void PhCameraComponent3d::setFieldOfView(float fov) {
  if (_impl->projection.fieldOfView() == fov) {
    return;
  }
  _impl->projection.setFieldOfView(fov);
  notifyPropertyChanged("fieldOfView");
}

float PhCameraComponent3d::fieldOfView() const {
  return _impl->effective().fieldOfView();
}

float PhCameraComponent3d::typedFieldOfView() const {
  return _impl->projection.fieldOfView();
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

PhVector2i PhCameraComponent3d::resolution() const { return _impl->resolution; }

float PhCameraComponent3d::aspectRatio() const {
  return _impl->effective().aspectRatio();
}

void PhCameraComponent3d::setNearPlane(float nearPlane) {
  if (_impl->projection.nearPlane() == nearPlane) {
    return;
  }
  _impl->projection.setNearPlane(nearPlane);
  notifyPropertyChanged("nearPlane");
}

float PhCameraComponent3d::nearPlane() const {
  return _impl->projection.nearPlane();
}

void PhCameraComponent3d::setFarPlane(float farPlane) {
  if (_impl->projection.farPlane() == farPlane) {
    return;
  }
  _impl->projection.setFarPlane(farPlane);
  notifyPropertyChanged("farPlane");
}

float PhCameraComponent3d::farPlane() const {
  return _impl->projection.farPlane();
}

void PhCameraComponent3d::setLensShift(const PhVector2f &shift) {
  if (_impl->projection.lensShift() == shift) {
    return;
  }
  _impl->projection.setLensShift(shift);
  notifyPropertyChanged("lensShift");
}

PhVector2f PhCameraComponent3d::lensShift() const {
  return _impl->effective().lensShift();
}

PhVector2f PhCameraComponent3d::typedLensShift() const {
  return _impl->projection.lensShift();
}

void PhCameraComponent3d::setPixelAspect(float pixelAspect) {
  if (!(pixelAspect > 0.0f) || _impl->projection.pixelAspect() == pixelAspect)
    return;
  _impl->projection.setPixelAspect(pixelAspect);
  notifyPropertyChanged("pixelAspect");
}

float PhCameraComponent3d::pixelAspect() const {
  return _impl->effective().pixelAspect();
}

float PhCameraComponent3d::typedPixelAspect() const {
  return _impl->projection.pixelAspect();
}

void PhCameraComponent3d::setIntrinsics(const PhCameraIntrinsics &intrinsics) {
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

PhCameraIntrinsics PhCameraComponent3d::intrinsics() const {
  if (_impl->projection.type() == PhProjection3d::Type::Perspective &&
      _impl->optics.hasLens())
    return _impl->optics.state().intrinsics.filling(_impl->resolution.x(),
                                                    _impl->resolution.y());
  PhCameraIntrinsics k = _impl->projection.getIntrinsics(_impl->resolution.x(),
                                                         _impl->resolution.y());
  k.distortion = _impl->distortion;
  k.coeffs = _impl->coefficients;
  return k;
}

PhRef<PhLensResource> PhCameraComponent3d::lens() const {
  return _impl->optics.lens();
}

void PhCameraComponent3d::setLens(PhRef<PhLensResource> lens) {
  _impl->optics.setLens(std::move(lens));
  notifyPropertyChanged("lens");
}

float PhCameraComponent3d::zoom() const { return _impl->optics.zoom(); }

void PhCameraComponent3d::setZoom(float zoom) {
  if (_impl->optics.zoom() == zoom)
    return;
  _impl->optics.setZoom(zoom);
  notifyPropertyChanged("zoom");
}

float PhCameraComponent3d::focus() const { return _impl->optics.focus(); }

float PhCameraComponent3d::zoomInEffect() const {
  return _impl->optics.zoomInEffect();
}
float PhCameraComponent3d::focusInEffect() const {
  return _impl->optics.focusInEffect();
}
float PhCameraComponent3d::irisInEffect() const {
  return _impl->optics.irisInEffect();
}

void PhCameraComponent3d::setFocus(float focus) {
  if (_impl->optics.focus() == focus)
    return;
  _impl->optics.setFocus(focus);
  notifyPropertyChanged("focus");
}

float PhCameraComponent3d::iris() const { return _impl->optics.iris(); }

void PhCameraComponent3d::setIris(float iris) {
  if (_impl->optics.iris() == iris)
    return;
  _impl->optics.setIris(iris);
  notifyPropertyChanged("iris");
}

void PhCameraComponent3d::setLiveRings(float zoom, float focus,
                                       const std::optional<float> &iris) {
  _impl->optics.setLiveRings(zoom, focus, iris);
}

void PhCameraComponent3d::clearLiveRings() { _impl->optics.clearLiveRings(); }

float PhCameraComponent3d::focusDistance() const {
  return _impl->optics.state().focusDistance;
}

float PhCameraComponent3d::aperture() const {
  return _impl->optics.state().aperture;
}

PhLensDistortion PhCameraComponent3d::distortion() const {
  return _impl->distortion;
}

void PhCameraComponent3d::setDistortion(PhLensDistortion model) {
  if (_impl->distortion == model)
    return;
  _impl->distortion = model;
  notifyPropertyChanged("distortion");
}

std::vector<float> PhCameraComponent3d::distortionCoefficients() const {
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

bool PhCameraComponent3d::drawDistortion() const {
  return _impl->drawDistortion;
}

void PhCameraComponent3d::setDrawDistortion(bool draw) {
  if (_impl->drawDistortion == draw)
    return;
  _impl->drawDistortion = draw;
  notifyPropertyChanged("drawDistortion");
}

bool PhCameraComponent3d::bendsPicture() const {
  return _impl->drawDistortion && intrinsics().hasDistortion();
}

PhStereoLayout PhCameraComponent3d::stereoLayout() const {
  return _impl->stereoLayout;
}

void PhCameraComponent3d::setStereoLayout(PhStereoLayout layout) {
  if (_impl->stereoLayout == layout)
    return;
  _impl->stereoLayout = layout;
  notifyPropertyChanged("stereoLayout");
}

bool PhCameraComponent3d::isSqueezed() const { return _impl->squeezed; }

void PhCameraComponent3d::setSqueezed(bool squeezed) {
  if (_impl->squeezed == squeezed)
    return;
  _impl->squeezed = squeezed;
  notifyPropertyChanged("squeezed");
}

float PhCameraComponent3d::eyeDistance() const { return _impl->eyeDistance; }

void PhCameraComponent3d::setEyeDistance(float metres) {
  metres = std::max(metres, 0.0f);
  if (_impl->eyeDistance == metres)
    return;
  _impl->eyeDistance = metres;
  notifyPropertyChanged("eyeDistance");
}

float PhCameraComponent3d::convergenceDistance() const {
  return _impl->convergenceDistance;
}

void PhCameraComponent3d::setConvergenceDistance(float metres) {
  metres = std::max(metres, 0.0f);
  if (_impl->convergenceDistance == metres)
    return;
  _impl->convergenceDistance = metres;
  notifyPropertyChanged("convergenceDistance");
}

void PhCameraComponent3d::setManualExposure(bool manual) {
  if (_impl->manualExposure == manual)
    return;
  _impl->manualExposure = manual;
  notifyPropertyChanged("manualExposure");
}

bool PhCameraComponent3d::manualExposure() const {
  return _impl->manualExposure;
}

void PhCameraComponent3d::setFNumber(float number) {
  number = std::max(number, 0.1f);
  if (_impl->fNumber == number)
    return;
  _impl->fNumber = number;
  notifyPropertyChanged("fNumber");
}

float PhCameraComponent3d::fNumber() const { return _impl->fNumber; }

void PhCameraComponent3d::setShutterTime(float seconds) {
  seconds = std::max(seconds, 1e-5f);
  if (_impl->shutterTime == seconds)
    return;
  _impl->shutterTime = seconds;
  notifyPropertyChanged("shutterTime");
}

float PhCameraComponent3d::shutterTime() const { return _impl->shutterTime; }

void PhCameraComponent3d::setSensitivity(float iso) {
  iso = std::max(iso, 1.0f);
  if (_impl->sensitivity == iso)
    return;
  _impl->sensitivity = iso;
  notifyPropertyChanged("sensitivity");
}

float PhCameraComponent3d::sensitivity() const { return _impl->sensitivity; }

float PhCameraComponent3d::exposureValue() const {
  const float measured = aperture();
  const float number = measured > 0.0f ? measured : _impl->fNumber;
  return std::log2(number * number / _impl->shutterTime * 100.0f /
                   _impl->sensitivity);
}

float PhCameraComponent3d::exposureScale() const {
  // The brightest a sensor tells apart, by ISO 12232 through a lens that lets
  // 0.65 of the light by.
  return _impl->manualExposure ? 1.0f / (1.2f * std::exp2(exposureValue()))
                               : 1.0f;
}

PhCameraComponent3d::Eye PhCameraComponent3d::eye(bool right) const {
  const PhMatrix4f world = eyeMatrix();
  const Eigen::Vector3f middle = world.toEigen().block<3, 1>(0, 3);
  const Eigen::Vector3f across = world.toEigen().block<3, 1>(0, 0).normalized();
  const Eigen::Vector3f ahead = world.toEigen().block<3, 1>(0, 2).normalized();
  const float side = (right ? 0.5f : -0.5f) * _impl->eyeDistance;

  // The scene goes the other way, less the further it is, so that what is
  // where the two meet stays where it was. Neither eye is turned: turned ones
  // would see the edges of a flat thing at two heights.
  Eigen::Matrix4f aside = Eigen::Matrix4f::Identity();
  aside.block<3, 1>(0, 3) = -side * across;
  if (_impl->convergenceDistance > 0.0f) {
    const Eigen::Vector3f lean = across * (side / _impl->convergenceDistance);
    aside.block<3, 3>(0, 0) += lean * ahead.transpose();
    aside.block<3, 1>(0, 3) -= lean * ahead.dot(middle);
  }
  Eye eye;
  eye.aside = PhMatrix4f(aside);
  const Eigen::Vector3f position = middle + side * across;
  eye.position = {position.x(), position.y(), position.z()};
  return eye;
}

bool PhCameraComponent3d::isWithoutLens() const {
  return !_impl->optics.lens().get();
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

PhVector4f PhCameraComponent3d::viewport() const { return _impl->viewport; }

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

PhCameraComponent3d::AntiAliasing PhCameraComponent3d::antiAliasing() const {
  return _impl->antiAliasing.load();
}

bool PhCameraComponent3d::usesFxaa() const {
  return antiAliasing() == AntiAliasing::FXAA;
}

PhGpuSampleCount PhCameraComponent3d::sampleCount() const {
  switch (antiAliasing()) {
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

PhRef<PhRenderTextureResource> PhCameraComponent3d::targetTexture() const {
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
  if (!node())
    return false;
  const PhMatrix4f world = node()->worldMatrix();
  return context.containsPoint(
      PhVector3f(world(0, 3), world(1, 3), world(2, 3)));
}

void PhCameraComponent3d::onUpdate(double deltaTime) { (void)deltaTime; }

uint32_t PhCameraComponent3d::cullingMask() const { return _impl->cullingMask; }

void PhCameraComponent3d::setCullingMask(uint32_t layers) {
  if (_impl->cullingMask == layers)
    return;
  _impl->cullingMask = layers;
  notifyPropertyChanged("cullingMask");
}

PH_REGISTRATION {
  PhType<PhCameraComponent3d>("CameraComponent3d")
      .module("Scene3d")
      .constructor<>()
      .base<PhComponent3d>()
      .typeMeta(PhMeta::NodePreset, "Camera")
      .typeMeta(PhMeta::PresetCategory, "Rendering")
      .typeMeta(PhMeta::Unique)
      .beginEnum<PhCameraComponent3d::ProjectionType>("ProjectionType")
      .value("Perspective", PhCameraComponent3d::ProjectionType::Perspective)
      .value("Orthographic", PhCameraComponent3d::ProjectionType::Orthographic)
      .endEnum()
      .property("projectionType", &PhCameraComponent3d::projectionType,
                &PhCameraComponent3d::setProjectionType)
      .property("lens", &PhCameraComponent3d::lens,
                &PhCameraComponent3d::setLens)
      .meta(PhMeta::NoLease)
      .meta(PhMeta::Description,
            "A measured lens to look through at the zoom and focus below. The "
            "field of view, lens shift and distortion come from it.")
      .property("zoom", &PhCameraComponent3d::zoom,
                &PhCameraComponent3d::setZoom)
      .meta(PhMeta::Step, 0.01)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Max, 1.0)
      .meta(PhMeta::Widget, "slider")
      .meta(PhMeta::EditorVisibleWhen, "hasLens")
      .property("focus", &PhCameraComponent3d::focus,
                &PhCameraComponent3d::setFocus)
      .meta(PhMeta::Step, 0.01)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Max, 1.0)
      .meta(PhMeta::Widget, "slider")
      .meta(PhMeta::EditorVisibleWhen, "hasLens")
      .property("iris", &PhCameraComponent3d::iris,
                &PhCameraComponent3d::setIris)
      .meta(PhMeta::Step, 0.01)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Max, 1.0)
      .meta(PhMeta::Widget, "slider")
      .meta(PhMeta::EditorVisibleWhen, "hasLens")
      .readOnlyProperty("focusDistance", &PhCameraComponent3d::focusDistance)
      .meta(PhMeta::Transient)
      .meta(PhMeta::EditorVisibleWhen, "hasLens")
      .readOnlyProperty("aperture", &PhCameraComponent3d::aperture)
      .meta(PhMeta::Transient)
      .meta(PhMeta::EditorVisibleWhen, "hasLens")
      .readOnlyProperty(
          "hasLens",
          [](const PhCameraComponent3d &c) { return !c.isWithoutLens(); })
      .meta(PhMeta::Transient)
      .meta(PhMeta::EditorVisible, false)
      .readOnlyProperty("withoutLens", &PhCameraComponent3d::isWithoutLens)
      .meta(PhMeta::Transient)
      .meta(PhMeta::EditorVisible, false)
      .property("fieldOfView", &PhCameraComponent3d::typedFieldOfView,
                &PhCameraComponent3d::setFieldOfView)
      .meta(PhMeta::Unit, "deg")
      .meta(PhMeta::Step, 1.0)
      .meta(PhMeta::Min, 1.0)
      .meta(PhMeta::Max, 179.0)
      .meta(PhMeta::Widget, "slider")
      .meta(PhMeta::EditorVisibleWhen, "withoutLens")
      .property("manualExposure", &PhCameraComponent3d::manualExposure,
                &PhCameraComponent3d::setManualExposure)
      .meta(PhMeta::Description,
            "Whether the aperture, shutter and sensitivity say how bright the "
            "lights and surroundings with a unit are in the picture. Those "
            "that are Relative are as bright either way")
      .property("fNumber", &PhCameraComponent3d::fNumber,
                &PhCameraComponent3d::setFNumber)
      .meta(PhMeta::Min, 0.1)
      .meta(PhMeta::Step, 0.1)
      .meta(PhMeta::EditorVisibleWhen, "manualExposure")
      .meta(PhMeta::Description,
            "How far the aperture is closed, for the exposure only. A lens "
            "that was measured has its own in place of this")
      .property("shutterTime", &PhCameraComponent3d::shutterTime,
                &PhCameraComponent3d::setShutterTime)
      .meta(PhMeta::Unit, "s")
      .meta(PhMeta::Min, 0.00001)
      .meta(PhMeta::Step, 0.001)
      .meta(PhMeta::EditorVisibleWhen, "manualExposure")
      .meta(PhMeta::Description,
            "How long the shutter is open, for the exposure only")
      .property("sensitivity", &PhCameraComponent3d::sensitivity,
                &PhCameraComponent3d::setSensitivity)
      .meta(PhMeta::Unit, "ISO")
      .meta(PhMeta::Min, 1.0)
      .meta(PhMeta::Step, 100.0)
      .meta(PhMeta::EditorVisibleWhen, "manualExposure")
      .readOnlyProperty("exposureValue", &PhCameraComponent3d::exposureValue)
      .meta(PhMeta::Transient)
      .meta(PhMeta::Unit, "EV")
      .meta(PhMeta::EditorVisibleWhen, "manualExposure")
      .property("resolution", &PhCameraComponent3d::resolution,
                &PhCameraComponent3d::setResolution)
      .meta(PhMeta::Min, 1)
      .property("nearPlane", &PhCameraComponent3d::nearPlane,
                &PhCameraComponent3d::setNearPlane)
      .meta(PhMeta::Step, 0.1)
      .meta(PhMeta::Min, 0.001)
      .property("farPlane", &PhCameraComponent3d::farPlane,
                &PhCameraComponent3d::setFarPlane)
      .meta(PhMeta::Step, 0.1)
      .meta(PhMeta::Min, 0.1)
      .property("lensShift", &PhCameraComponent3d::typedLensShift,
                &PhCameraComponent3d::setLensShift)
      .meta(PhMeta::Step, 0.01)
      .meta(PhMeta::EditorVisibleWhen, "withoutLens")
      .property("pixelAspect", &PhCameraComponent3d::typedPixelAspect,
                &PhCameraComponent3d::setPixelAspect)
      .meta(PhMeta::Step, 0.01)
      .meta(PhMeta::Min, 0.01)
      .meta(PhMeta::EditorVisibleWhen, "withoutLens")
      .meta(PhMeta::Description, "fx / fy: how much wider a pixel is than it "
                                 "is tall. One but for anamorphic lenses and "
                                 "what a calibration measures.")
      .property("distortion", &PhCameraComponent3d::distortion,
                &PhCameraComponent3d::setDistortion)
      .meta(PhMeta::EditorVisibleWhen, "withoutLens")
      .property("distortionCoefficients",
                &PhCameraComponent3d::distortionCoefficients,
                &PhCameraComponent3d::setDistortionCoefficients)
      .meta(PhMeta::EditorVisibleWhen, "withoutLens")
      .property("drawDistortion", &PhCameraComponent3d::drawDistortion,
                &PhCameraComponent3d::setDrawDistortion)
      .meta(
          PhMeta::Description,
          "Whether pictures of this camera bend as the lens does, to lie over "
          "what the real lens saw. Costs a pass.")
      .beginEnum<PhStereoLayout>("StereoLayout")
      .value("None", PhStereoLayout::None)
      .value("SideBySide", PhStereoLayout::SideBySide)
      .value("OverUnder", PhStereoLayout::OverUnder)
      .value("LeftEye", PhStereoLayout::LeftEye)
      .value("RightEye", PhStereoLayout::RightEye)
      .value("Anaglyph", PhStereoLayout::Anaglyph)
      .value("Checkerboard", PhStereoLayout::Checkerboard)
      .endEnum()
      .property("stereoLayout", &PhCameraComponent3d::stereoLayout,
                &PhCameraComponent3d::setStereoLayout)
      .meta(PhMeta::Description,
            "Sees with two eyes, and how their pictures are laid into one: the "
            "left one on the left or at the top. Anaglyph is for red and cyan "
            "glasses, Checkerboard for displays that take it. The scene is "
            "drawn once for each eye.")
      .property("squeezed", &PhCameraComponent3d::isSqueezed,
                &PhCameraComponent3d::setSqueezed)
      .meta(PhMeta::EditorVisibleWhen, "halvesPicture")
      .meta(PhMeta::Description,
            "Each eye sees all the camera frames, pressed into its half of the "
            "picture, for displays that stretch it again. Off: each half is a "
            "picture as it is, so the resolution is that of the two together.")
      .property("eyeDistance", &PhCameraComponent3d::eyeDistance,
                &PhCameraComponent3d::setEyeDistance)
      .meta(PhMeta::Unit, "m")
      .meta(PhMeta::Step, 0.001)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::EditorVisibleWhen, "isStereo")
      .meta(PhMeta::Description, "Between the two eyes. People's are about "
                                 "0.064 apart.")
      .property("convergenceDistance",
                &PhCameraComponent3d::convergenceDistance,
                &PhCameraComponent3d::setConvergenceDistance)
      .meta(PhMeta::Unit, "m")
      .meta(PhMeta::Step, 0.1)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::EditorVisibleWhen, "isStereo")
      .meta(PhMeta::Description,
            "What is so far ahead is on the screen for both eyes. What is "
            "nearer stands out of it, what is further lies behind. 0: both "
            "look straight ahead, and all stands out.")
      .readOnlyProperty("isStereo",
                        [](const PhCameraComponent3d &c) {
                          return c.stereoLayout() != PhStereoLayout::None;
                        })
      .meta(PhMeta::Transient)
      .meta(PhMeta::EditorVisible, false)
      .readOnlyProperty("halvesPicture",
                        [](const PhCameraComponent3d &c) {
                          return phHalvesPicture(c.stereoLayout());
                        })
      .meta(PhMeta::Transient)
      .meta(PhMeta::EditorVisible, false)
      .property("takesPointer", &PhCameraComponent3d::takesPointer,
                &PhCameraComponent3d::setTakesPointer)
      .meta(PhMeta::Description,
            "A mouse or a finger on a layer that shows this camera touches "
            "the scene. Off: it touches what the layer lies over, such as a "
            "panel under some CG.")
      .property("intrinsics", &PhCameraComponent3d::intrinsics,
                &PhCameraComponent3d::setIntrinsics)
      .meta(PhMeta::Transient)
      .meta(PhMeta::EditorVisible, false)
      .readOnlyProperty("aspectRatio", &PhCameraComponent3d::aspectRatio)
      .property("cullingMask", &PhCameraComponent3d::cullingMask,
                &PhCameraComponent3d::setCullingMask)
      .meta(PhMeta::Description,
            "Which nodes it shows, by their Layer, a bit each: things, smoke, "
            "the sky and the fog. What it does not show still casts its "
            "shadow. Two cameras in one place, each with a part, make layers "
            "to lay over one another.")
      .property("cullingEnabled", &PhCameraComponent3d::isCullingEnabled,
                &PhCameraComponent3d::setCullingEnabled)
      .beginEnum<PhCameraComponent3d::AntiAliasing>("CameraAntiAliasing")
      .value("None", PhCameraComponent3d::AntiAliasing::None)
      .value("FXAA", PhCameraComponent3d::AntiAliasing::FXAA)
      .value("MSAA2x", PhCameraComponent3d::AntiAliasing::MSAA2x)
      .value("MSAA4x", PhCameraComponent3d::AntiAliasing::MSAA4x)
      .value("MSAA8x", PhCameraComponent3d::AntiAliasing::MSAA8x)
      .endEnum()
      .property("antiAliasing", &PhCameraComponent3d::antiAliasing,
                &PhCameraComponent3d::setAntiAliasing)
      .meta(PhMeta::Description,
            "How jagged polygon edges are smoothed in what this camera "
            "renders into a texture or a 2D layer. FXAA is cheap but also "
            "smears text and thin lines painted in textures. MSAA smooths "
            "only the edges of the geometry and leaves textures sharp -- the "
            "one for projection mapping -- at the cost of memory: 4x on a "
            "1920x1200 camera takes about 110 MB more.")
      .property("targetTexture", &PhCameraComponent3d::targetTexture,
                &PhCameraComponent3d::setTargetTexture)
      .meta(PhMeta::NoLease);
}
