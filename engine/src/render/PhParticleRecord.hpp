#pragma once

#include "math/PhMatrix.hpp"
#include "reflection/PhApi.hpp"
#include "render/PhParticleSystem.hpp"

#include <cstdint>
#include <optional>
#include <span>
#include <vector>

// A PhParticleSystem::State as whole numbers of which most are near what they
// were a frame before, for a file: 15 micrometres, 1 mm a second and a quarter
// of a millisecond are the least that is told apart.
struct PH_API PhParticleRecord {
  // Of 32-bit numbers, to an element: a particle, or what comes before them.
  static constexpr uint32_t Stride = 12;

  // With `matrix`, seen from where that goes to.
  static std::vector<uint8_t> pack(const PhParticleSystem::State &state,
                                   const PhMatrix4f *matrix = nullptr);
  // Nothing when it is none.
  static std::optional<PhParticleSystem::State>
  unpack(std::span<const uint8_t> bytes, const PhMatrix4f *matrix = nullptr);
};
