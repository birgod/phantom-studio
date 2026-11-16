#include "PhPclAsyncNode.hpp"

#include <reflection/PhReflection.hpp>
#include <scene/graph/PhGraphPort.hpp>

#include <chrono>

struct PhPclAsyncNode::Impl {
  const PhPointCloud *lastCloud = nullptr; // identity only; not dereferenced
  uint64_t lastRevision = ~uint64_t(0);
  std::chrono::steady_clock::time_point started;
  double milliseconds = 0.0;
  double finished = 0.0;
};

PhPclAsyncNode::PhPclAsyncNode() : _impl(std::make_unique<Impl>()) {
  setExecutionPolicy(PhGraphExecutionPolicy::EveryFrame);
  setTriggerPolicy(PhAsyncTriggerPolicy::IgnoreWhileRunning);
  addInput("pointCloud", "pointCloud");
}

PhPclAsyncNode::~PhPclAsyncNode() = default;

bool PhPclAsyncNode::prepareJob() {
  PhGraphPort *input = findInput("pointCloud");
  std::shared_ptr<const PhPointCloud> cloud =
      input ? input->value().getAs<PhPointCloud>() : nullptr;
  const bool asked = wantsRun();
  if (!cloud)
    return false;
  const uint64_t revision = getPropertyRevision();
  if (!asked && cloud.get() == _impl->lastCloud &&
      revision == _impl->lastRevision)
    return false;
  if (!snapshot(cloud))
    return false;
  _impl->lastCloud = cloud.get();
  _impl->lastRevision = revision;
  _impl->started = std::chrono::steady_clock::now();
  return true;
}

void PhPclAsyncNode::runJob() {
  compute();
  _impl->finished = std::chrono::duration<double, std::milli>(
                        std::chrono::steady_clock::now() - _impl->started)
                        .count();
}

void PhPclAsyncNode::publishResult() {
  _impl->milliseconds = _impl->finished;
  adopt();
}

void PhPclAsyncNode::onProcessTick() { publish(); }

void PhPclAsyncNode::onAsyncReset() {
  _impl->lastCloud = nullptr;
  _impl->lastRevision = ~uint64_t(0);
  _impl->milliseconds = 0.0;
  clear();
}

double PhPclAsyncNode::lastMilliseconds() const { return _impl->milliseconds; }

PH_REGISTRATION {
  PhType<PhPclAsyncNode>("PclAsyncNode")
      .module("PCL")
      .base_class<PhAsyncGraphNode>();
}
