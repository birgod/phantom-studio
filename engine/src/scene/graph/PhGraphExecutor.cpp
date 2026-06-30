#include "PhGraphExecutor.hpp"
#include "PhGraphConnection.hpp"
#include "PhGraphNode.hpp"
#include "PhGraphPort.hpp"
#include "PhGraphScene.hpp"
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace {

struct PhGraphPlan {
  std::unordered_map<PhGraphNode *, std::vector<PhGraphNode *>> downstream;
  std::unordered_map<PhGraphPort *, PhGraphPort *> feeders;
  std::vector<PhGraphNode *> order;
};

PhGraphPlan buildPlan(PhGraphScene &scene) {
  PhGraphPlan plan;
  std::unordered_map<PhGraphNode *, int> indegree;

  for (auto *node : scene.getNodes())
    indegree[node] = 0;

  for (auto *connection : scene.getConnections()) {
    auto *from = connection->fromPort();
    auto *to = connection->toPort();
    if (!from || !to)
      continue;

    plan.feeders[to] = from;
    auto *src = from->getNode();
    auto *dst = to->getNode();
    if (!src || !dst || src == dst)
      continue;

    plan.downstream[src].push_back(dst);
    ++indegree[dst];
  }

  std::vector<PhGraphNode *> ready;
  for (auto &[node, degree] : indegree)
    if (degree == 0)
      ready.push_back(node);

  std::unordered_set<PhGraphNode *> processed;
  while (!ready.empty()) {
    auto *node = ready.back();
    ready.pop_back();
    if (!processed.insert(node).second)
      continue;

    plan.order.push_back(node);
    for (auto *next : plan.downstream[node])
      if (--indegree[next] == 0)
        ready.push_back(next);
  }

  return plan;
}

} // namespace

struct PhGraphExecutor::Impl {
  std::unordered_map<std::string, uint64_t> inputRevisions;

  void pullInputs(PhGraphNode &node, const PhGraphPlan &plan) {
    for (auto *input : node.getInputs()) {
      if (auto it = plan.feeders.find(input);
          it != plan.feeders.end() && it->second) {
        input->setValue(it->second->value());
      }
    }
  }

  bool consumeInputChanges(PhGraphNode &node, PhGraphPortKind kind) {
    bool changed = false;
    for (auto *input : node.getInputs()) {
      if (input->kind() != kind)
        continue;

      const uint64_t revision = input->revision();
      auto [it, inserted] = inputRevisions.emplace(input->getId(), revision);
      if (inserted) {
        changed = revision != 0;
      } else if (it->second != revision) {
        changed = true;
        it->second = revision;
      }
    }
    return changed;
  }

  void snapshotInputs(PhGraphNode &node) {
    for (auto *input : node.getInputs())
      inputRevisions[input->getId()] = input->revision();
  }
};

PhGraphExecutor::PhGraphExecutor() : _impl(std::make_unique<Impl>()) {}
PhGraphExecutor::~PhGraphExecutor() = default;

void PhGraphExecutor::processAll(PhGraphScene &scene) {
  const PhGraphPlan plan = buildPlan(scene);
  for (auto *node : plan.order) {
    _impl->pullInputs(*node, plan);
    node->process();
    _impl->snapshotInputs(*node);
  }
}

void PhGraphExecutor::update(PhGraphScene &scene,
                             const PhGraphFrameContext &context) {
  (void)context;
  const PhGraphPlan plan = buildPlan(scene);
  for (auto *node : plan.order) {
    _impl->pullInputs(*node, plan);

    bool shouldProcess = false;
    switch (node->executionPolicy()) {
    case PhGraphExecutionPolicy::EveryFrame:
      shouldProcess = true;
      _impl->snapshotInputs(*node);
      break;
    case PhGraphExecutionPolicy::OnInputChanged:
      shouldProcess = _impl->consumeInputChanges(*node, PhGraphPortKind::Data);
      break;
    case PhGraphExecutionPolicy::OnExecute:
      shouldProcess = _impl->consumeInputChanges(*node, PhGraphPortKind::Exec);
      break;
    case PhGraphExecutionPolicy::Manual:
      _impl->snapshotInputs(*node);
      break;
    }

    if (!shouldProcess && node->needsGraphTick())
      shouldProcess = true;

    if (shouldProcess)
      node->process();
  }
}

void PhGraphExecutor::reset() { _impl->inputRevisions.clear(); }
