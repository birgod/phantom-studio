#include "PhCameraComponent3d.hpp"
#include "PhComponent3d.hpp"
#include "PhGpuPrimitiveBatch.hpp"
#include "PhNode3d.hpp"
#include "PhReflection.hpp"
#include "PhRenderTexture.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>

namespace {

PhMatrix4f cameraToGpuViewSpace() {
  PhMatrix4f m = PhMatrix4f::Identity();
  m(2, 2) = -1.0f;
  return m;
}

constexpr float CAMERA_GIZMO_WIDTH_PX = 2.0f;
constexpr float CAMERA_PICK_RADIUS_PX = 8.0f;
const PhColor CAMERA_COLOR{1.0f, 1.0f, 1.0f, 1.0f};
const PhColor CAMERA_SELECTED_COLOR{1.0f, 0.6f, 0.1f, 1.0f};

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

bool buildCameraVisualization(const PhCameraComponent3d &camera,
                              CameraVisualization &visualization) {
  if (!camera.getNode())
    return false;

  constexpr float DISPLAY_DEPTH = 1.0f;
  constexpr float MARKER_HALF_WIDTH = 0.25f;
  constexpr float MARKER_BASE_OFFSET = 0.025f;
  constexpr float MARKER_HEIGHT = 0.3f;

  const PhMatrix4f world = camera.getNode()->getWorldMatrix();
  const float fovRadians =
      camera.getFieldOfView() * (std::numbers::pi_v<float> / 180.0f);
  const float halfHeight = std::tan(fovRadians * 0.5f) * DISPLAY_DEPTH;
  const float halfWidth = halfHeight * camera.getAspectRatio();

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
      transformPoint(world,
                     {-halfWidth + shiftX, -halfHeight + shiftY, DISPLAY_DEPTH}),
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

} // namespace

struct PhCameraComponent3d::Impl {
  ProjectionType projectionType = ProjectionType::Perspective;

  // Perspective parameters
  float fov = 60.0f;
  float aspectRatio = 16.0f / 9.0f;
  float nearPlane = 0.1f;
  float farPlane = 1000.0f;

  // Orthographic parameters
  float orthoLeft = -10.0f;
  float orthoRight = 10.0f;
  float orthoBottom = -10.0f;
  float orthoTop = 10.0f;

  // Lens shift (off-axis projection), in fractions of the frame half-extent.
  PhVector2f lensShift = PhVector2f(0.0f, 0.0f);

  // Viewport (normalized 0-1)
  PhVector4f viewport = PhVector4f(0.0f, 0.0f, 1.0f, 1.0f);

  // Culling
  bool cullingEnabled = true;

  // Render target (null = main viewport)
  PhSharedRef<PhRenderTexture> targetTexture;

  // Matrices
  PhMatrix4f projectionMatrix;
  bool projectionDirty = true;
};

PhCameraComponent3d::PhCameraComponent3d() : _impl(std::make_unique<Impl>()) {
  updateProjectionMatrix();
}

PhCameraComponent3d::~PhCameraComponent3d() = default;

void PhCameraComponent3d::setPerspective(float fov, float aspectRatio,
                                         float nearPlane, float farPlane) {
  if (_impl->projectionType == ProjectionType::Perspective &&
      _impl->fov == fov && _impl->aspectRatio == aspectRatio &&
      _impl->nearPlane == nearPlane && _impl->farPlane == farPlane) {
    return;
  }
  _impl->projectionType = ProjectionType::Perspective;
  _impl->fov = fov;
  _impl->aspectRatio = aspectRatio;
  _impl->nearPlane = nearPlane;
  _impl->farPlane = farPlane;
  _impl->projectionDirty = true;
  notifyPropertyChanged("projection");
}

void PhCameraComponent3d::setOrthographic(float left, float right, float bottom,
                                          float top, float nearPlane,
                                          float farPlane) {
  if (_impl->projectionType == ProjectionType::Orthographic &&
      _impl->orthoLeft == left && _impl->orthoRight == right &&
      _impl->orthoBottom == bottom && _impl->orthoTop == top &&
      _impl->nearPlane == nearPlane && _impl->farPlane == farPlane) {
    return;
  }
  _impl->projectionType = ProjectionType::Orthographic;
  _impl->orthoLeft = left;
  _impl->orthoRight = right;
  _impl->orthoBottom = bottom;
  _impl->orthoTop = top;
  _impl->nearPlane = nearPlane;
  _impl->farPlane = farPlane;
  _impl->projectionDirty = true;
  notifyPropertyChanged("projection");
}

PhCameraComponent3d::ProjectionType
PhCameraComponent3d::getProjectionType() const {
  return _impl->projectionType;
}

void PhCameraComponent3d::setProjectionType(ProjectionType type) {
  if (_impl->projectionType == type) {
    return;
  }
  _impl->projectionType = type;
  _impl->projectionDirty = true;
  notifyPropertyChanged("projectionType");
}

PhMatrix4f PhCameraComponent3d::getProjectionMatrix() const {
  if (_impl->projectionDirty) {
    const_cast<PhCameraComponent3d *>(this)->updateProjectionMatrix();
  }
  return _impl->projectionMatrix;
}

PhMatrix4f PhCameraComponent3d::getViewMatrix() const {
  if (!getNode()) {
    return PhMatrix4f::Identity();
  }

  // Engine/world transforms use +Z as forward. The projection matrices below
  // use GPU view space with the camera looking down -Z and depth in [0, 1].
  PhMatrix4f worldMatrix = getNode()->getWorldMatrix();
  return cameraToGpuViewSpace() * worldMatrix.inverse();
}

PhMatrix4f PhCameraComponent3d::getViewProjectionMatrix() const {
  return getProjectionMatrix() * getViewMatrix();
}

void PhCameraComponent3d::setFieldOfView(float fov) {
  if (_impl->fov == fov) {
    return;
  }
  _impl->fov = fov;
  if (_impl->projectionType == ProjectionType::Perspective) {
    _impl->projectionDirty = true;
  }
  notifyPropertyChanged("fieldOfView");
}

float PhCameraComponent3d::getFieldOfView() const { return _impl->fov; }

void PhCameraComponent3d::setAspectRatio(float aspectRatio) {
  if (_impl->aspectRatio == aspectRatio) {
    return;
  }
  _impl->aspectRatio = aspectRatio;
  if (_impl->projectionType == ProjectionType::Perspective) {
    _impl->projectionDirty = true;
  }
  notifyPropertyChanged("aspectRatio");
}

float PhCameraComponent3d::getAspectRatio() const { return _impl->aspectRatio; }

void PhCameraComponent3d::setNearPlane(float nearPlane) {
  if (_impl->nearPlane == nearPlane) {
    return;
  }
  _impl->nearPlane = nearPlane;
  _impl->projectionDirty = true;
  notifyPropertyChanged("nearPlane");
}

float PhCameraComponent3d::getNearPlane() const { return _impl->nearPlane; }

void PhCameraComponent3d::setFarPlane(float farPlane) {
  if (_impl->farPlane == farPlane) {
    return;
  }
  _impl->farPlane = farPlane;
  _impl->projectionDirty = true;
  notifyPropertyChanged("farPlane");
}

float PhCameraComponent3d::getFarPlane() const { return _impl->farPlane; }

void PhCameraComponent3d::setLensShift(const PhVector2f &shift) {
  if (_impl->lensShift == shift) {
    return;
  }
  _impl->lensShift = shift;
  _impl->projectionDirty = true;
  notifyPropertyChanged("lensShift");
}

PhVector2f PhCameraComponent3d::getLensShift() const { return _impl->lensShift; }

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

void PhCameraComponent3d::setTargetTexture(
    PhSharedRef<PhRenderTexture> texture) {
  _impl->targetTexture = std::move(texture);
  notifyPropertyChanged("targetTexture");
}

PhSharedRef<PhRenderTexture> PhCameraComponent3d::getTargetTexture() const {
  return _impl->targetTexture;
}

void PhCameraComponent3d::renderGizmo(const PhEditorDrawContext &context) {
  CameraVisualization visualization;
  if (!buildCameraVisualization(*this, visualization))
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
  if (!buildCameraVisualization(*this, visualization))
    return -1.0f;

  return cameraVisualizationHitDistance(
      visualization, context.cursor, context.viewProjection,
      context.viewportWidth, context.viewportHeight, context.rayOrigin,
      context.rayDirection);
}

void PhCameraComponent3d::onUpdate(double deltaTime) {
  // Update projection if needed
  if (_impl->projectionDirty) {
    updateProjectionMatrix();
  }
}

PH_REGISTRATION {
  PhType<PhCameraComponent3d>("PhCameraComponent3d")
      .constructor<>()
      .base_class<PhComponent3d>()
      .type_meta("nodePreset", "Camera")
      .type_meta("presetCategory", "Rendering")
      .begin_enum<PhCameraComponent3d::ProjectionType>("ProjectionType")
      .value("Perspective", PhCameraComponent3d::ProjectionType::Perspective)
      .value("Orthographic", PhCameraComponent3d::ProjectionType::Orthographic)
      .end_enum()
      .property("projectionType", &PhCameraComponent3d::getProjectionType,
                &PhCameraComponent3d::setProjectionType)
      .property(
          "fieldOfView",
          [](const PhCameraComponent3d &c) { return c.getFieldOfView(); },
          [](PhCameraComponent3d &c, float v) { c.setFieldOfView(v); })
      .property_meta("step", 1.0f)
      .property_meta("min", 1.0f)
      .property_meta("max", 179.0f)
      .property_meta("widget", "slider")
      .property(
          "nearPlane",
          [](const PhCameraComponent3d &c) { return c.getNearPlane(); },
          [](PhCameraComponent3d &c, float v) { c.setNearPlane(v); })
      .property_meta("step", 0.1f)
      .property_meta("min", 0.001f)
      .property(
          "farPlane",
          [](const PhCameraComponent3d &c) { return c.getFarPlane(); },
          [](PhCameraComponent3d &c, float v) { c.setFarPlane(v); })
      .property_meta("step", 0.1f)
      .property_meta("min", 0.1f)
      .property(
          "lensShift",
          [](const PhCameraComponent3d &c) { return c.getLensShift(); },
          [](PhCameraComponent3d &c, const PhVector2f &v) { c.setLensShift(v); })
      .property_meta("step", 0.01f)
      .readonly_property(
          "aspectRatio",
          [](const PhCameraComponent3d &c) { return c.getAspectRatio(); })
      .property(
          "cullingEnabled",
          [](const PhCameraComponent3d &c) { return c.isCullingEnabled(); },
          [](PhCameraComponent3d &c, bool v) { c.setCullingEnabled(v); })
      .property("targetTexture", &PhCameraComponent3d::getTargetTexture,
                &PhCameraComponent3d::setTargetTexture);
}

void PhCameraComponent3d::updateProjectionMatrix() {
  if (_impl->projectionType == ProjectionType::Perspective) {
    float fovRad = _impl->fov * (std::numbers::pi_v<float> / 180.0f);
    float tanHalfFov = std::tan(fovRad / 2.0f);

    _impl->projectionMatrix = PhMatrix4f::Zero();
    _impl->projectionMatrix(0, 0) = 1.0f / (_impl->aspectRatio * tanHalfFov);
    _impl->projectionMatrix(1, 1) = 1.0f / tanHalfFov;
    // GPU view space: -Z forward, depth [0,1].
    _impl->projectionMatrix(2, 2) =
        -_impl->farPlane / (_impl->farPlane - _impl->nearPlane);
    _impl->projectionMatrix(2, 3) = -(_impl->farPlane * _impl->nearPlane) /
                                    (_impl->farPlane - _impl->nearPlane);
    _impl->projectionMatrix(3, 2) = -1.0f;
    // Lens shift: off-axis term added to clip x/y. With -Z forward this moves
    // the frustum centre by lensShift * frame-half-extent toward +x/+y.
    _impl->projectionMatrix(0, 2) = _impl->lensShift.x();
    _impl->projectionMatrix(1, 2) = _impl->lensShift.y();
  } else {
    // Orthographic projection matrix
    float width = _impl->orthoRight - _impl->orthoLeft;
    float height = _impl->orthoTop - _impl->orthoBottom;
    float depth = _impl->farPlane - _impl->nearPlane;

    _impl->projectionMatrix = PhMatrix4f::Identity();
    _impl->projectionMatrix(0, 0) = 2.0f / width;
    _impl->projectionMatrix(1, 1) = 2.0f / height;
    _impl->projectionMatrix(2, 2) = -1.0f / depth;
    _impl->projectionMatrix(0, 3) =
        -(_impl->orthoRight + _impl->orthoLeft) / width - _impl->lensShift.x();
    _impl->projectionMatrix(1, 3) =
        -(_impl->orthoTop + _impl->orthoBottom) / height - _impl->lensShift.y();
    _impl->projectionMatrix(2, 3) = -_impl->nearPlane / depth;
  }

  _impl->projectionDirty = false;
}
