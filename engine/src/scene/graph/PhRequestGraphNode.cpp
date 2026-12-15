#include "scene/graph/PhRequestGraphNode.hpp"

#include "math/PhMath.hpp"
#include "reflection/PhReflection.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <mutex>

struct PhRequestGraphNode::Impl {
  // Read by the worker while the properties may be edited.
  std::atomic<int> retries{0};
  std::atomic<float> retryDelay{1.0f};
  std::atomic<int> attempts{0};
  float askAgainAfter = 0.0f; // worker
  std::stop_source stop;
};

PhRequestGraphNode::PhRequestGraphNode() : _impl(std::make_unique<Impl>()) {}
PhRequestGraphNode::~PhRequestGraphNode() = default;

int PhRequestGraphNode::retries() const { return _impl->retries; }
void PhRequestGraphNode::setRetries(int retries) {
  retries = std::clamp(retries, 0, 20);
  if (_impl->retries.exchange(retries) != retries)
    notifyPropertyChanged("retries");
}

float PhRequestGraphNode::retryDelay() const { return _impl->retryDelay; }
void PhRequestGraphNode::setRetryDelay(float seconds) {
  seconds = std::clamp(seconds, 0.0f, 3600.0f);
  if (fuzzyEqual(_impl->retryDelay.load(), seconds))
    return;
  _impl->retryDelay = seconds;
  notifyPropertyChanged("retryDelay");
}

int PhRequestGraphNode::attempts() const { return _impl->attempts; }

std::stop_token PhRequestGraphNode::stopToken() const {
  return _impl->stop.get_token();
}

void PhRequestGraphNode::askAgainAfter(float seconds) {
  _impl->askAgainAfter = std::min(seconds, 120.0f);
}

void PhRequestGraphNode::runJob() {
  const std::stop_token stop = stopToken();
  const int most = 1 + _impl->retries;
  auto wait = std::chrono::duration<float>(_impl->retryDelay.load());
  std::mutex mutex;
  std::condition_variable_any stopped;
  for (int attempt = 1;; ++attempt, wait *= 2) {
    _impl->attempts = attempt;
    _impl->askAgainAfter = 0.0f;
    if (runRequest() != PhRequestOutcome::TryAgain || attempt >= most ||
        stop.stop_requested())
      return;
    std::unique_lock lock(mutex);
    stopped.wait_for(
        lock, stop,
        std::max(wait, std::chrono::duration<float>(_impl->askAgainAfter)),
        [] { return false; });
    if (stop.stop_requested())
      return;
  }
}

void PhRequestGraphNode::onStart() {
  PhAsyncGraphNode::onStart();
  _impl->stop = std::stop_source();
}

void PhRequestGraphNode::onStop() {
  _impl->stop.request_stop();
  PhAsyncGraphNode::onStop();
}

PH_REGISTRATION {
  PhType<PhRequestGraphNode>("RequestGraphNode")
      .module("SceneGraph")
      .base_class<PhAsyncGraphNode>()
      .property("retries", &PhRequestGraphNode::retries,
                &PhRequestGraphNode::setRetries)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 20)
      .meta(PhMeta::Description,
            "How many more times to ask when the other side is busy or cannot "
            "be reached. What would fail again (a bad address, an error in "
            "the request) is not asked again.")
      .property("retryDelay", &PhRequestGraphNode::retryDelay,
                &PhRequestGraphNode::setRetryDelay)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Unit, "s")
      .meta(PhMeta::Description,
            "Seconds before asking again; each time after waits twice as "
            "long.")
      .readonly_property("attempts", &PhRequestGraphNode::attempts)
      .meta(PhMeta::Description, "How many times the last request was asked.");
}
