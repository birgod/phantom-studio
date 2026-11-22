#include "cv/PhMapAlignment.hpp"

#include <algorithm>

namespace {

// Fewer points than this cannot be told apart from anywhere.
constexpr size_t kFewest = 200;
// Around the reference's guess of where the camera is, this much more than
// today's: the guess is a little off, and what today's crop reaches must be
// in the reference's.
constexpr float kReferenceMargin = 1.0f;

PhPointCloud cloudOf(const std::vector<PhVector3f> &points) {
  std::vector<PhPointCloud::Point> out;
  out.reserve(points.size());
  for (const PhVector3f &p : points)
    out.push_back({p, PhColor::White, 0.0f});
  PhPointCloud cloud;
  cloud.setPoints(out);
  return cloud;
}

// Within a few centimetres and degrees: the same answer, a little better
// or worse.
bool near(const PhMatrix4f &a, const PhMatrix4f &b) {
  const Eigen::Matrix4f d = a.toEigen().inverse() * b.toEigen();
  const float turn =
      Eigen::AngleAxisf(Eigen::Matrix3f(d.block<3, 3>(0, 0))).angle();
  return d.block<3, 1>(0, 3).norm() < 0.3f && turn < 0.1f;
}

PhVector3f moved(const PhMatrix4f &m, const PhVector3f &p) {
  const Eigen::Vector4f q =
      m.toEigen() * Eigen::Vector4f(p.x(), p.y(), p.z(), 1.0f);
  return PhVector3f(q.x(), q.y(), q.z());
}

} // namespace

std::vector<PhVector3f> phPointsAround(const std::vector<PhVector3f> &points,
                                       const PhVector3f &at, float radius) {
  if (radius <= 0.0f)
    return points;
  std::vector<PhVector3f> out;
  const float limit = radius * radius;
  for (const PhVector3f &p : points) {
    const float dx = p.x() - at.x(), dz = p.z() - at.z();
    if (dx * dx + dz * dz <= limit)
      out.push_back(p);
  }
  return out;
}

void PhMapAligner::setReference(std::vector<PhVector3f> points) {
  _reference = std::move(points);
  _kept.reset();
  _misses = _follows = _finds = 0;
}

void PhMapAligner::clear() { setReference({}); }

bool PhMapAligner::step(const std::vector<PhVector3f> &today,
                        const std::optional<PhVector3f> &cameraAt,
                        std::stop_token stop, std::string &error) {
  if (_reference.empty())
    return true;
  const float radius = cameraAt ? options.radius : 0.0f;
  const std::vector<PhVector3f> around =
      phPointsAround(today, cameraAt.value_or(PhVector3f::Zero()), radius);
  if (around.size() < kFewest)
    return true;
  const PhPointCloud source = cloudOf(around);
  PhRegistrationSettings settings;
  settings.method = options.method;
  settings.upright = options.upright;

  if (searching()) {
    ++_finds;
    const PhPointCloud target = cloudOf(_reference);
    PhRegistration fine, coarse;
    settings.voxel = 3.0f * options.voxelSize;
    if (!phAlignPointClouds(source, target, settings, stop, fine, error))
      return !stop.stop_requested() && error.empty();
    if (!fine.found)
      return true;
    settings.voxel = 5.0f * options.voxelSize;
    if (!phAlignPointClouds(source, target, settings, stop, coarse, error))
      return !stop.stop_requested() && error.empty();
    if (!coarse.found || !near(fine.transform, coarse.transform))
      return true;
    // Lost and found somewhere else is believed only when surer.
    if (_kept && !near(_kept->transform, fine.transform) &&
        fine.fitness <= _kept->fitness + 0.05f)
      return true;
    _kept = fine;
    _misses = 0;
    return true;
  }

  // Drawn along from where it was, against the reference around where that
  // says the camera is.
  ++_follows;
  const PhVector3f there =
      moved(_kept->transform, cameraAt.value_or(PhVector3f::Zero()));
  const std::vector<PhVector3f> reference = phPointsAround(
      _reference, there, radius > 0.0f ? radius + kReferenceMargin : 0.0f);
  if (reference.size() < kFewest) {
    ++_misses;
    return true;
  }
  // Three times the voxel here too: at less, two maps of one place are
  // judged too far apart (each point is a voxel's middle, a few centimetres
  // from where the other map put it) and the alignment stops following.
  settings.voxel = 3.0f * options.voxelSize;
  settings.start = _kept->transform;
  PhRegistration drawn;
  if (!phAlignPointClouds(source, cloudOf(reference), settings, stop, drawn,
                          error))
    return !stop.stop_requested() && error.empty();
  if (drawn.found && near(_kept->transform, drawn.transform)) {
    _kept = drawn;
    _misses = 0;
  } else {
    ++_misses;
  }
  return true;
}
