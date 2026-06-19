#include "PhCameraVisualization.hpp"
#include "PhCameraComponent3d.hpp"
#include "PhNode3d.hpp"
#include <cmath>
#include <numbers>

namespace {

constexpr float DISPLAY_DEPTH = 1.0f;
constexpr float MARKER_HALF_WIDTH = 0.25f;
constexpr float MARKER_BASE_OFFSET = 0.025f;
constexpr float MARKER_HEIGHT = 0.3f;

PhVector3f transformPoint(const PhMatrix4f &matrix, const PhVector3f &point) {
  const PhVector4f transformed(
      matrix * PhVector4f(point.x(), point.y(), point.z(), 1.0f));
  return {transformed.x(), transformed.y(), transformed.z()};
}

PhVector3f worldAxis(const PhMatrix4f &matrix, int column) {
  return PhVector3f(matrix(0, column), matrix(1, column), matrix(2, column))
      .normalized();
}

} // namespace

bool phBuildCameraVisualization(const PhCameraComponent3d &camera,
                                PhCameraVisualization &visualization) {
  if (!camera.getNode())
    return false;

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
  const PhVector3f right = worldAxis(world, 0);
  const PhVector3f up = worldAxis(world, 1);
  visualization.marker = {
      topCenter + right * MARKER_HALF_WIDTH + up * MARKER_BASE_OFFSET,
      topCenter + up * MARKER_HEIGHT,
      topCenter - right * MARKER_HALF_WIDTH + up * MARKER_BASE_OFFSET,
  };
  return true;
}
