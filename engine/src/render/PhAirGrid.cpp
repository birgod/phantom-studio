#include "render/PhAirGrid.hpp"

#include "PhEngine.hpp"
#include "gpu/PhGpuCommandBuffer.hpp"
#include "gpu/PhGpuDevice.hpp"
#include "gpu/PhGpuServer.hpp"
#include "gpu/PhGpuTexture.hpp"
#include "math/PhHalf.hpp"
#include "render/PhVolumeFlow.hpp"

#include <algorithm>
#include <cstring>
#include <utility>

PhVector3f PhAirGrid::at(const PhVector3f &position) const {
  std::array<uint32_t, 3> low{};
  std::array<float, 3> t{};
  for (int i = 0; i < 3; ++i) {
    const auto count = static_cast<float>(cells[i]);
    const float within = std::clamp(position[i] / cell + 0.5f * count - 0.5f,
                                    0.0f, count - 1.0f);
    low[i] =
        std::min(static_cast<uint32_t>(within), std::max(cells[i], 2u) - 2);
    t[i] = within - static_cast<float>(low[i]);
  }
  const auto side = [&](const std::array<uint32_t, 3> &at, int axis) {
    return phHalfToFloat(
        sides[at[0] + (cells[0] + 1) * (at[1] + size_t{cells[1] + 1} * at[2])]
             [axis]);
  };
  PhVector3f sum(0.0f, 0.0f, 0.0f);
  for (uint32_t corner = 0; corner < 8; ++corner) {
    std::array<uint32_t, 3> at{};
    float share = 1.0f;
    for (int i = 0; i < 3; ++i) {
      const bool isFar = corner >> i & 1;
      at[i] = std::min(low[i] + (isFar ? 1u : 0u), cells[i] - 1);
      share *= isFar ? t[i] : 1.0f - t[i];
    }
    if (share <= 0.0f)
      continue;
    // In the middle of the cell, from the middles of its two sides.
    for (int axis = 0; axis < 3; ++axis) {
      auto next = at;
      ++next[axis];
      sum[axis] += share * 0.5f * (side(at, axis) + side(next, axis));
    }
  }
  return sum;
}

void PhAirReader::read(const PhVolumeFlow &flow, bool waits) {
  auto *gpu = PhEngine::instance().findSubsystem<PhGpuServer>();
  PhGpuDevice *device = gpu ? gpu->device() : nullptr;
  if (!flow.texture || !device || !(flow.cell > 0.0f) ||
      std::ranges::any_of(flow.cells, [](uint32_t n) { return n == 0; })) {
    clear();
    return;
  }
  auto commands = device->acquireCommandBuffer();
  if (!commands)
    return;
  auto grid = std::make_shared<PhAirGrid>();
  grid->cells = flow.cells;
  grid->cell = flow.cell;
  grid->sides.resize(size_t{flow.cells[0] + 1} * (flow.cells[1] + 1) *
                     (flow.cells[2] + 1));
  const size_t bytes = grid->sides.size() * sizeof(grid->sides[0]);
  if (waits) {
    if (flow.texture->download(*commands, grid->sides.data()))
      _grid = std::move(grid);
    return;
  }
  const PhGpuTexture::Borrowed before =
      flow.texture->downloadBorrowed(*commands);
  if (!before.isValid())
    return;
  if (before.bytes == bytes) {
    std::memcpy(grid->sides.data(), before.pixels, bytes);
    _grid = std::move(grid);
  }
  flow.texture->releaseBorrowed(before.slot);
}
