#include "PhLighting3d.hpp"
#include "PhProjection3d.hpp"
#include "PhQuaternion.hpp"
#include "PhTransform.hpp"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <numbers>

void phPackLighting(const PhFrameLighting *lighting, PhLightUniformBlock &out) {
  std::memset(&out, 0, sizeof(out));
  if (!lighting)
    return;

  out.ambient[0] = lighting->ambient.r;
  out.ambient[1] = lighting->ambient.g;
  out.ambient[2] = lighting->ambient.b;
  out.ambient[3] = 1.0f;

  if (const auto *env = lighting->environment) {
    out.environment[0] = env->lightingIntensity;
    out.environment[1] = env->rotation;
    out.environment[2] = static_cast<float>(env->reflectionMipCount);
    out.environment[3] = 1.0f;
    out.environmentTint[0] = env->tint.r * env->intensity;
    out.environmentTint[1] = env->tint.g * env->intensity;
    out.environmentTint[2] = env->tint.b * env->intensity;
    out.environmentTint[3] = 1.0f;
  }

  const size_t count =
      std::min(lighting->lights.size(), PhFrameLighting::MaxLights);
  out.count[0] = static_cast<int32_t>(count);

  for (size_t i = 0; i < count; ++i) {
    const PhLightRenderData &light = lighting->lights[i];

    out.positionRange[i][0] = light.position.x();
    out.positionRange[i][1] = light.position.y();
    out.positionRange[i][2] = light.position.z();
    out.positionRange[i][3] = light.range;

    out.directionKind[i][0] = light.direction.x();
    out.directionKind[i][1] = light.direction.y();
    out.directionKind[i][2] = light.direction.z();
    out.directionKind[i][3] = static_cast<float>(light.kind);

    out.colorIntensity[i][0] = light.color.r;
    out.colorIntensity[i][1] = light.color.g;
    out.colorIntensity[i][2] = light.color.b;
    out.colorIntensity[i][3] = light.intensity;

    out.spot[i][0] = light.cosOuter;
    out.spot[i][1] = light.cosInner;

    std::memcpy(out.frustum[i], light.frustum.data(), sizeof(out.frustum[i]));

    if (light.hasCookie) {
      out.cookieTile[i][0] = light.cookieTile.x();
      out.cookieTile[i][1] = light.cookieTile.y();
      out.cookieTile[i][2] = light.cookieTile.z();
      out.cookieTile[i][3] = 1.0f;
    }

    if (light.castsShadows) {
      std::memcpy(out.shadowViewProjection[i],
                  light.shadowViewProjection.data(),
                  sizeof(out.shadowViewProjection[i]));
      out.shadowTile[i][0] = light.shadowTile.x();
      out.shadowTile[i][1] = light.shadowTile.y();
      out.shadowTile[i][2] = light.shadowTile.z();
      out.shadowTile[i][3] = 1.0f;
    }
  }

  out.shadowParams[0] = lighting->shadowTexelSize;
  out.shadowParams[1] = static_cast<float>(lighting->shadowTilesPerSide);
}

// Where a light looks from, and how far, expressed as world -> clip.
//
// A spot has a position and a cone, so it projects like a camera. A directional
// light has neither: it is a direction and nothing else, so its projection is
// fitted around whatever the scene contains -- there is no other quantity in
// the problem to derive one from.
void phPointShadowFaceBasis(uint32_t face, PhVector3f &tangent,
                            PhVector3f &bitangent, PhVector3f &normal) {
  // +X, -X, +Y, -Y, +Z, -Z. Each frame is right-handed with the view looking
  // along -normal, which is the convention the perspective matrix expects.
  static const PhVector3f normals[PH_POINT_SHADOW_FACES] = {
      {1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}};
  static const PhVector3f tangents[PH_POINT_SHADOW_FACES] = {
      {0, 0, -1}, {0, 0, 1}, {1, 0, 0}, {1, 0, 0}, {1, 0, 0}, {-1, 0, 0}};
  static const PhVector3f bitangents[PH_POINT_SHADOW_FACES] = {
      {0, 1, 0}, {0, 1, 0}, {0, 0, 1}, {0, 0, -1}, {0, 1, 0}, {0, 1, 0}};
  const uint32_t index = face % PH_POINT_SHADOW_FACES;
  tangent = tangents[index];
  bitangent = bitangents[index];
  normal = normals[index];
}

bool phPointLightViewProjection(const PhLightRenderData &light, uint32_t face,
                                PhMatrix4f &out) {
  if (light.kind != PhLightKind::Point)
    return false;

  PhVector3f tangent;
  PhVector3f bitangent;
  PhVector3f normal;
  phPointShadowFaceBasis(face, tangent, bitangent, normal);

  // Built from the basis rather than from a lookAt, so the frame is exactly the
  // one the shading reconstructs. Rows are the view axes; the view looks along
  // -normal, so the third row is -normal.
  PhMatrix4f view = PhMatrix4f::Identity();
  const PhVector3f rows[3] = {tangent, bitangent, -normal};
  for (int r = 0; r < 3; ++r) {
    view(r, 0) = rows[r].x();
    view(r, 1) = rows[r].y();
    view(r, 2) = rows[r].z();
    view(r, 3) = -rows[r].dot(light.position);
  }

  const float farPlane = std::max(light.range, 0.01f);
  PhProjection3d projection;
  projection.setPerspective(90.0f, 1.0f, phPointShadowNear(farPlane), farPlane);
  out = projection.getMatrix() * view;
  return true;
}

bool phLightViewProjection(const PhLightRenderData &light, const PhAABB &bounds,
                           PhMatrix4f &out) {
  if (light.kind == PhLightKind::Projector) {
    out = light.frustum;
    return true;
  }
  if (!bounds.isValid())
    return false;

  const PhVector3f center = (bounds.min + bounds.max) * 0.5f;
  const float radius = (bounds.max - bounds.min).norm() * 0.5f;
  if (radius <= 0.0f)
    return false;

  const PhVector3f forward = light.direction.normalized();
  // Any up that is not the direction itself; the choice only rolls the map.
  const PhVector3f up = std::abs(forward.y()) > 0.99f
                            ? PhVector3f(0.0f, 0.0f, 1.0f)
                            : PhVector3f(0.0f, 1.0f, 0.0f);

  // The light's world matrix, from which the engine's own view convention
  // follows. Building it the same way a camera node does is what keeps the
  // shadow lookup and the shading agreeing about which way the light faces.
  auto viewFrom = [&](const PhVector3f &eye) {
    PhTransformf transform;
    transform.setPosition(eye);
    transform.setRotation(PhQuaternionf::lookAt(forward, up));
    return PhProjection3d::getGpuViewMatrix(transform.toMatrix());
  };

  PhProjection3d projection;

  if (light.kind == PhLightKind::Directional) {
    // Stand off far enough to see the whole scene, and cover twice the radius
    // in each direction so nothing behind the centre is clipped away.
    projection.setOrthographic(-radius, radius, -radius, radius, 0.01f,
                               radius * 4.0f);
    out = projection.getMatrix() * viewFrom(center - forward * (radius * 2.0f));
    return true;
  }

  if (light.kind == PhLightKind::Spot) {
    const float farPlane = std::max(light.range, 0.01f);
    // The cone's full angle, widened a little so the map still covers the rim
    // the falloff lights.
    const float halfAngle = std::acos(std::clamp(light.cosOuter, -1.0f, 1.0f));
    const float fovDegrees = std::min(
        179.0f, 2.0f * halfAngle * (180.0f / std::numbers::pi_v<float>)*1.1f);
    projection.setPerspective(fovDegrees, 1.0f, farPlane * 0.005f, farPlane);
    out = projection.getMatrix() * viewFrom(light.position);
    return true;
  }

  // A point light has six maps rather than one; the caller asks for them by
  // face through phPointLightViewProjection.
  return false;
}
