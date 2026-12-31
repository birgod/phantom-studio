#include "render/PhSolidFieldBaker.hpp"

#include "PhEngine.hpp"
#include "core/PhShowClock.hpp"
#include "gpu/PhGpuBuffer.hpp"
#include "gpu/PhGpuCommandBuffer.hpp"
#include "gpu/PhGpuDevice.hpp"
#include "gpu/PhGpuServer.hpp"
#include "render/PhDistanceField.hpp"
#include "render/PhSolidSurface3d.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <utility>
#include <vector>

namespace {

// As a mesh's (PhDistanceField::bake).
constexpr float kCells = 64.0f * 64.0f * 64.0f;
constexpr float kLongest = 120.0f;
constexpr int kMargin = 2;

PhSolidSurface3d::Grid gridOf(const PhSolidSurface3d &surface,
                              const PhVector3f &scale, int cells) {
  const Eigen::Vector3f size =
      surface.place.size.toEigen().cwiseProduct(scale.toEigen());
  PhSolidSurface3d::Grid grid;
  grid.scale = scale;
  grid.cell = cells > 0 ? size.maxCoeff() / static_cast<float>(cells)
                        : std::max(size.maxCoeff() / kLongest,
                                   std::cbrt(size.prod() / kCells));
  for (int axis = 0; axis < 3; ++axis) {
    const float along =
        std::ceil(size[axis] / grid.cell - 1e-3f) + 2.0f * kMargin;
    grid.corners[size_t(axis)] = static_cast<uint32_t>(along) + 1;
    grid.origin[axis] = -0.5f * along * grid.cell;
  }
  return grid;
}

} // namespace

PhSolidFieldBaker::PhSolidFieldBaker() = default;
PhSolidFieldBaker::~PhSolidFieldBaker() = default;

bool PhSolidFieldBaker::start(const PhSolidSurface3d &surface,
                              const PhSolidSurface3d::Grid &grid, double time,
                              uint64_t signature) {
  auto *server = PhEngine::instance().findSubsystem<PhGpuServer>();
  PhGpuDevice *const device = server ? server->device() : nullptr;
  if (!device)
    return false;
  if (!(grid.cell > 0.0f) || !std::isfinite(grid.cell))
    return false;
  const size_t count =
      size_t{grid.corners[0]} * grid.corners[1] * grid.corners[2];
  const auto bytes = static_cast<uint32_t>(count * sizeof(float));
  if (!_buffer || _buffer->size() < bytes) {
    auto made = device->newBuffer();
    made->setType(PhGpuBufferType::Storage);
    made->setSize(bytes);
    if (!made->create())
      return false;
    _buffer = std::move(made);
  }
  const auto commands = device->acquireCommandBuffer();
  if (!commands || !surface.measure(*device, *commands, grid, time, *_buffer) ||
      !commands->submit(false) || !_buffer->startRead(bytes))
    return false;
  _making = std::make_shared<PhDistanceField>();
  _making->origin = grid.origin;
  _making->cell = grid.cell;
  _making->corners = grid.corners;
  _making->values.resize(count);
  _making->isSolid = true;
  _makingOf = signature;
  return true;
}

void PhSolidFieldBaker::update() {
  std::vector<uint8_t> read;
  if (!_making || !_buffer->takeRead(read))
    return;
  const auto made = std::exchange(_making, nullptr);
  const size_t bytes = made->values.size() * sizeof(float);
  if (read.size() < bytes)
    return;
  std::memcpy(made->values.data(), read.data(), bytes);
  _field = made;
  _made = _makingOf;
}

void PhSolidFieldBaker::finish() {
  if (!_making)
    return;
  // The GPU is through with it after this, and with what was asked before.
  std::vector<uint8_t> all;
  _buffer->read(all);
  update();
}

std::shared_ptr<const PhDistanceField>
PhSolidFieldBaker::of(const PhSolidSurface3d &surface, const PhVector3f &scale,
                      double time, int cells) {
  update();
  const PhSolidSurface3d::Grid grid = gridOf(surface, scale, cells);
  const uint64_t signature = surface.gridSignature(grid, time);
  if (signature == 0) {
    _field.reset();
    _made = 0;
    return nullptr;
  }
  if (signature == _made)
    return _field;
  const bool waits = PhShowClock::isDriven();
  if (waits)
    finish();
  // One at a time: a shape that changes with every frame would otherwise have
  // ever more of them under way.
  if (!_making && signature != _made &&
      !start(surface, grid, time, signature)) {
    // Nor again while nothing about it is another.
    _field.reset();
    _made = signature;
  }
  if (waits)
    finish();
  return _field;
}
