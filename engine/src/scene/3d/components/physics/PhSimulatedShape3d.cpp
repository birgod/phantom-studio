#include "scene/3d/components/physics/PhSimulatedShape3d.hpp"

#include <algorithm>
#include <utility>

namespace {

PhVector3f through(const Eigen::Matrix4f &matrix, const PhVector3f &point) {
  return PhVector3f(
      Eigen::Vector3f((matrix * point.toEigen().homogeneous()).head<3>()));
}

} // namespace

PhCachedSimulation3d::Record
PhSimulatedShape3d::takeRecord(const PhMatrix4f &fromWorld) {
  Record record;
  if (!makeShape())
    return record;
  auto points = std::make_shared<std::vector<PhVector3f>>(worldVertices());
  if (points->empty())
    return record;
  record.held = points->size() * sizeof(PhVector3f);
  record.pack =
      [points = std::move(points),
       to = Eigen::Matrix4f(fromWorld.toEigen())](std::vector<uint8_t> &bytes) {
        std::vector<int32_t> numbers;
        numbers.reserve(points->size() * 3);
        for (const PhVector3f &point : *points)
          PhRecordedPlaces::addPoint(numbers, through(to, point));
        bytes = PhRecordedPlaces::bytesOf(numbers);
      };
  return record;
}

bool PhSimulatedShape3d::showRecord(const Replay &replay) {
  constexpr size_t kPoint = 3 * sizeof(int32_t);
  if (!makeShape() || replay.from.empty() ||
      replay.from.size() != worldVertices().size() * kPoint)
    return false;
  const bool isBetween =
      replay.share > 0.0f && replay.to.size() == replay.from.size();
  const Eigen::Matrix4f to = replay.toWorld.toEigen();
  std::vector<PhVector3f> points(replay.from.size() / kPoint);
  for (size_t i = 0; i < points.size(); ++i) {
    PhVector3f at = PhRecordedPlaces::pointAt(replay.from, i);
    if (isBetween)
      at = PhVector3f(at + (PhRecordedPlaces::pointAt(replay.to, i) - at) *
                               replay.share);
    points[i] = through(to, at);
  }
  applyWorldVertices(points);
  return true;
}
