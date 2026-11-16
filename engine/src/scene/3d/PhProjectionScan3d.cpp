#include "scene/3d/PhProjectionScan3d.hpp"

#include "render/PhEnvironmentMap.hpp"
#include "scene/3d/PhNode3d.hpp"
#include "scene/3d/PhScene3d.hpp"
#include "scene/3d/components/PhCameraComponent3d.hpp"
#include "scene/3d/components/PhPanoramicCameraComponent3d.hpp"

#include <algorithm>
#include <cmath>

namespace {

constexpr float kFarthest = 100000.0f;

PhVector3f rotated(const PhMatrix4f &world, const PhVector3f &direction) {
  const PhVector4f turned(
      world * PhVector4f(direction.x(), direction.y(), direction.z(), 0.0f));
  return PhVector3f(turned.x(), turned.y(), turned.z());
}

} // namespace

PhScanTrace phTraceScan(PhScene3d &scene, const PhNode3d &camera,
                        const PhProjectionSamples &samples, size_t most) {
  PhScanTrace trace;
  if (!samples.isValid()) {
    trace.error = "there is no scan";
    return trace;
  }
  auto *lens = camera.getComponent<PhCameraComponent3d>();
  auto *panoramic = camera.getComponent<PhPanoramicCameraComponent3d>();
  if (!lens && !panoramic) {
    trace.error = "the scan's node has no Camera or Panoramic Camera on it";
    return trace;
  }
  PhCameraIntrinsics intrinsics;
  PhMatrix4f eye = camera.getWorldMatrix();
  if (lens) {
    intrinsics = lens->getIntrinsics();
    if (!intrinsics.isValid()) {
      trace.error = "the scan's camera has no lens";
      return trace;
    }
    intrinsics = intrinsics.filling(samples.width, samples.height);
    eye = lens->getEyeMatrix();
  }
  const PhVector3f origin(eye(0, 3), eye(1, 3), eye(2, 3));

  size_t known = 0;
  for (size_t i = 0; i < samples.values.size(); i += 2)
    known += samples.values[i] >= 0.0f ? 1 : 0;
  const int stride = std::max(
      1, static_cast<int>(std::ceil(std::sqrt(static_cast<double>(known) /
                                              static_cast<double>(most)))));

  for (int row = 0; row < samples.rows(); row += stride)
    for (int column = 0; column < samples.columns(); column += stride) {
      const float *value =
          samples.values.data() +
          (static_cast<size_t>(row) * samples.columns() + column) * 2;
      if (value[0] < 0.0f)
        continue;
      const float x = static_cast<float>(column * samples.spacing);
      const float y = static_cast<float>(row * samples.spacing);
      PhVector3f direction;
      if (lens) {
        // Optical is y down; a node has y up (phSensorOpticalToScene).
        const PhVector3f ray = intrinsics.deproject(x, y, 1.0f);
        direction = rotated(eye, PhVector3f(ray.x(), -ray.y(), ray.z()));
      } else {
        // Pixel centres, across a picture that wraps around.
        const PhVector2f uv((x + 0.5f) / static_cast<float>(samples.width),
                            (y + 0.5f) / static_cast<float>(samples.height));
        PhVector3f inNode;
        if (!phEnvUvToDirection(uv, panoramic->getLayout(), inNode))
          continue;
        direction = rotated(eye, inNode);
      }
      ++trace.rays;
      const PhScene3d::RayHit hit = scene.castRay(origin, direction, kFarthest);
      if (hit.node)
        trace.hits.push_back(
            {hit.point, PhVector2f(value[0], value[1]), hit.uv});
    }
  return trace;
}
