#include "render/PhLighting3d.hpp"

#include "math/PhCubeFace.hpp"
#include "math/PhProjection3d.hpp"
#include "math/PhQuaternion.hpp"
#include "math/PhTransform.hpp"
#include "render/PhLightBuffer.hpp"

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
    if (env->isRoom) {
      for (int row = 0; row < 3; ++row)
        for (int column = 0; column < 4; ++column)
          out.environmentRoom[row][column] = env->toBox(row, column);
      out.environmentRoom[3][0] = env->takenAt.x();
      out.environmentRoom[3][1] = env->takenAt.y();
      out.environmentRoom[3][2] = env->takenAt.z();
      out.environmentRoom[3][3] = 1.0f;
    }
  }

  // Those the GPU knows nothing of are not there.
  const size_t count =
      lighting->lightBuffer
          ? std::min(lighting->lights.size(), PhFrameLighting::MaxLights)
          : 0;
  out.count[0] = static_cast<int32_t>(count);
  out.count[1] = static_cast<int32_t>((count + 31) / 32);
  out.count[2] = static_cast<int32_t>(count * sizeof(PhPackedLight));
  for (size_t i = 0; i < count; ++i) {
    const uint32_t bit = lighting->reaching[i / 32] & (1u << (i % 32));
    out.reaching[i / 128][i / 32 % 4] |= bit;
    if (bit != 0 && lighting->lights[i].kind == PhLightKind::Decal)
      out.gridDepths[2] = 1.0f;
  }
  if (const PhLightGridView &grid = lighting->grid; grid.isThere) {
    out.count[3] = 1;
    std::memcpy(out.gridRows, grid.rows, sizeof(out.gridRows));
    out.gridDepths[0] = grid.depthScale;
    out.gridDepths[1] = grid.depthOffset;
  }

  if (const PhOcclusionRenderData *occlusion = lighting->occlusion;
      occlusion && occlusion->texture && occlusion->sampler) {
    constexpr int kRows[] = {0, 1, 3};
    for (int row = 0; row < 3; ++row)
      for (int column = 0; column < 4; ++column)
        out.occlusionView[row][column] =
            occlusion->viewProjection(kRows[row], column);
    const PhVector3f &ahead = occlusion->ahead;
    out.occlusionView[3][0] = ahead.x();
    out.occlusionView[3][1] = ahead.y();
    out.occlusionView[3][2] = ahead.z();
    out.occlusionView[3][3] = -ahead.dot(occlusion->eye);
    out.occlusionParams[0] = static_cast<float>(occlusion->width);
    out.occlusionParams[1] = static_cast<float>(occlusion->height);
    out.occlusionParams[2] = occlusion->radius;
    out.occlusionParams[3] = occlusion->direct;
    if (occlusion->mirrors)
      out.mirrorParams[0] = occlusion->bounces ? 4.0f : 2.0f;
    else
      out.mirrorParams[0] = occlusion->bounces ? 3.0f : 0.0f;
    out.mirrorParams[1] = occlusion->occludes ? 1.0f : 0.0f;
    out.mirrorParams[2] = static_cast<float>(occlusion->firstRow);
  }
  if (lighting->drawsGiven)
    out.mirrorParams[3] = 1.0f;
  if (lighting->drawsSeen)
    out.mirrorParams[0] = 1.0f;

  out.shadowParams[0] = lighting->shadowTexelSize;
  out.shadowParams[1] = static_cast<float>(lighting->shadowTilesPerSide);
  out.shadowParams[2] = lighting->receivesShadows ? 0.0f : 1.0f;
}

bool phIsAreaLight(PhLightKind kind) {
  return kind == PhLightKind::Rectangle || kind == PhLightKind::Disk;
}

float phLightArea(const PhLightRenderData &light) {
  if (!phIsAreaLight(light.kind))
    return 0.0f;
  const float quarter = light.halfAcross.cross(light.halfUp).norm();
  return quarter *
         (light.kind == PhLightKind::Disk ? std::numbers::pi_v<float> : 4.0f);
}

float phLightRim(const PhLightRenderData &light) {
  if (!phIsAreaLight(light.kind))
    return 0.0f;
  const float across = light.halfAcross.norm();
  const float up = light.halfUp.norm();
  return light.kind == PhLightKind::Disk ? std::max(across, up)
                                         : std::hypot(across, up);
}

// Where a light looks from, and how far, expressed as world -> clip.
//
// A spot has a position and a cone, so it projects like a camera. A directional
// light has neither: it is a direction and nothing else, so its projection is
// fitted around whatever the scene contains -- there is no other quantity in
// the problem to derive one from.
void phPointShadowFaceBasis(uint32_t face, PhVector3f &tangent,
                            PhVector3f &bitangent, PhVector3f &normal) {
  PhCubeFace::basis(face, tangent, bitangent, normal);
}

bool phPointLightViewProjection(const PhLightRenderData &light, uint32_t face,
                                PhMatrix4f &out) {
  if (light.kind != PhLightKind::Point && !phIsAreaLight(light.kind))
    return false;
  // As far as phAllRoundReach in lighting.hlsli.
  const float farPlane = std::max(light.range + phLightRim(light), 0.01f);
  out = PhCubeFace::viewProjection(face, light.position,
                                   phPointShadowNear(farPlane), farPlane);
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
    out = projection.matrix() * viewFrom(center - forward * (radius * 2.0f));
    return true;
  }

  if (light.kind == PhLightKind::Spot) {
    const float farPlane = std::max(light.range, 0.01f);
    // Past the cone by the edge the shading blurs over, and no more: by its
    // angle, a wide one would be a speck in the middle of its map.
    const float cosine = std::clamp(light.cosOuter, 1e-3f, 1.0f);
    const float edge = std::sqrt(1.0f - cosine * cosine) / cosine * 1.02f;
    const float fovDegrees = std::max(
        1.0f, 2.0f * std::atan(edge) * (180.0f / std::numbers::pi_v<float>));
    projection.setPerspective(fovDegrees, 1.0f, farPlane * 0.005f, farPlane);
    out = projection.matrix() * viewFrom(light.position);
    return true;
  }

  // A point light and one with a size have six maps rather than one; the caller
  // asks for them by face through phPointLightViewProjection.
  return false;
}

PhProjectorLensBend phProjectorLensBend(const PhCameraIntrinsics &lens,
                                        PhMatrix4f &overscan) {
  overscan = PhMatrix4f::Identity();
  PhProjectorLensBend bend;
  if (!lens.isValid() || !lens.hasDistortion() ||
      lens.distortion != PhLensDistortion::BrownConrady)
    return bend;
  const PhIdealFrame straight = lens.straightFrame();
  const PhIdealFrame cover = lens.coverFrame();
  overscan = phOverscanMatrix(straight, cover);
  bend.bends = true;
  bend.frame[0] = cover.left;
  bend.frame[1] = cover.top;
  bend.frame[2] = cover.width();
  bend.frame[3] = cover.height();
  const float w = static_cast<float>(lens.width);
  const float h = static_cast<float>(lens.height);
  bend.pixel[0] = lens.fx / w;
  bend.pixel[1] = lens.fy / h;
  bend.pixel[2] = (lens.cx + 0.5f) / w;
  bend.pixel[3] = (lens.cy + 0.5f) / h;
  std::copy(lens.coeffs.begin(), lens.coeffs.end(), bend.coeffs);
  return bend;
}
