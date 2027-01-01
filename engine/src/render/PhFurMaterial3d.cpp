#include "render/PhFurMaterial3d.hpp"

#include "core/PhByteArray.hpp"
#include "gpu/PhGpuCommandBuffer.hpp"
#include "render/PhShadingMode.hpp"

#include <algorithm>

namespace {

// fur.frag.hlsl's (std140).
struct LookBlock {
  float cameraPos[4];
  float rootColor[4];
  float tipColor[4];
  float looks[4];
  float sheen[4];
  float thick[4];
  float depthCorner[4];
  float depthSize[4];
};
static_assert(sizeof(LookBlock) == 128);

void put(float (&to)[4], const PhColor &color, float last) {
  to[0] = color.r;
  to[1] = color.g;
  to[2] = color.b;
  to[3] = last;
}

template <typename T> PhByteArray bytesOf(const T &value) {
  return PhByteArray(reinterpret_cast<const uint8_t *>(&value), sizeof(value));
}

} // namespace

PhFurMaterial3d::PhFurMaterial3d() { setDoubleSided(true); }

void PhFurMaterial3d::bindVertexParameters(PhGpuCommandBuffer &commands,
                                           const PhMaterialRenderContext &) {
  commands.pushVertexUniformData(1, bytesOf(fur->blockOf(view)));
  fur->bindStrands(commands);
}

void PhFurMaterial3d::bindParameters(PhGpuCommandBuffer &commands,
                                     const PhMaterialRenderContext &context) {
  LookBlock block{};
  for (int i = 0; i < 3; ++i)
    block.cameraPos[i] = context.cameraPosition[i];
  // Every surface is of the same grey there.
  const bool isPlain = context.shadingMode == PhShadingMode::Solid;
  const PhColor grey(0.58f, 0.58f, 0.58f, 1.0f);
  put(block.rootColor, isPlain ? grey : look.rootColor, 0.0f);
  put(block.tipColor, isPlain ? grey : look.tipColor,
      std::clamp(look.tipStart, 0.0f, 1.0f));
  block.looks[0] = look.roughness;
  block.looks[1] = look.roughnessAround;
  block.looks[2] = look.ior;
  block.looks[3] = 0.5f + look.cuticleAngle / 180.0f;
  put(block.sheen, isPlain ? PhColor(1.0f, 1.0f, 1.0f, 1.0f) : look.sheen,
      isPlain ? 1.0f : 0.0f);
  block.thick[0] = fur->thickness(view.width * 0.5f * (1.0f + view.tip));
  block.thick[1] = fur->height();
  block.thick[2] = std::clamp(look.scatter, 0.0f, 1.0f);
  const PhFur::Depths depths = fur->depths();
  for (int i = 0; i < 3; ++i) {
    block.depthCorner[i] = depths.corner[i];
    block.depthSize[i] = depths.size[i];
  }
  // A strand is not as wide as it is seen from where it goes across.
  block.depthCorner[3] = 0.8f * view.width * 0.5f * (1.0f + view.tip);
  block.depthSize[3] = depths.isThere ? 1.0f : 0.0f;
  if (depths.ahead) {
    commands.bindFragmentSampler(0, *depths.ahead, *depths.sampler);
    commands.bindFragmentSampler(1, *depths.behind, *depths.sampler);
  }
  commands.pushFragmentUniformData(0, bytesOf(block));
}
