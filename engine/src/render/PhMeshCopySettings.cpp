#include "render/PhMeshCopySettings.hpp"

#include "math/PhSplinePath3d.hpp"
#include "reflection/PhReflection.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>
#include <optional>

namespace {

constexpr float kRadian = std::numbers::pi_v<float> / 180.0f;

// As shader/particle_hash.hlsli has it.
uint32_t pcg(uint32_t v) {
  const uint32_t state = v * 747796405u + 2891336453u;
  const uint32_t word = ((state >> ((state >> 28) + 4)) ^ state) * 277803737u;
  return (word >> 22) ^ word;
}

struct Random {
  uint32_t state;
  // Streams of their own: where one stands on a surface is drawn from 0, and
  // effectors draw from 2 and 3.
  static constexpr uint32_t kStanding = 1, kShape = 4;
  Random(uint32_t number, uint32_t seed, uint32_t stream = kStanding)
      : state(pcg(number ^ pcg(seed ^ pcg(stream)))) {}
  // 0 up to, never at, 1.
  float next() {
    state = pcg(state);
    return static_cast<float>(state >> 8) * (1.0f / 16777216.0f);
  }
};

template <typename T>
const T &ofCopy(const std::vector<T> &list, size_t i, const T &none) {
  return list.empty() ? none : list[i % list.size()];
}

// 0 of what is no number, too.
float light(float signal) { return std::pow(std::max(0.0f, signal), 2.2f); }

// Where the `i`th of `count` stands on a path; nothing while it is on its way
// from the end of an open one to its beginning.
std::optional<Eigen::Affine3f> placeOn(const PhSplinePath3d &path,
                                       const PhMeshCopySettings &s, uint32_t i,
                                       uint32_t count) {
  // Round a closed one the last is one short of the first; else both ends have
  // one.
  const double gaps = path.isClosed() ? count : std::max(count, 2u) - 1;
  const double gone = static_cast<double>(i) + s.slide;
  const double share = (gone - std::floor(gone / count) * count) / gaps;
  if (!(share <= 1.0))
    return std::nullopt;
  const PhSplinePlace3d at = path.at(static_cast<float>(share * path.length()));
  Eigen::Affine3f place = Eigen::Affine3f::Identity();
  place.translation() = at.position.toEigen();
  if (s.align) {
    place.linear().col(0) = at.right.toEigen();
    place.linear().col(1) = at.up.toEigen();
    place.linear().col(2) = at.front.toEigen();
  }
  place.scale(at.size);
  return place;
}

// Goes from the first of a chain to the next, and the next. Each turn and size
// is worked out from the first, so that a long one does not drift.
class Chain {
public:
  explicit Chain(const PhMeshCopySettings &s)
      : _move(s.stepMove.toEigen().cast<double>()),
        _scale(std::max(s.stepScale, 0.0f)), _align(s.align) {
    const Eigen::Vector3d angles =
        s.stepRotation.toEigen().cast<double>() * std::numbers::pi / 180.0;
    // As PhQuaternion::fromEulerYXZ has it.
    _turn = Eigen::Quaterniond(
        Eigen::AngleAxisd(angles.y(), Eigen::Vector3d::UnitY()) *
        Eigen::AngleAxisd(angles.x(), Eigen::Vector3d::UnitX()) *
        Eigen::AngleAxisd(angles.z(), Eigen::Vector3d::UnitZ()));
  }

  Eigen::Affine3f next() {
    const Eigen::Matrix3d turned =
        Eigen::AngleAxisd(_turn.angle() * _steps, _turn.axis()).matrix();
    const double size = std::pow(_scale, _steps);
    Eigen::Affine3f place = Eigen::Affine3f::Identity();
    place.translation() = _at.cast<float>();
    if (_align)
      place.linear() = turned.cast<float>();
    place.linear() *= static_cast<float>(size);
    _at += turned * _move * size;
    _steps += 1.0;
    return place;
  }

private:
  Eigen::Vector3d _move, _at = Eigen::Vector3d::Zero();
  Eigen::AngleAxisd _turn;
  double _scale, _steps = 0.0;
  bool _align;
};

// Where the `i`th of `count` stands, in the node's space.
Eigen::Affine3f placeOf(const PhMeshCopySettings &s, uint32_t i,
                        uint32_t count) {
  Eigen::Affine3f place = Eigen::Affine3f::Identity();
  switch (s.layout) {
  case PhMeshCopyLayout::Grid: {
    // x first, then z, then y: a floor is filled before the next is begun.
    const uint32_t across = std::max(s.gridCount.x(), 1);
    const uint32_t deep = std::max(s.gridCount.z(), 1);
    const uint32_t high = std::max(s.gridCount.y(), 1);
    const auto from = [](uint32_t at, uint32_t of) {
      return static_cast<float>(at) - static_cast<float>(of - 1) * 0.5f;
    };
    place.translation() =
        Eigen::Vector3f(from(i % across, across) * s.spacing.x(),
                        from(i / across / deep, high) * s.spacing.y(),
                        from(i / across % deep, deep) * s.spacing.z());
    break;
  }
  case PhMeshCopyLayout::Circle: {
    // All the way round, the last is one short of the first; else both ends
    // have one.
    const bool whole = std::abs(s.arc) >= 360.0f;
    const uint32_t gaps = whole ? count : std::max(count, 2u) - 1;
    const float angle = std::clamp(s.arc, -360.0f, 360.0f) * kRadian *
                        static_cast<float>(i) / static_cast<float>(gaps);
    place.translation() =
        Eigen::Vector3f(std::sin(angle), 0.0f, std::cos(angle)) * s.radius;
    if (s.align)
      place.linear() =
          Eigen::AngleAxisf(angle, Eigen::Vector3f::UnitY()).matrix();
    break;
  }
  case PhMeshCopyLayout::Line: {
    const Eigen::Vector3f end = s.lineEnd.toEigen();
    place.translation() =
        end * (count > 1 ? static_cast<float>(i) / static_cast<float>(count - 1)
                         : 0.0f);
    // Its front along the line, upright as far as it can be.
    if (s.align && end.norm() > 1e-6f) {
      const Eigen::Vector3f front = end.normalized();
      const Eigen::Vector3f up = std::abs(front.y()) < 0.999f
                                     ? Eigen::Vector3f(0.0f, 1.0f, 0.0f)
                                     : Eigen::Vector3f(0.0f, 0.0f, -front.y());
      const Eigen::Vector3f right = up.cross(front).normalized();
      place.linear().col(0) = right;
      place.linear().col(1) = front.cross(right);
      place.linear().col(2) = front;
    }
    break;
  }
  case PhMeshCopyLayout::Surface:
  case PhMeshCopyLayout::Points:
  case PhMeshCopyLayout::Given:
  case PhMeshCopyLayout::Spline:
  case PhMeshCopyLayout::Particles:
  case PhMeshCopyLayout::Volume:
  case PhMeshCopyLayout::Steps:
  case PhMeshCopyLayout::Pieces:
    break;
  }
  return place;
}

} // namespace

size_t PhMeshCopyData::count() const {
  return std::max({positions.size(), rotations.size(), scales.size(),
                   colors.size(), shown.size(), shapes.size()});
}

uint32_t PhMeshCopySettings::pointStride(size_t points) const {
  const size_t most = std::clamp(maxCopies, 1, MostCopies);
  return static_cast<uint32_t>(std::max<size_t>((points + most - 1) / most, 1));
}

uint32_t PhMeshCopySettings::mostSteps() const {
  if (!(stepScale > 0.0f))
    return 1;
  const double each = std::abs(std::log(static_cast<double>(stepScale)));
  const double steps = std::log(1e6) / each; // endless while each is as large
  return steps < MostCopies ? static_cast<uint32_t>(steps) + 1 : MostCopies;
}

uint32_t PhMeshCopySettings::copies(size_t points, size_t given) const {
  uint64_t wanted = 0;
  switch (layout) {
  case PhMeshCopyLayout::Grid:
    // Each within the most there are, so that three of them cannot overflow.
    wanted = 1;
    for (int axis = 0; axis < 3; ++axis)
      wanted = std::min<uint64_t>(
          wanted * static_cast<uint64_t>(std::max(gridCount[axis], 0)),
          MostCopies);
    break;
  case PhMeshCopyLayout::Circle:
  case PhMeshCopyLayout::Line:
  case PhMeshCopyLayout::Surface:
  case PhMeshCopyLayout::Spline:
    wanted = static_cast<uint64_t>(std::max(count, 0));
    break;
  case PhMeshCopyLayout::Points:
  case PhMeshCopyLayout::Particles: {
    const uint64_t stride = pointStride(points);
    wanted = (points + stride - 1) / stride;
    break;
  }
  case PhMeshCopyLayout::Volume:
    wanted = std::min<uint64_t>(points, std::max(maxCopies, 1));
    break;
  case PhMeshCopyLayout::Steps:
    wanted = std::min<uint64_t>(std::max(count, 0), mostSteps());
    break;
  case PhMeshCopyLayout::Pieces:
    wanted = points;
    break;
  case PhMeshCopyLayout::Given:
    wanted = given;
    break;
  }
  return static_cast<uint32_t>(std::min<uint64_t>(wanted, MostCopies));
}

uint32_t PhMeshCopySettings::shapeOf(uint32_t i, uint32_t shapes,
                                     const PhMeshCopyData &data) const {
  if (shapes < 2)
    return 0;
  if (!data.shapes.empty()) {
    const int64_t of = shapes;
    return static_cast<uint32_t>(
        ((data.shapes[i % data.shapes.size()] % of) + of) % of);
  }
  if (choice == PhMeshCopyChoice::Random)
    return std::min(
        static_cast<uint32_t>(
            Random(i, static_cast<uint32_t>(seed), Random::kShape).next() *
            static_cast<float>(shapes)),
        shapes - 1);
  return i % shapes;
}

std::vector<PhMeshCopy>
PhMeshCopySettings::place(uint32_t count, const PhMeshCopyData &data,
                          const PhSplinePath3d *path, const PhMatrix4f &stand,
                          const std::vector<PhVector3f> *inside) const {
  std::vector<PhMeshCopy> copies(count);
  const bool onSpline = layout == PhMeshCopyLayout::Spline;
  const bool isWithin =
      layout == PhMeshCopyLayout::Volume || layout == PhMeshCopyLayout::Pieces;
  if ((onSpline && !(path && path->isValid())) || (isWithin && !inside))
    return copies;
  const PhVector3f here(0.0f, 0.0f, 0.0f), whole(1.0f, 1.0f, 1.0f);
  const PhQuaternionf straight;
  const bool turnsAny = !randomRotation.toEigen().isZero(0.0f);
  const PhColor lit(light(tint.r), light(tint.g), light(tint.b), tint.a);
  const bool isChain = layout == PhMeshCopyLayout::Steps;
  Chain chain(*this);
  for (uint32_t i = 0; i < count; ++i) {
    // One that is not shown is still a step on the way to the next.
    const Eigen::Affine3f step =
        isChain ? chain.next() : Eigen::Affine3f::Identity();
    if (!data.shown.empty() && !data.shown[i % data.shown.size()])
      continue;
    Random random(i, static_cast<uint32_t>(seed));
    const float size =
        std::max(std::lerp(sizeRange.x(), sizeRange.y(), random.next()), 0.0f);
    const Eigen::Vector3f scale =
        ofCopy(data.scales, i, whole).toEigen().cwiseMax(0.0f) * size;
    Eigen::Affine3f copy;
    if (onSpline) {
      const auto place = placeOn(*path, *this, i, count);
      if (!place)
        continue;
      copy = *place;
      copy.linear() *= stand.toEigen().topLeftCorner<3, 3>();
    } else if (isWithin) {
      if (i >= inside->size())
        break;
      copy = Eigen::Translation3f((*inside)[i].toEigen());
      copy.linear() = stand.toEigen().topLeftCorner<3, 3>();
    } else if (isChain) {
      copy = step;
    } else {
      copy = placeOf(*this, i, count);
    }
    copy.translate(ofCopy(data.positions, i, here).toEigen());
    if (!data.rotations.empty())
      copy.rotate(ofCopy(data.rotations, i, straight).toEigen().normalized());
    if (turnsAny) {
      PhVector3f angles;
      for (int axis = 0; axis < 3; ++axis)
        angles[axis] =
            randomRotation[axis] * kRadian * (random.next() * 2.0f - 1.0f);
      copy.rotate(PhQuaternionf::fromEulerYXZ(angles).toEigen());
    }
    copy.scale(scale);
    // One number that is none would take the whole picture's bounds with it.
    if (!copy.matrix().allFinite())
      continue;
    PhMeshCopy &out = copies[i];
    for (int row = 0; row < 3; ++row)
      for (int column = 0; column < 4; ++column)
        out.rows[row * 4 + column] = copy.matrix()(row, column);
    PhColor color = lit;
    if (!data.colors.empty()) {
      const PhColor &own = data.colors[i % data.colors.size()];
      color = PhColor(lit.r * light(own.r), lit.g * light(own.g),
                      lit.b * light(own.b), lit.a * own.a);
    }
    out.color[0] = color.r;
    out.color[1] = color.g;
    out.color[2] = color.b;
    out.color[3] = std::min(std::max(0.0f, color.a), 1.0f);
  }
  return copies;
}

PH_REGISTRATION {
  PhEnum<PhMeshCopyLayout>("MeshCopyLayout")
      .module("Render")
      .value("Grid", PhMeshCopyLayout::Grid)
      .value("Circle", PhMeshCopyLayout::Circle)
      .value("Line", PhMeshCopyLayout::Line)
      .value("Surface", PhMeshCopyLayout::Surface)
      .value("Points", PhMeshCopyLayout::Points)
      .value("Given", PhMeshCopyLayout::Given)
      .value("Spline", PhMeshCopyLayout::Spline)
      .value("Particles", PhMeshCopyLayout::Particles)
      .value("Volume", PhMeshCopyLayout::Volume)
      .value("Steps", PhMeshCopyLayout::Steps)
      .value("Pieces", PhMeshCopyLayout::Pieces);
  PhEnum<PhMeshCopyChoice>("MeshCopyChoice")
      .module("Render")
      .value("InTurn", PhMeshCopyChoice::InTurn)
      .value("Random", PhMeshCopyChoice::Random);
}
