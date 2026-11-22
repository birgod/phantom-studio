#include "scene/graph/nodes/cv/PhRegisterPointCloudsNode.hpp"

#include "core/PhPointCloud.hpp"
#include "core/PhTensor.hpp"
#include "math/PhQuaternion.hpp"
#include "reflection/PhReflection.hpp"
#include "scene/graph/PhGraphPort.hpp"

#include <algorithm>
#include <chrono>
#include <numbers>

namespace {

constexpr float kRadian = std::numbers::pi_v<float> / 180.0f;

std::shared_ptr<PhPointCloud> moved(const PhPointCloud &cloud,
                                    const Eigen::Matrix4f &transform) {
  const Eigen::Matrix3f turn = transform.topLeftCorner<3, 3>();
  const Eigen::Vector3f shift = transform.topRightCorner<3, 1>();
  std::vector<PhPointCloud::Point> points(cloud.getPointCount());
  for (uint32_t i = 0; i < cloud.getPointCount(); ++i) {
    PhPointCloud::Point &point = points[i];
    cloud.readPosition(i, point.position);
    cloud.readColor(i, point.color);
    cloud.readIntensity(i, point.intensity);
    point.position =
        PhVector3f(Eigen::Vector3f(turn * point.position.toEigen() + shift));
  }
  auto out = std::make_shared<PhPointCloud>();
  out->setPoints(points);
  return out;
}

} // namespace

struct PhRegisterPointCloudsNode::Impl {
  PhRegistrationSettings settings;

  // The job's.
  std::shared_ptr<const PhPointCloud> source, target;
  const PhPointCloud *lastSource = nullptr, *lastTarget = nullptr;
  uint64_t lastRevision = 0;
  PhRegistrationSettings jobSettings;

  PhRegistration found;
  std::shared_ptr<PhPointCloud> placed;
  double milliseconds = 0.0;
  std::string error;
};

PhRegisterPointCloudsNode::PhRegisterPointCloudsNode()
    : _impl(std::make_unique<Impl>()) {
  setName("Register Point Clouds");
  setTriggerPolicy(PhAsyncTriggerPolicy::IgnoreWhileRunning);
  addInput("source", "pointCloud");
  addInput("target", "pointCloud");
  addOutput("transform", "tensor");
  addOutput("position", "vec3");
  addOutput("rotation", "vec3");
  addOutput("pointCloud", "pointCloud");
  addOutput("found", "bool");
  addOutput("fitness", "number");
  addOutput("rmse", "number");
  addOutput("milliseconds", "number");
  addOutput("error", "string");
  addExecOutput("done");
}

PhRegisterPointCloudsNode::~PhRegisterPointCloudsNode() = default;

const std::string &PhRegisterPointCloudsNode::getMethod() const {
  return _impl->settings.method;
}

void PhRegisterPointCloudsNode::setMethod(const std::string &method) {
  if (_impl->settings.method == method)
    return;
  _impl->settings.method = method;
  notifyPropertyChanged("method");
}

std::string PhRegisterPointCloudsNode::getMethodListStr() const {
  std::string out;
  for (const std::string &name : phRegistrationMethodNames())
    out += (out.empty() ? "" : "\n") + name;
  return out;
}

float PhRegisterPointCloudsNode::getVoxel() const {
  return _impl->settings.voxel;
}

void PhRegisterPointCloudsNode::setVoxel(float metres) {
  metres = std::max(metres, 0.0005f);
  if (_impl->settings.voxel == metres)
    return;
  _impl->settings.voxel = metres;
  notifyPropertyChanged("voxel");
}

bool PhRegisterPointCloudsNode::getRefine() const {
  return _impl->settings.refine;
}

void PhRegisterPointCloudsNode::setRefine(bool refine) {
  if (_impl->settings.refine == refine)
    return;
  _impl->settings.refine = refine;
  notifyPropertyChanged("refine");
}

bool PhRegisterPointCloudsNode::getUpright() const {
  return _impl->settings.upright;
}

void PhRegisterPointCloudsNode::setUpright(bool upright) {
  if (_impl->settings.upright == upright)
    return;
  _impl->settings.upright = upright;
  notifyPropertyChanged("upright");
}

bool PhRegisterPointCloudsNode::prepareJob() {
  auto source = findInput("source")->value().getAs<PhPointCloud>();
  auto target = findInput("target")->value().getAs<PhPointCloud>();
  if (!source || !target)
    return false;
  const uint64_t revision = getPropertyRevision();
  if (source.get() == _impl->lastSource && target.get() == _impl->lastTarget &&
      revision == _impl->lastRevision)
    return false;
  _impl->lastSource = source.get();
  _impl->lastTarget = target.get();
  _impl->lastRevision = revision;
  _impl->source = std::move(source);
  _impl->target = std::move(target);
  _impl->jobSettings = _impl->settings;
  return true;
}

void PhRegisterPointCloudsNode::runJob() {
  Impl &d = *_impl;
  d.error.clear();
  d.placed = nullptr;
  const auto began = std::chrono::steady_clock::now();
  if (!phAlignPointClouds(*d.source, *d.target, d.jobSettings, {}, d.found,
                          d.error))
    d.found = {};
  else if (d.found.found)
    d.placed = moved(*d.source, d.found.transform.toEigen());
  d.milliseconds = std::chrono::duration<double, std::milli>(
                       std::chrono::steady_clock::now() - began)
                       .count();
  d.source = d.target = nullptr;
}

void PhRegisterPointCloudsNode::publishResult() {
  const PhRegistration &found = _impl->found;
  const Eigen::Matrix4f &m = found.transform.toEigen();
  // Row by row, as the matrix is written.
  float rows[16];
  for (int r = 0; r < 4; ++r)
    for (int c = 0; c < 4; ++c)
      rows[r * 4 + c] = m(r, c);
  const Eigen::Matrix3f turn = m.topLeftCorner<3, 3>();
  findOutput("transform")
      ->setValue(PhVariant(PhTensor::fromFloats({4, 4}, rows)));
  findOutput("position")
      ->setValue(PhVariant(
          std::make_shared<PhVector3f>(PhVector3f(m(0, 3), m(1, 3), m(2, 3)))));
  findOutput("rotation")
      ->setValue(PhVariant(std::make_shared<PhVector3f>(
          PhQuaternionf(Eigen::Quaternionf(turn)).toEulerYXZ() / kRadian)));
  findOutput("pointCloud")
      ->setValue(_impl->placed ? PhVariant(_impl->placed) : PhVariant());
  findOutput("found")->setValue(found.found);
  findOutput("fitness")->setValue(double(found.fitness));
  findOutput("rmse")->setValue(double(found.rmse));
  findOutput("milliseconds")->setValue(_impl->milliseconds);
  findOutput("error")->setValue(_impl->error);
  if (_impl->error.empty())
    trigger("done");
}

void PhRegisterPointCloudsNode::onAsyncReset() {
  _impl->lastSource = _impl->lastTarget = nullptr;
  _impl->source = _impl->target = nullptr;
}

PH_REGISTRATION {
  using N = PhRegisterPointCloudsNode;
  PhType<N>("RegisterPointCloudsNode")
      .type_meta(PhMeta::UsesProviders, "registration")
      .module("SceneGraph")
      .constructor<>()
      .base_class<PhAsyncGraphNode>()
      .type_meta(PhMeta::Category, "CV")
      .type_meta("label", std::string("Register Point Clouds"))
      .property(
          "method", [](const N &n) { return n.getMethod(); },
          [](N &n, const std::string &v) { n.setMethod(v); })
      .meta(PhMeta::ProviderKind, "registration")
      .meta("options_method", "getMethodListStr")
      .meta(PhMeta::Description,
            "The way of finding it. Empty is the first there is.")
      .method("getMethodListStr", &N::getMethodListStr)
      .meta(PhMeta::ReadOnly, true)
      .property("voxel", &N::getVoxel, &N::setVoxel)
      .meta(PhMeta::Unit, "m")
      .meta(PhMeta::Min, 0.0005f)
      .meta(PhMeta::Step, 0.01f)
      .meta(PhMeta::Description,
            "How finely both clouds are seen while their shapes are "
            "compared: 5 cm for a room, 5 mm for a part on a table.")
      .property("refine", &N::getRefine, &N::setRefine)
      .meta(PhMeta::Description,
            "Finishes with ICP on the clouds as they are, for an answer "
            "finer than the voxel.")
      .property("upright", &N::getUpright, &N::setUpright)
      .meta(PhMeta::Description,
            "Both clouds have y up (made with gravity, as a SLAM with an IMU "
            "makes its map): only a turn about y is looked for, and a match "
            "that tilts is not found.");
}
