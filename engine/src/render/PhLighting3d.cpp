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

PhColor phColorOfTemperature(float kelvin) {
  // The Planckian locus as Kim et al. (2002) have it, in CIE x and y.
  const double t = std::clamp(static_cast<double>(kelvin), 1667.0, 25000.0);
  const double t2 = t * t, t3 = t2 * t;
  const double x =
      t <= 4000.0
          ? -0.2661239e9 / t3 - 0.2343589e6 / t2 + 0.8776956e3 / t + 0.179910
          : -3.0258469e9 / t3 + 2.1070379e6 / t2 + 0.2226347e3 / t + 0.240390;
  const double x2 = x * x, x3 = x2 * x;
  const double y =
      t <= 2222.0
          ? -1.1063814 * x3 - 1.34811020 * x2 + 2.18555832 * x - 0.20219683
      : t <= 4000.0
          ? -0.9549476 * x3 - 1.37418593 * x2 + 2.09137015 * x - 0.16748867
          : 3.0817580 * x3 - 5.87338670 * x2 + 3.75112997 * x - 0.37001483;
  const double X = x / y, Z = (1.0 - x - y) / y;
  // Redder than sRGB reaches, the blue would be below nothing.
  const double r = std::max(3.2404542 * X - 1.5371385 - 0.4985314 * Z, 0.0);
  const double g = std::max(-0.9692660 * X + 1.8760108 + 0.0415560 * Z, 0.0);
  const double b = std::max(0.0556434 * X - 0.2040259 + 1.0572252 * Z, 0.0);
  const double bright = 0.2126 * r + 0.7152 * g + 0.0722 * b;
  return {static_cast<float>(r / bright), static_cast<float>(g / bright),
          static_cast<float>(b / bright), 1.0f};
}

float phConeSpread(float cosInner, float cosOuter) {
  // All of it within the inner angle, and a third of the rest: the shader fades
  // by the square of the cosine's way between the two.
  return 2.0f * std::numbers::pi_v<float> *
         (1.0f - cosInner + (cosInner - cosOuter) / 3.0f);
}

void phPackLighting(const PhFrameLighting *lighting, PhLightUniformBlock &out) {
  std::memset(&out, 0, sizeof(out));
  if (!lighting)
    return;

  out.ambient[0] = lighting->ambient.r;
  out.ambient[1] = lighting->ambient.g;
  out.ambient[2] = lighting->ambient.b;
  out.ambient[3] = lighting->occludesByMaterial ? 1.0f : 0.0f;
  // A pixel's filter half a pixel wide, squared (phSteady).
  out.environmentTint[3] =
      0.25f * std::clamp(lighting->steadiesHighlights, 0.0f, 1.0f);

  if (const auto *env = lighting->environment) {
    out.environment[0] = env->lightingIntensity;
    out.environment[1] = env->rotation;
    out.environment[2] = static_cast<float>(env->reflectionMipCount);
    out.environment[3] = 1.0f;
    out.environmentTint[0] = env->tint.r * env->intensity;
    out.environmentTint[1] = env->tint.g * env->intensity;
    out.environmentTint[2] = env->tint.b * env->intensity;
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
    if (occlusion->occludes)
      out.shadowParams[2] = static_cast<float>(occlusion->contactLight + 1);
  }
  if (lighting->drawsGiven)
    out.mirrorParams[3] = 1.0f;
  if (lighting->drawsSeen)
    out.mirrorParams[0] = 1.0f;

  out.shadowParams[0] = lighting->shadowTexelSize;
  out.shadowParams[1] = std::clamp(lighting->shadowStrength, 0.0f, 1.0f);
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

PhShadowCascades phShadowCascades(const PhMatrix4f &whole,
                                  const PhMatrix4f &viewProjection, int count,
                                  float distance, int size,
                                  std::vector<PhMatrix4f> &views) {
  views.clear();
  PhShadowCascades out;
  out.count = std::clamp(count, 1, PhShadowCascades::Most);
  const Eigen::Matrix4f &all = whole.toEigen();
  const auto put = [&](int k, const PhVector3f &part) {
    out.parts[static_cast<size_t>(k)] = part;
    Eigen::Matrix4f view = all;
    view.row(0) = all.row(0) * part.z() + part.x() * all.row(3);
    view.row(1) = all.row(1) * part.z() + part.y() * all.row(3);
    views.push_back(PhMatrix4f(view));
  };

  // The corners of what is seen, near and far.
  std::array<Eigen::Vector3f, 4> near, far;
  const Eigen::Matrix4d back =
      viewProjection.toEigen().cast<double>().inverse();
  bool isKnown = back.allFinite();
  for (size_t i = 0; i < 4 && isKnown; ++i) {
    const double x = i == 0 || i == 3 ? -1.0 : 1.0;
    const double y = i < 2 ? -1.0 : 1.0;
    const Eigen::Vector4d a = back * Eigen::Vector4d(x, y, 0.0, 1.0);
    const Eigen::Vector4d b = back * Eigen::Vector4d(x, y, 1.0, 1.0);
    near[i] = (a.head<3>() / a.w()).cast<float>();
    far[i] = (b.head<3>() / b.w()).cast<float>();
    isKnown = near[i].allFinite() && far[i].allFinite();
  }
  Eigen::Vector3f ahead = Eigen::Vector3f::Zero();
  float deep = 0.0f;
  if (isKnown) {
    ahead = (near[1] - near[0]).cross(near[3] - near[0]).normalized();
    deep = std::abs(ahead.dot(far[0] - near[0]));
  }
  // Seen from nowhere: all of the scene in one.
  if (!(deep > 0.0f)) {
    out.count = 1;
    put(0, PhVector3f(0.0f, 0.0f, 1.0f));
    return out;
  }

  // How far off the near side is, by how much wider the far one is.
  const float narrow = (near[1] - near[0]).norm();
  const float wide = (far[1] - far[0]).norm();
  const float start =
      wide > narrow * 1.0001f ? deep * narrow / (wide - narrow) : 0.0f;
  const float end = std::clamp(distance, start + deep * 1e-4f, start + deep);
  const Eigen::Vector3f right = all.row(0).head<3>().transpose();
  const Eigen::Vector3f up = all.row(1).head<3>().transpose();
  const float perMetre = right.norm();

  float from = start;
  for (int k = 0; k < out.count; ++k) {
    // Between slices as thick as each other and ones each so many times as
    // thick as the last.
    const float part =
        static_cast<float>(k + 1) / static_cast<float>(out.count);
    const float least = std::max(start, end * 0.005f);
    const float to = k + 1 == out.count
                         ? end
                         : std::lerp(start + (end - start) * part,
                                     least * std::pow(end / least, part), 0.8f);
    Eigen::Vector3f middle = Eigen::Vector3f::Zero();
    std::array<Eigen::Vector3f, 8> corners;
    for (size_t i = 0; i < 4; ++i) {
      const Eigen::Vector3f way = (far[i] - near[i]) / deep;
      corners[i] = near[i] + way * (from - start);
      corners[i + 4] = near[i] + way * (to - start);
    }
    // The ball through all of them: on the line between the middles of the two
    // sides, as far along as makes both rims as far off, or on the far side if
    // that is beyond it.
    const Eigen::Vector3f first = (corners[0] + corners[2]) * 0.5f;
    const Eigen::Vector3f last = (corners[4] + corners[6]) * 0.5f;
    const float apart = (last - first).norm();
    const float rim = (corners[0] - first).squaredNorm();
    const float farRim = (corners[4] - last).squaredNorm();
    const float along = std::clamp(
        apart > 0.0f ? 0.5f + (farRim - rim) / (2.0f * apart * apart) : 0.5f,
        0.0f, 1.0f);
    middle = first + (last - first) * along;
    float radius = 0.0f;
    for (const Eigen::Vector3f &corner : corners)
      radius = std::max(radius, (corner - middle).norm());
    // The same for the same lens wherever it is, and room for the filter.
    radius = std::exp2(std::ceil(std::log2(radius * 1.02f) * 64.0f) / 64.0f);

    // By whole pixels from where the world begins, whatever is in the scene.
    const float pixel = 2.0f * radius / static_cast<float>(std::max(size, 1));
    const auto settled = [&](const Eigen::Vector3f &way) {
      return std::round(way.dot(middle) / perMetre / pixel) * pixel * perMetre;
    };
    const float scale = 1.0f / (radius * perMetre);
    put(k, PhVector3f(-(settled(right) + all(0, 3)) * scale,
                      -(settled(up) + all(1, 3)) * scale, scale));
    from = to;
  }
  return out;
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
