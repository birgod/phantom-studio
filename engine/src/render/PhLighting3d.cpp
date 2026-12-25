#include "render/PhLighting3d.hpp"

#include "math/PhCubeFace.hpp"
#include "math/PhProjection3d.hpp"
#include "math/PhQuaternion.hpp"
#include "math/PhTransform.hpp"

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
    out.spot[i][2] = static_cast<float>(light.cookieLayout);

    std::memcpy(out.frustum[i], light.frustum.data(), sizeof(out.frustum[i]));

    if (phIsAreaLight(light.kind)) {
      // What each point of it sends: from afar they add up to the intensity.
      out.colorIntensity[i][3] /= std::max(phLightArea(light), 1e-8f);
      out.spot[i][0] = light.twoSided ? 1.0f : 0.0f;
      out.spot[i][1] = phLightRim(light);
      std::copy_n(light.halfAcross.data(), 3, out.frustum[i]);
      std::copy_n(light.halfUp.data(), 3, out.frustum[i] + 4);
    }

    if (light.hasCookie) {
      out.cookieTile[i][0] = light.cookieTile.x();
      out.cookieTile[i][1] = light.cookieTile.y();
      out.cookieTile[i][2] = light.cookieTile.z();
      out.cookieTile[i][3] = light.cookieLinear ? 2.0f : 1.0f;
    }

    if (light.lensBend.bends) {
      std::memcpy(out.bendFrame[i], light.lensBend.frame,
                  sizeof(out.bendFrame[i]));
      std::memcpy(out.bendPixel[i], light.lensBend.pixel,
                  sizeof(out.bendPixel[i]));
      std::memcpy(out.bendRadial[i], light.lensBend.coeffs,
                  sizeof(out.bendRadial[i]));
      std::memcpy(out.bendRational[i], light.lensBend.coeffs + 4,
                  sizeof(out.bendRational[i]));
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
  }

  out.shadowParams[0] = lighting->shadowTexelSize;
  out.shadowParams[1] = static_cast<float>(lighting->shadowTilesPerSide);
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
