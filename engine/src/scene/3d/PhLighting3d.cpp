#include "PhLighting3d.hpp"
#include <algorithm>
#include <cstring>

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
}
