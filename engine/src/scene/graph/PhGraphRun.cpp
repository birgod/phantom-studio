#include "scene/graph/PhGraphRun.hpp"

#include "scene/graph/PhGraphNode.hpp"
#include "scene/graph/run/PhGraphRunRecord.hpp"

void PhGraphRun::give(const std::map<std::string, PhVariant> &values) {
  _given = true;
  for (const auto &[name, value] : values)
    _output[name] = value;
}

void PhGraphRun::fail(const PhGraphNode &node, std::string message) {
  if (failed())
    return;
  _failedNode = node.getId();
  _failedNodeName = node.getName();
  _failure = std::move(message);
  if (record)
    record->failed(node, _failure);
}

void PhGraphRun::clearFailure() {
  _failedNode.clear();
  _failedNodeName.clear();
  _failure.clear();
}

int PhGraphRun::depth() const {
  int depth = 0;
  for (const PhGraphRun *run = outer.get(); run; run = run->outer.get())
    ++depth;
  return depth;
}

void PhGraphRun::wake() {
  {
    std::lock_guard lock(_mutex);
    _wake = true;
  }
  _woken.notify_all();
  if (outer)
    outer->wake();
}

bool PhGraphRun::waitForWork(std::chrono::milliseconds most) {
  std::unique_lock lock(_mutex);
  const bool woken = _woken.wait_for(lock, stop, most, [&] { return _wake; });
  _wake = false;
  return woken;
}
