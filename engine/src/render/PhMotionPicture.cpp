#include "render/PhMotionPicture.hpp"

#include "gpu/PhGpuCommandBuffer.hpp"
#include "gpu/PhGpuTexture.hpp"
#include "render/PhMeshMotion.hpp"
#include "render/PhScreenPasses.hpp"
#include "render/PhViewLines.hpp"

#include <Eigen/Dense>

// Where a point of the picture was before is
//   start * (x, y, 1) + metres * along * (x, y, 1)
// in clip space (PhViewLines).
bool phMotionPath(const PhViewMotion &motion, float start[3][4],
                  float along[3][4]) {
  const auto lines = phViewLines(motion.viewProjection, motion.eye);
  if (!lines)
    return false;
  const Eigen::Matrix4d before = motion.previous.toEigen().cast<double>();
  Eigen::Matrix3d point = lines->start; // in the world
  point.col(2) += motion.eye.toEigen().cast<double>();

  Eigen::Matrix<double, 3, 4> clip; // rows x, y, w
  clip << before.row(0), before.row(1), before.row(3);
  Eigen::Matrix3d from = clip.leftCols<3>() * point;
  from.col(2) += clip.col(3);
  const Eigen::Matrix3d to = clip.leftCols<3>() * lines->along;
  for (int row = 0; row < 3; ++row)
    for (int column = 0; column < 3; ++column) {
      start[row][column] = static_cast<float>(from(row, column));
      along[row][column] = static_cast<float>(to(row, column));
    }
  return true;
}

PhMotionPicture::PhMotionPicture() = default;
PhMotionPicture::~PhMotionPicture() = default;

PhGpuTexture *PhMotionPicture::render(PhGpuCommandBuffer &commands, int width,
                                      int height,
                                      const std::function<void()> &draw) {
  if (width <= 0 || height <= 0 ||
      !PhScreenPasses::ensure(_moved, PhMotionFormat, width, height) ||
      !PhScreenPasses::ensure(_depth, PhGpuTextureFormat::D32F, width, height))
    return nullptr;
  PhGpuColorTargetInfo color;
  color.texture = _moved.get();
  color.clear = true;
  color.clearColor = PhColor(0.0f, 0.0f, 0.0f, 0.0f);
  PhGpuDepthStencilTargetInfo depth;
  depth.texture = _depth.get();
  depth.clearDepthEnabled = true;
  depth.storeDepth = false;
  if (!commands.beginRenderPass(&color, 1, &depth))
    return nullptr;
  PhGpuViewport viewport;
  viewport.w = static_cast<float>(width);
  viewport.h = static_cast<float>(height);
  commands.setViewport(viewport);
  commands.setScissor(PhGpuScissor{0, 0, width, height});
  draw();
  commands.endRenderPass();
  return _moved.get();
}
