#include "PhPclAlignNode.hpp"

#include <core/PhColor.hpp>
#include <core/PhTensor.hpp>
#include <math/PhQuaternion.hpp>
#include <reflection/PhReflection.hpp>
#include <scene/graph/PhGraphPort.hpp>

#include <algorithm>
#include <numbers>

namespace {

constexpr float kRadian = std::numbers::pi_v<float> / 180.0f;

struct Answer {
  bool converged = false;
  PhMatrix4f transform = PhMatrix4f::Identity();
  PhVector3f position = PhVector3f(0.0f, 0.0f, 0.0f);
  PhVector3f rotation = PhVector3f(0.0f, 0.0f, 0.0f);
  double error = 0.0;
  std::shared_ptr<PhPointCloud> placed;
};

PhMatrix4f poseOf(const PhVector3f &position, const PhVector3f &degrees) {
  PhMatrix4f pose = PhMatrix4f::Identity();
  const PhQuaternionf turn = PhQuaternionf::fromEulerYXZ(degrees * kRadian);
  pose.toEigen().block<3, 3>(0, 0) = turn.toEigen().toRotationMatrix();
  pose.toEigen().block<3, 1>(0, 3) = position.toEigen();
  return pose;
}

// The shape's points where the transform puts them, in its colours.
std::shared_ptr<PhPointCloud> placedShape(const PhPointCloud &shape,
                                          const PhMatrix4f &transform) {
  std::vector<PhPointCloud::Point> points;
  points.reserve(shape.getPointCount());
  const Eigen::Matrix4f m = transform.toEigen();
  PhVector3f p;
  PhColor colour;
  for (uint32_t i = 0; i < shape.getPointCount(); ++i) {
    if (!shape.readPosition(i, p))
      continue;
    PhPointCloud::Point point;
    const Eigen::Vector4f moved =
        m * Eigen::Vector4f(p.x(), p.y(), p.z(), 1.0f);
    point.position = PhVector3f(moved.x(), moved.y(), moved.z());
    if (shape.readColor(i, colour))
      point.color = colour;
    points.push_back(point);
  }
  auto cloud = std::make_shared<PhPointCloud>();
  cloud->setPoints(points);
  return cloud;
}

} // namespace

struct PhPclAlignNode::Impl {
  // Graph thread.
  const PhPointCloud *lastReference = nullptr; // identity only
  uint64_t lastReset = 0;
  bool resetSeen = false;
  bool restart = true;

  // Snapshot.
  std::shared_ptr<const PhPointCloud> scan;
  std::shared_ptr<const PhPointCloud> reference;
  PhPcl::AlignSettings settings;
  PhMatrix4f guess = PhMatrix4f::Identity();
  bool startOver = true;
  bool followOn = true;

  // The worker's alone: where the last run ended.
  bool hasLast = false;
  PhMatrix4f last = PhMatrix4f::Identity();

  Answer result;
  Answer shown;
};

PhPclAlignNode::PhPclAlignNode() : _impl(std::make_unique<Impl>()) {
  setName("Align Point Clouds");
  addInput("reference", "pointCloud");
  addInput("position", "vec3");
  addInput("rotation", "vec3");
  addInput("reset", "exec");
  addOutput("transform", "tensor");
  addOutput("position", "vec3");
  addOutput("rotation", "vec3");
  addOutput("pointCloud", "pointCloud");
  addOutput("error", "number");
  addOutput("converged", "bool");
  addOutput("milliseconds", "number");
}

PhPclAlignNode::~PhPclAlignNode() = default;

bool PhPclAlignNode::wantsRun() {
  const auto shape = findInput("reference")->value().getAs<PhPointCloud>();
  if (shape.get() != _impl->lastReference) {
    _impl->lastReference = shape.get();
    _impl->restart = true;
  }
  PhGraphPort *reset = findInput("reset");
  if (_impl->resetSeen && reset->revision() != _impl->lastReset)
    _impl->restart = true;
  _impl->lastReset = reset->revision();
  _impl->resetSeen = true;
  return _impl->restart;
}

bool PhPclAlignNode::snapshot(
    const std::shared_ptr<const PhPointCloud> &cloud) {
  _impl->reference = findInput("reference")->value().getAs<PhPointCloud>();
  if (!_impl->reference)
    return false;
  _impl->scan = cloud;
  _impl->settings = settings;
  _impl->followOn = followOn;
  const auto position = findInput("position")->value().getAs<PhVector3f>();
  const auto rotation = findInput("rotation")->value().getAs<PhVector3f>();
  _impl->guess = poseOf(position ? *position : PhVector3f(0.0f, 0.0f, 0.0f),
                        rotation ? *rotation : PhVector3f(0.0f, 0.0f, 0.0f));
  _impl->startOver = _impl->restart;
  _impl->restart = false;
  return true;
}

void PhPclAlignNode::compute() {
  if (_impl->startOver)
    _impl->hasLast = false;
  const PhMatrix4f from =
      _impl->followOn && _impl->hasLast ? _impl->last : _impl->guess;
  const PhPcl::Alignment found =
      PhPcl::align(*_impl->reference, *_impl->scan, from, _impl->settings);
  Answer answer;
  answer.converged = found.converged;
  answer.error = found.error;
  answer.transform = found.converged ? found.transform : from;
  if (found.converged) {
    _impl->last = found.transform;
    _impl->hasLast = true;
  }
  const Eigen::Matrix4f &m = answer.transform.toEigen();
  answer.position = PhVector3f(m(0, 3), m(1, 3), m(2, 3));
  const Eigen::Matrix3f turn = m.block<3, 3>(0, 0);
  answer.rotation =
      PhQuaternionf(Eigen::Quaternionf(turn)).toEulerYXZ() / kRadian;
  answer.placed = placedShape(*_impl->reference, answer.transform);
  _impl->result = std::move(answer);
  _impl->scan.reset();
  _impl->reference.reset();
}

void PhPclAlignNode::adopt() { _impl->shown = std::move(_impl->result); }

void PhPclAlignNode::publish() {
  const Answer &a = _impl->shown;
  // Row by row, as the matrix is written.
  float rows[16];
  for (int r = 0; r < 4; ++r)
    for (int c = 0; c < 4; ++c)
      rows[r * 4 + c] = a.transform.toEigen()(r, c);
  findOutput("transform")
      ->setValue(PhVariant(PhTensor::fromFloats({4, 4}, rows)));
  findOutput("position")
      ->setValue(PhVariant(std::make_shared<PhVector3f>(a.position)));
  findOutput("rotation")
      ->setValue(PhVariant(std::make_shared<PhVector3f>(a.rotation)));
  findOutput("pointCloud")
      ->setValue(a.placed ? PhVariant(a.placed) : PhVariant());
  findOutput("error")->setValue(a.error);
  findOutput("converged")->setValue(a.converged);
  findOutput("milliseconds")->setValue(lastMilliseconds());
}

void PhPclAlignNode::clear() {
  _impl->shown = {};
  _impl->lastReference = nullptr;
  _impl->restart = true;
}

PH_REGISTRATION {
  PhEnum<PhPcl::AlignMethod>("PclAlignMethod")
      .module("PCL")
      .value("PointToPoint", PhPcl::AlignMethod::PointToPoint)
      .value("PointToPlane", PhPcl::AlignMethod::PointToPlane)
      .value("Generalized", PhPcl::AlignMethod::Generalized);

  using N = PhPclAlignNode;
  PhType<N>("PclAlignNode")
      .module("PCL")
      .constructor<>()
      .base_class<PhPclAsyncNode>()
      .type_meta(PhMeta::Category, "CV")
      .type_meta("label", std::string("Align Point Clouds"))
      .property(
          "method",
          [](const N &n) { return static_cast<int>(n.settings.method); },
          [](N &n, int v) {
            n.settings.method = static_cast<PhPcl::AlignMethod>(std::clamp(
                v, 0, static_cast<int>(PhPcl::AlignMethod::Generalized)));
            n.noteSetting("method");
          })
      .meta(PhMeta::Enum, "PclAlignMethod")
      .meta(PhMeta::Description,
            "Point to point (plain ICP), point to plane (fewer steps on flat "
            "surfaces) or plane to plane (Generalized ICP).")
      .property(
          "leafSize", [](const N &n) { return n.settings.leafSize; },
          [](N &n, float v) {
            n.settings.leafSize = std::max(0.0f, v);
            n.noteSetting("leafSize");
          })
      .meta(PhMeta::Min, 0.0f)
      .meta(PhMeta::Step, 0.001f)
      .meta(PhMeta::Description,
            "Metres between the points both clouds are thinned to. 0 keeps "
            "them all.")
      .property(
          "maxDistance", [](const N &n) { return n.settings.maxDistance; },
          [](N &n, float v) {
            n.settings.maxDistance = std::max(0.0001f, v);
            n.noteSetting("maxDistance");
          })
      .meta(PhMeta::Min, 0.0001f)
      .meta(PhMeta::Step, 0.01f)
      .meta(PhMeta::Description,
            "Metres apart that a point of the shape and one of the cloud can "
            "still be the same place. More than the guess is off by.")
      .property(
          "iterations", [](const N &n) { return n.settings.iterations; },
          [](N &n, int v) {
            n.settings.iterations = std::max(1, v);
            n.noteSetting("iterations");
          })
      .meta(PhMeta::Min, 1)
      .meta(PhMeta::Description, "The most steps one run takes.")
      .property(
          "followOn", [](const N &n) { return n.followOn; },
          [](N &n, bool v) {
            n.followOn = v;
            n.noteSetting("followOn");
          })
      .meta(PhMeta::Description,
            "Start each run from where the last ended, following the shape as "
            "it moves. Off: always from the guess.");
}
