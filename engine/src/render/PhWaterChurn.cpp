#include "render/PhWaterChurn.hpp"

#include "gpu/PhGpuBuffer.hpp"
#include "gpu/PhGpuCommandBuffer.hpp"
#include "gpu/PhGpuComputePipeline.hpp"
#include "gpu/PhGpuDevice.hpp"
#include "gpu/PhGpuTexture.hpp"
#include "render/PhParticleSystem.hpp"
#include "render/PhWaterRipples.hpp"
#include "render/PhWaterStages.hpp"
#include "render/PhWaterWaves.hpp"

#include <algorithm>
#include <cmath>

namespace {

// Smaller ones would tell no more than the ripples do.
constexpr float kSmallest = 0.04f;

struct Uniform {
  uint32_t count[2]{};
  float size[2]{};
  float tiles[4]{};
  uint32_t cells[2]{};
  uint32_t hasWaves = 0;
  uint32_t hasRipples = 0;
  uint32_t number = 0;
  float now = 0.0f;
  float unused[2]{};
};
static_assert(sizeof(Uniform) == 64);

} // namespace

PhWaterChurn::PhWaterChurn() = default;
PhWaterChurn::~PhWaterChurn() = default;

std::array<uint32_t, 2> PhWaterChurn::cellsOf(const PhVector2f &size) {
  std::array<uint32_t, 2> cells{};
  for (int i = 0; i < 2; ++i)
    cells[size_t(i)] = std::clamp(
        uint32_t(std::ceil(std::clamp(size[i] / kSmallest, 1.0f, 1e6f))), 8u,
        MostCells);
  return cells;
}

bool PhWaterChurn::prepare(PhGpuCommandBuffer &commands, const PhVector2f &size,
                           const PhWaterWaves &waves,
                           const PhWaterRipples &ripples, double seconds) {
  const PhWaterStages *stages = PhWaterStages::get();
  PhGpuDevice *device = PhWaterStages::device();
  if (!stages || !device)
    return false;
  const auto cells = cellsOf(size);
  const uint32_t count = cells[0] * cells[1];
  if (_count != count || !_places || !_stirred || !_none) {
    const auto make = [&](size_t bytes) {
      return PhWaterStages::newBuffer(*device, bytes, PhGpuBufferType::Storage);
    };
    _places = make(size_t{count} * sizeof(PhParticleSystem::Particle));
    _stirred = make(size_t{count} * 4);
    _none = make(16);
    _count = count;
    if (!_places || !_stirred || !_none) {
      release();
      return false;
    }
  }
  const bool hasWaves = waves.isAny() && waves.shape(0);
  PhGpuTexture *const shown = ripples.shown();
  Uniform u;
  std::ranges::copy(cells, u.count);
  u.size[0] = size.x();
  u.size[1] = size.y();
  std::ranges::copy(waves.sides(), u.tiles);
  std::ranges::copy(ripples.grid().cells, u.cells);
  u.hasWaves = hasWaves;
  u.hasRipples = shown != nullptr;
  u.number = ++_looks;
  u.now = static_cast<float>(seconds);

  PhGpuBuffer *const written[] = {_places.get(), _stirred.get()};
  if (!commands.beginComputePass(written, true))
    return false;
  commands.bindComputePipeline((*stages)[PhWaterStages::Churn]);
  commands.bindComputeSampler(0, shown ? *shown : stages->none(),
                              stages->ending());
  for (uint32_t i = 0; i < PhWaterWaves::Tiles; ++i) {
    commands.bindComputeSampler(1 + i,
                                hasWaves ? *waves.shape(i) : stages->none(),
                                stages->repeating());
    commands.bindComputeSampler(4 + i,
                                hasWaves ? *waves.slope(i) : stages->none(),
                                stages->repeating());
  }
  PhGpuBuffer *const read[] = {shown ? ripples.cells() : _none.get(),
                               shown ? ripples.stirs() : _none.get()};
  commands.bindComputeStorageBuffers(0, read);
  commands.pushComputeUniformData(0, PhWaterStages::bytesOf(u));
  commands.dispatch(PhWaterStages::groups(cells[0], PhWaterStages::Square),
                    PhWaterStages::groups(cells[1], PhWaterStages::Square));
  commands.endComputePass();
  return true;
}

void PhWaterChurn::release() {
  _places.reset();
  _stirred.reset();
  _none.reset();
  _count = 0;
}
