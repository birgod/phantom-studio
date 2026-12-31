#include "render/PhForceSampler.hpp"

#include "render/PhAirGrid.hpp"
#include "render/PhDistanceField.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <utility>

#include <Eigen/Dense>

namespace {

using Eigen::Vector3f;

// shader/particle_hash.hlsli
uint32_t pcg(uint32_t v) {
  const uint32_t state = v * 747796405u + 2891336453u;
  const uint32_t word = ((state >> ((state >> 28) + 4)) ^ state) * 277803737u;
  return (word >> 22) ^ word;
}

// shader/gradient_noise.hlsli
Vector3f gradientOf(uint32_t h) {
  const uint32_t k = h >> 28;
  const float a = (k & 1) ? -1.0f : 1.0f;
  const float b = (k & 2) ? -1.0f : 1.0f;
  if (k < 4)
    return {a, b, 0.0f};
  if (k < 8)
    return {a, 0.0f, b};
  if (k < 12)
    return {0.0f, a, b};
  return k < 14 ? Vector3f(a, 1.0f, 0.0f) : Vector3f(0.0f, a, 1.0f);
}

Vector3f noiseSlope(const Vector3f &p) {
  const Vector3f base = p.array().floor();
  const Vector3f f = p - base;
  std::array<uint32_t, 3> cell;
  std::array<std::array<float, 2>, 3> share, change;
  for (int i = 0; i < 3; ++i) {
    // Far out it is the same everywhere, but it is there.
    cell[i] = static_cast<uint32_t>(
        static_cast<int32_t>(std::clamp(base[i], -2.0e9f, 2.0e9f)));
    const float t = f[i];
    const float u = t * t * t * (t * (t * 6.0f - 15.0f) + 10.0f);
    const float du = 30.0f * t * t * (t * (t - 2.0f) + 1.0f);
    share[i] = {1.0f - u, u};
    change[i] = {-du, du};
  }
  Vector3f slope = Vector3f::Zero();
  for (uint32_t i = 0; i < 8; ++i) {
    const uint32_t x = i & 1, y = i >> 1 & 1, z = i >> 2 & 1;
    const Vector3f g =
        gradientOf(pcg(cell[0] + x + pcg(cell[1] + y + pcg(cell[2] + z))));
    const float value = g.dot(f - Vector3f(float(x), float(y), float(z)));
    slope += g * (share[0][x] * share[1][y] * share[2][z]);
    slope += value * Vector3f(change[0][x] * share[1][y] * share[2][z],
                              share[0][x] * change[1][y] * share[2][z],
                              share[0][x] * share[1][y] * change[2][z]);
  }
  return slope;
}

Vector3f curl(const Vector3f &p, float moved) {
  const Vector3f turned(p.y(), p.z(), p.x());
  return noiseSlope(p + Vector3f(0.0f, moved, 0.0f))
      .cross(noiseSlope(turned + Vector3f(31.7f - moved, 47.3f, 19.1f)));
}

// The nearest place on the surface, as shader/distance_field.hlsli finds it.
Vector3f nearestOn(const PhDistanceField &field, const Vector3f &p) {
  const Vector3f first = field.origin.toEigen();
  Vector3f within = (p - first) / field.cell;
  std::array<uint32_t, 3> low;
  Vector3f t;
  for (int i = 0; i < 3; ++i) {
    within[i] = std::clamp(within[i], 0.0f, float(field.corners[i] - 1));
    low[i] = std::min(static_cast<uint32_t>(within[i]), field.corners[i] - 2);
    t[i] = within[i] - float(low[i]);
  }
  float value = 0.0f;
  Vector3f gradient = Vector3f::Zero();
  for (uint32_t i = 0; i < 8; ++i) {
    const std::array<uint32_t, 3> far{i & 1, i >> 1 & 1, i >> 2 & 1};
    const float here =
        field.values[low[0] + far[0] +
                     field.corners[0] *
                         (low[1] + far[1] +
                          size_t{field.corners[1]} * (low[2] + far[2]))];
    Vector3f share;
    for (int axis = 0; axis < 3; ++axis)
      share[axis] = far[axis] ? t[axis] : 1.0f - t[axis];
    value += here * share.prod();
    gradient += here * Vector3f((far[0] ? 1.0f : -1.0f) * share[1] * share[2],
                                share[0] * (far[1] ? 1.0f : -1.0f) * share[2],
                                share[0] * share[1] * (far[2] ? 1.0f : -1.0f));
  }
  const float steep = gradient.norm();
  const Vector3f way =
      steep > 0.0f ? Vector3f(gradient / steep) : Vector3f::UnitY();
  return first + within * field.cell - way * value;
}

} // namespace

PhForceSampler::PhForceSampler(std::vector<PhParticleSystem::Force> forces,
                               double time)
    : _time(time) {
  for (PhParticleSystem::Force &force : forces) {
    const PhParticleForceKind kind = force.force.kind;
    if (kind == PhParticleForceKind::Field) {
      if (!force.air)
        continue;
      force.force.area = PhFalloffArea::Box;
    }
    // There is all of it, or none.
    if (kind == PhParticleForceKind::Kill) {
      force.force.falloff = 0.0f;
      force.force.falloffCurve = {};
    }
    if (kind == PhParticleForceKind::Surface) {
      if (!force.field || std::ranges::any_of(force.field->corners,
                                              [](uint32_t n) { return n < 2; }))
        continue;
      // By how far it is from there, as if that were a ball's middle.
      force.force.area = force.force.reach > 0.0f ? PhFalloffArea::Sphere
                                                  : PhFalloffArea::Everywhere;
    }
    Placed placed;
    placed.toForce = force.matrix.toEigen().inverse();
    if (!force.matrix.toEigen().allFinite() || !placed.toForce.allFinite())
      continue;
    placed.curve = force.force.curve();
    placed.force = std::move(force);
    (kind == PhParticleForceKind::Kill ? _kills : _placed)
        .push_back(std::move(placed));
  }
}

PhForceSampler::~PhForceSampler() = default;
PhForceSampler::PhForceSampler(PhForceSampler &&) noexcept = default;
PhForceSampler &PhForceSampler::operator=(PhForceSampler &&) noexcept = default;

PhForceSampler::Pull PhForceSampler::at(const PhVector3f &position) const {
  Vector3f push = Vector3f::Zero(), blow = Vector3f::Zero();
  float grip = 0.0f;
  for (const Placed &placed : _placed) {
    const PhParticleSystem::Force &force = placed.force;
    const PhParticleForce &f = force.force;
    const Vector3f p =
        (placed.toForce * position.toEigen().homogeneous()).head<3>();
    const Eigen::Matrix3f back = force.matrix.toEigen().topLeftCorner<3, 3>();
    const float takes = std::max(f.grip, 0.0f);

    if (f.kind == PhParticleForceKind::Surface) {
      const Vector3f to = back * (nearestOn(*force.field, p) - p);
      const float metre = std::max(force.metre, 1e-6f);
      const float metres = to.norm() / metre;
      const float reach = std::max(f.reach, 1e-4f);
      const float share = f.share(PhVector3f(metres / reach, 0.0f, 0.0f),
                                  PhVector3f(1.0f, 1.0f, 1.0f), placed.curve);
      if (share <= 0.0f)
        continue;
      const float most =
          f.area == PhFalloffArea::Everywhere ? 0.25f : 0.25f * reach;
      const float last =
          f.strength > 0.0f
              ? std::clamp(4.0f * f.strength / std::max(takes * takes, 1e-6f),
                           1e-3f, std::max(most, 1e-3f))
              : 1e-3f;
      if (metres > 0.0f)
        push += to / (metres * metre) * f.strength * metre *
                std::min(metres / last, 1.0f) * share;
      grip += takes * share;
      continue;
    }

    const float share = f.share(PhVector3f(p), force.halfSize, placed.curve);
    if (share <= 0.0f)
      continue;
    if (f.kind == PhParticleForceKind::Field) {
      const Vector3f air =
          back * force.air->at(PhVector3f(p)).toEigen() * f.follow +
          (force.pace.toEigen() * p.homogeneous()).head<3>();
      grip += takes * share;
      blow += air * takes * share;
      continue;
    }
    const Vector3f axis = force.axis.toEigen();
    Vector3f way;
    switch (f.kind) {
    case PhParticleForceKind::Attract:
      way = -p / std::sqrt(p.squaredNorm() + 1e-4f);
      break;
    case PhParticleForceKind::Vortex: {
      const Vector3f across = p - axis * axis.dot(p);
      way = axis.cross(across) / std::sqrt(across.squaredNorm() + 1e-4f);
      break;
    }
    case PhParticleForceKind::Wind:
      way = axis;
      break;
    default: // Turbulence
      way = curl(p / std::max(f.turbulenceSize, 1e-3f),
                 static_cast<float>(_time) * f.turbulenceSpeed);
      break;
    }
    way = back * way * f.strength;
    if (f.kind == PhParticleForceKind::Wind) {
      grip += takes * share;
      blow += way * takes * share;
    } else {
      push += way * share;
    }
  }
  const bool ends = std::ranges::any_of(_kills, [&](const Placed &kill) {
    const Vector3f p =
        (kill.toForce * position.toEigen().homogeneous()).head<3>();
    return kill.force.force.share(PhVector3f(p), kill.force.halfSize,
                                  kill.curve) > 0.0f;
  });
  return {.push = PhVector3f(push),
          .grip = grip,
          .blow = PhVector3f(blow),
          .ends = ends};
}

PhForceSampler::Pull PhForceSampler::on(const Body &body) const {
  Pull pull = at(body.middle);
  // Six places stand for all of it: as far out as its mass is in the mean.
  const Eigen::Matrix3f axes = body.rotation.toEigen().toRotationMatrix();
  const Vector3f out = body.half.toEigen().cwiseAbs() / std::sqrt(3.0f);
  Vector3f moment = Vector3f::Zero();
  for (int axis = 0; axis < 3; ++axis) {
    const Vector3f arm = axes.col(axis) * out[axis];
    const auto pulled = [&](const Vector3f &side) {
      const Pull there = at(PhVector3f(body.middle.toEigen() + side));
      return Vector3f(there.push.toEigen() + there.blow.toEigen() -
                      there.grip * body.velocity.toEigen());
    };
    if (out[axis] > 0.0f)
      moment += 0.5f * arm.cross(pulled(arm) - pulled(-arm));
  }
  const Vector3f square = out.cwiseAbs2();
  Vector3f turn = axes.transpose() * moment;
  for (int axis = 0; axis < 3; ++axis) {
    const float inertia = square.sum() - square[axis];
    turn[axis] = inertia > 0.0f ? turn[axis] / inertia : 0.0f;
  }
  pull.turn = PhVector3f(Vector3f(axes * turn));
  return pull;
}
