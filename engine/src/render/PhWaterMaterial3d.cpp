#include "render/PhWaterMaterial3d.hpp"

#include "gpu/PhGpuCommandBuffer.hpp"
#include "gpu/PhGpuSampler.hpp"
#include "gpu/PhGpuTexture.hpp"
#include "render/PhSceneColor.hpp"
#include "render/PhSceneDepth.hpp"
#include "render/PhWaterRipples.hpp"
#include "render/PhWaterStages.hpp"
#include "render/PhWaterWaves.hpp"

#include <algorithm>
#include <array>

#include <Eigen/Dense>

namespace {

// water.frag.hlsl's (std140).
struct WaterBlock {
  float cameraPos[4];
  float waterColor[4];
  float foamColor[4];
  float looks[4];
  float tiles[4];
  float sizes[4];
  float normals[3][4];
  float behindRows[4][4];
  float behindArea[4];
};
static_assert(sizeof(WaterBlock) == 224);

void put(float (&to)[4], const PhColor &color, float last) {
  to[0] = color.r;
  to[1] = color.g;
  to[2] = color.b;
  to[3] = last;
}

} // namespace

PhWaterMaterial3d::PhWaterMaterial3d() { setDoubleSided(true); }

void PhWaterMaterial3d::bindParameters(PhGpuCommandBuffer &commands,
                                       const PhMaterialRenderContext &context) {
  WaterBlock block{};
  const PhWaterStages *stages = PhWaterStages::get();
  PhGpuTexture *const shown = ripples && stages ? ripples->shown() : nullptr;
  if (shown)
    commands.bindFragmentSampler(0, *shown, stages->ending());
  else
    bindTexture(commands, 0, nullptr);
  const bool hasWaves = waves && stages && waves->slope(0);
  for (uint32_t i = 0; i < PhWaterWaves::Tiles; ++i)
    if (hasWaves)
      commands.bindFragmentSampler(1 + i, *waves->slope(i),
                                   stages->repeating());
    else
      bindTexture(commands, 1 + i, nullptr);
  auto *const colorSampler = PhSceneColor::sampler();
  auto *const depthSampler = PhSceneDepth::sampler();
  const bool isThere = context.sceneColor && context.sceneDepth &&
                       colorSampler && depthSampler &&
                       context.spotRows(block.behindRows);
  if (isThere) {
    commands.bindFragmentSampler(4, *context.sceneColor, *colorSampler);
    commands.bindFragmentSampler(5, *context.sceneDepth, *depthSampler);
    std::ranges::copy_n(context.viewport.data(), 4, block.behindArea);
  } else {
    bindTexture(commands, 4, nullptr);
    bindTexture(commands, 5, nullptr);
  }

  for (int i = 0; i < 3; ++i)
    block.cameraPos[i] = context.cameraPosition[i];
  block.cameraPos[3] = context.facing();
  put(block.waterColor, look.color, look.clarity);
  put(block.foamColor, look.foamColor, look.foam);
  block.looks[0] = look.roughness;
  block.looks[1] = 1.333f;
  block.looks[2] = look.refraction;
  block.looks[3] = isThere ? 1.0f : 0.0f;
  if (hasWaves)
    std::ranges::copy(waves->sides(), block.tiles);
  block.tiles[3] = hasWaves ? 1.0f : 0.0f;
  block.sizes[0] = size.x();
  block.sizes[1] = size.y();
  block.sizes[2] = shown ? 1.0f : 0.0f;
  block.sizes[3] = look.shoreFoam;
  const Eigen::Matrix3f normals =
      context.modelMatrix.toEigen().topLeftCorner<3, 3>().inverse().transpose();
  for (int row = 0; row < 3; ++row)
    for (int column = 0; column < 3; ++column)
      block.normals[row][column] = normals(row, column);
  commands.pushFragmentUniformData(0, PhWaterStages::bytesOf(block));
}
