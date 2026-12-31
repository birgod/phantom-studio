#include "render/PhParticleRecord.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>

namespace {

constexpr double kPerMetre = 65536.0;
constexpr double kPerSpeed = 1024.0;
constexpr double kPerSecond = 4096.0;
constexpr uint32_t kVersion = 1;
constexpr uint32_t kStride = PhParticleRecord::Stride;
constexpr size_t kTrailNumbers = PhParticleSystem::TrailPoints * 3;
static_assert(kTrailNumbers % kStride == 0);

int32_t whole(float value, double per) {
  const double scaled = double(value) * per;
  return std::isfinite(scaled) ? static_cast<int32_t>(std::llround(std::clamp(
                                     scaled, -2147483000.0, 2147483000.0)))
                               : 0;
}
float part(int32_t number, double per) {
  return static_cast<float>(number / per);
}

struct Through {
  Eigen::Matrix3f linear = Eigen::Matrix3f::Identity();
  Eigen::Vector3f from = Eigen::Vector3f::Zero();

  explicit Through(const PhMatrix4f *matrix) {
    if (!matrix)
      return;
    linear = matrix->toEigen().topLeftCorner<3, 3>();
    from = matrix->toEigen().topRightCorner<3, 1>();
  }
  Eigen::Vector3f point(const float *at) const {
    return linear * Eigen::Map<const Eigen::Vector3f>(at) + from;
  }
  Eigen::Vector3f way(const float *along) const {
    return linear * Eigen::Map<const Eigen::Vector3f>(along);
  }
};

} // namespace

std::vector<uint8_t>
PhParticleRecord::pack(const PhParticleSystem::State &state,
                       const PhMatrix4f *matrix) {
  const Through through(matrix);
  const size_t used = state.particles.size();
  const bool hasTrails =
      !state.trails.empty() &&
      state.trails.size() == used * PhParticleSystem::TrailPoints;
  std::vector<int32_t> out((1 + used) * kStride +
                           (hasTrails ? used * kTrailNumbers : 0));
  const auto steps = state.steps;
  const auto length = std::bit_cast<uint64_t>(state.stepSeconds);
  const uint32_t head[kStride] = {kVersion,
                                  state.capacity,
                                  state.first,
                                  state.count,
                                  state.seed,
                                  static_cast<uint32_t>(steps),
                                  static_cast<uint32_t>(steps >> 32),
                                  static_cast<uint32_t>(length),
                                  static_cast<uint32_t>(length >> 32),
                                  std::bit_cast<uint32_t>(state.since),
                                  static_cast<uint32_t>(used),
                                  hasTrails ? 1u : 0u};
  std::memcpy(out.data(), head, sizeof(head));
  for (size_t i = 0; i < used; ++i) {
    const PhParticleSystem::Particle &one = state.particles[i];
    if (!(one.life > 0.0f))
      continue; // none: all 0
    int32_t *const to = out.data() + (1 + i) * kStride;
    const Eigen::Vector3f at = through.point(one.position);
    const Eigen::Vector3f speed = through.way(one.velocity);
    for (int axis = 0; axis < 3; ++axis) {
      to[axis] = whole(at[axis], kPerMetre);
      to[3 + axis] = whole(speed[axis], kPerSpeed);
    }
    to[6] = whole(one.age, kPerSecond);
    // Never dead by a rounding.
    to[7] = std::max(whole(one.life, kPerSecond), to[6] + 1);
    to[8] = std::bit_cast<int32_t>(one.size);
    to[9] = static_cast<int32_t>(one.number);
    to[10] = static_cast<int32_t>(one.color[0]);
    to[11] = static_cast<int32_t>(one.color[1]);
  }
  if (hasTrails) {
    int32_t *to = out.data() + (1 + used) * kStride;
    for (size_t i = 0; i < used; ++i) {
      if (!(state.particles[i].life > 0.0f)) {
        to += kTrailNumbers;
        continue;
      }
      for (uint32_t k = 0; k < PhParticleSystem::TrailPoints; ++k) {
        const PhVector3f &point =
            state.trails[i * PhParticleSystem::TrailPoints + k];
        const float at[3] = {point.x(), point.y(), point.z()};
        const Eigen::Vector3f seen = through.point(at);
        for (int axis = 0; axis < 3; ++axis)
          *to++ = whole(seen[axis], kPerMetre);
      }
    }
  }
  std::vector<uint8_t> bytes(out.size() * 4);
  std::memcpy(bytes.data(), out.data(), bytes.size());
  return bytes;
}

std::optional<PhParticleSystem::State>
PhParticleRecord::unpack(std::span<const uint8_t> bytes,
                         const PhMatrix4f *matrix) {
  uint32_t head[kStride] = {};
  if (bytes.size() < sizeof(head))
    return std::nullopt;
  std::memcpy(head, bytes.data(), sizeof(head));
  const size_t used = head[10];
  const bool hasTrails = head[11] != 0;
  if (head[0] != kVersion || used > head[1] ||
      bytes.size() !=
          ((1 + used) * kStride + (hasTrails ? used * kTrailNumbers : 0)) * 4)
    return std::nullopt;
  const Through through(matrix);
  PhParticleSystem::State state;
  state.capacity = head[1];
  state.first = head[2];
  state.count = head[3];
  state.seed = head[4];
  state.steps = uint64_t(head[5]) | uint64_t(head[6]) << 32;
  state.stepSeconds =
      std::bit_cast<double>(uint64_t(head[7]) | uint64_t(head[8]) << 32);
  state.since = std::bit_cast<float>(head[9]);
  if (!std::isfinite(state.since) || !std::isfinite(state.stepSeconds))
    return std::nullopt;
  state.particles.resize(used);
  for (size_t i = 0; i < used; ++i) {
    int32_t from[kStride];
    std::memcpy(from, bytes.data() + (1 + i) * sizeof(from), sizeof(from));
    PhParticleSystem::Particle &one = state.particles[i];
    one = {};
    if (from[7] <= 0)
      continue;
    float at[3], speed[3];
    for (int axis = 0; axis < 3; ++axis) {
      at[axis] = part(from[axis], kPerMetre);
      speed[axis] = part(from[3 + axis], kPerSpeed);
    }
    const Eigen::Vector3f seen = through.point(at);
    const Eigen::Vector3f goes = through.way(speed);
    for (int axis = 0; axis < 3; ++axis) {
      one.position[axis] = seen[axis];
      one.velocity[axis] = goes[axis];
    }
    one.age = part(from[6], kPerSecond);
    one.life = part(from[7], kPerSecond);
    one.size = std::bit_cast<float>(from[8]);
    one.number = static_cast<uint32_t>(from[9]);
    one.color[0] = static_cast<uint32_t>(from[10]);
    one.color[1] = static_cast<uint32_t>(from[11]);
  }
  if (hasTrails) {
    state.trails.resize(used * PhParticleSystem::TrailPoints);
    const uint8_t *from = bytes.data() + (1 + used) * kStride * 4;
    for (PhVector3f &point : state.trails) {
      int32_t numbers[3];
      std::memcpy(numbers, from, sizeof(numbers));
      from += sizeof(numbers);
      const float at[3] = {part(numbers[0], kPerMetre),
                           part(numbers[1], kPerMetre),
                           part(numbers[2], kPerMetre)};
      point = PhVector3f(Eigen::Vector3f(through.point(at)));
    }
  }
  return state;
}
