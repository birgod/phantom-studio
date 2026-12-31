#include "scene/3d/PhCachedSimulation3d.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace {

constexpr float kPerTurn = 131072.0f;

int32_t whole(float value, float per) {
  const double scaled = double(value) * double(per);
  return std::isfinite(scaled) ? static_cast<int32_t>(std::llround(std::clamp(
                                     scaled, -2147483000.0, 2147483000.0)))
                               : 0;
}

int32_t numberAt(std::span<const uint8_t> bytes, size_t index) {
  int32_t number = 0;
  if ((index + 1) * 4 <= bytes.size())
    std::memcpy(&number, bytes.data() + index * 4, 4);
  return number;
}

PhRecordedPlaces::Pose readPose(std::span<const uint8_t> bytes, size_t number) {
  const size_t at = number * PhRecordedPlaces::PoseStride;
  PhRecordedPlaces::Pose pose;
  pose.isThere = numberAt(bytes, at) != 0;
  if (!pose.isThere)
    return pose;
  for (int i = 0; i < 3; ++i)
    pose.position[i] = static_cast<float>(numberAt(bytes, at + 1 + i) /
                                          double(PhRecordedPlaces::PerMetre));
  Eigen::Quaternionf turn;
  turn.w() = static_cast<float>(numberAt(bytes, at + 4)) / kPerTurn;
  turn.x() = static_cast<float>(numberAt(bytes, at + 5)) / kPerTurn;
  turn.y() = static_cast<float>(numberAt(bytes, at + 6)) / kPerTurn;
  turn.z() = static_cast<float>(numberAt(bytes, at + 7)) / kPerTurn;
  if (!(turn.norm() > 0.5f))
    turn.setIdentity();
  pose.rotation = PhQuaternionf(turn.normalized());
  return pose;
}

} // namespace

void PhRecordedPlaces::addPoint(std::vector<int32_t> &out,
                                const PhVector3f &point) {
  for (int i = 0; i < 3; ++i)
    out.push_back(whole(point[i], PerMetre));
}

PhVector3f PhRecordedPlaces::pointAt(std::span<const uint8_t> bytes,
                                     size_t number) {
  PhVector3f point;
  for (int i = 0; i < 3; ++i)
    point[i] =
        static_cast<float>(numberAt(bytes, number * 3 + i) / double(PerMetre));
  return point;
}

PhRecordedPlaces::Pose
PhRecordedPlaces::Pose::in(const PhMatrix4f &matrix) const {
  const Eigen::Matrix4f m = matrix.toEigen();
  Pose out = *this;
  out.position = PhVector3f(
      Eigen::Vector3f((m * position.toEigen().homogeneous()).head<3>()));
  const Eigen::Matrix3f linear = m.topLeftCorner<3, 3>();
  if (linear.isIdentity(1e-6f))
    return out;
  const Eigen::Vector3f lengths =
      linear.colwise().norm().cwiseMax(Eigen::RowVector3f::Constant(1e-20f));
  Eigen::Matrix3f turn = linear * lengths.cwiseInverse().asDiagonal();
  // One that mirrors turns nothing.
  if (turn.determinant() > 0.0f)
    out.rotation = PhQuaternionf(Eigen::Quaternionf(
        (Eigen::Quaternionf(turn) * rotation.toEigen()).normalized()));
  return out;
}

void PhRecordedPlaces::addPose(std::vector<int32_t> &out, const Pose &pose) {
  if (!pose.isThere) {
    out.insert(out.end(), PoseStride, 0);
    return;
  }
  out.push_back(1);
  addPoint(out, pose.position);
  Eigen::Quaternionf turn = pose.rotation.toEigen().normalized();
  // Of the two that are the same turn, always the same one.
  if (turn.w() < 0.0f)
    turn.coeffs() *= -1.0f;
  for (const float part : {turn.w(), turn.x(), turn.y(), turn.z()})
    out.push_back(whole(part, kPerTurn));
}

PhRecordedPlaces::Pose
PhRecordedPlaces::poseAt(const PhCachedSimulation3d::Replay &replay,
                         size_t number) {
  Pose pose = readPose(replay.from, number);
  if (!pose.isThere)
    return pose;
  if (const Pose next = readPose(replay.to, number);
      next.isThere && replay.share > 0.0f) {
    pose.position = PhVector3f(Eigen::Vector3f(
        pose.position.toEigen() +
        (next.position.toEigen() - pose.position.toEigen()) * replay.share));
    pose.rotation = PhQuaternionf(
        pose.rotation.toEigen().slerp(replay.share, next.rotation.toEigen()));
  }
  return pose.in(replay.toWorld);
}

std::vector<uint8_t>
PhRecordedPlaces::bytesOf(const std::vector<int32_t> &numbers) {
  std::vector<uint8_t> bytes(numbers.size() * 4);
  if (!bytes.empty())
    std::memcpy(bytes.data(), numbers.data(), bytes.size());
  return bytes;
}
