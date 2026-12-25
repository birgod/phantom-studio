#pragma once

#include <array>
#include <cstdint>

class PhGpuTexture;

// The air of a PhVolumeSolver as it is now, for what goes along with it. Not
// there without a texture; the texture is another one after each prepare().
struct PhVolumeFlow {
  PhGpuTexture *texture = nullptr; // PhVolumeSolver::flow()
  std::array<uint32_t, 3> cells{};
  float cell = 0.0f; // metres
  bool operator==(const PhVolumeFlow &) const = default;
};
