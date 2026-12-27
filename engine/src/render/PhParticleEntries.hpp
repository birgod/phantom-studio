#pragma once

#include "render/PhFieldBuffer.hpp"
#include "render/PhParticleSystem.hpp"

#include <algorithm>
#include <optional>
#include <span>
#include <vector>

#include <Eigen/Dense>

// What moves particles and what they run into, as the shaders read them:
// whatever else goes by the same ones packs them with this.

// As particle_collide.hlsli reads it.
struct PhColliderEntry {
  float toShapeBefore[12];
  float toShapeAfter[12];
  float backBefore[12];
  float backAfter[12];
  float size[3];
  float shape;
};
static_assert(sizeof(PhColliderEntry) == 208);

// As particle_forces.hlsli reads it.
struct PhForceEntry {
  float toForceBefore[12];
  float toForceAfter[12];
  float backBefore[12];
  float backAfter[12];
  float halfSize[3];
  float kind;
  float axis[3];
  float area;
  float strength;
  float grip;
  float falloff;
  float outside;
  float swirlSize;
  float swirlSpeed;
  float field;
  float unused;
  PhFalloff::Curve curve;
};
static_assert(sizeof(PhForceEntry) == 512);

// Holds the fields of all of them, for phEntryOf().
// `more`: others that are looked up.
void phHoldFields(
    PhFieldBuffer &fields,
    std::span<const PhParticleSystem::Collider> colliders,
    std::span<const PhParticleSystem::Force> forces,
    std::vector<std::shared_ptr<const PhDistanceField>> more = {});

// On its way from `before` to where it is. Nothing for a Field or
// Heights without one.
std::optional<PhColliderEntry>
phEntryOf(const PhParticleSystem::Collider &collider,
          const Eigen::Matrix4f &before, const PhFieldBuffer &fields);
// Nothing where it is squashed flat: there is no way back, and what a particle
// got from it would never leave it. Nor for a Surface without a field, or a
// Field without its air.
std::optional<PhForceEntry> phEntryOf(const PhParticleSystem::Force &force,
                                      const Eigen::Matrix4f &before,
                                      const PhFieldBuffer &fields);

// Where one of a collider's or a force's id was; where it is, for a new one.
template <typename T>
Eigen::Matrix4f phPlaceBefore(const std::vector<T> &last, const T &now) {
  const auto found = std::ranges::find(last, now.id, &T::id);
  return (found == last.end() ? now : *found).matrix.toEigen();
}
