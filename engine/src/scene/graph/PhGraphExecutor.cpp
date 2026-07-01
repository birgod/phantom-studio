#include "PhGraphExecutor.hpp"
#include "PhGraphConnection.hpp"
#include "PhGraphNode.hpp"
#include "PhGraphPort.hpp"
#include "PhGraphScene.hpp"
#include "PhVariant.hpp"
#include <deque>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace {

struct PhGraphPlan {
  std::unordered_map<PhGraphNode *, std::vector<PhGraphNode *>> dataDownstream;
  std::unordered_map<PhGraphPort *, PhGraphPort *> dataFeeders;
  std::unordered_map<PhGraphPort *, std::vector<PhGraphPort *>> execTargets;
  std::vector<PhGraphNode *> order;
};

struct PhGraphExecEvent {
  PhGraphPort *source = nullptr;
  PhGraphPort *target = nullptr;
  PhVariant value;
  uint64_t revision = 0;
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

    if (from->isExec()) {
      plan.execTargets[from].push_back(to);
      continue;
    }

    plan.dataFeeders[to] = from;
    auto *src = from->getNode();
    auto *dst = to->getNode();
    if (!src || !dst || src == dst)
      continue;

    plan.dataDownstream[src].push_back(dst);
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
    for (auto *next : plan.dataDownstream[node])
      if (--indegree[next] == 0)
        ready.push_back(next);
  }

  for (auto *node : scene.getNodes()) {
    if (processed.insert(node).second)
      plan.order.push_back(node);
  }

  return plan;
}

} // namespace

struct PhGraphExecutor::Impl {
  std::unordered_map<std::string, uint64_t> inputRevisions;
  std::unordered_map<std::string, uint64_t> execOutputRevisions;
  std::deque<PhGraphExecEvent> execQueue;
  std::deque<PhGraphExecEvent> nextExecQueue;
  PhGraphExecutionLimits limits;

  void pullDataInputs(PhGraphNode &node, const PhGraphPlan &plan) {
    for (auto *input : node.getInputs()) {
      if (!input->isData())
        continue;
      if (auto it = plan.dataFeeders.find(input);
          it != plan.dataFeeders.end() && it->second) {
        input->setValue(it->second->value());
      }
    }
  }

  bool consumeInputChanges(PhGraphNode &node, PhGraphPortKind kind) {
    bool changed = false;
    const std::string propertyKey = node.getId() + ":properties";
    const uint64_t propertyRevision = node.getPropertyRevision();
    auto [propertyIt, propertyInserted] =
        inputRevisions.emplace(propertyKey, propertyRevision);
    if (propertyInserted) {
      changed = true;
    } else if (propertyIt->second != propertyRevision) {
      changed = true;
      propertyIt->second = propertyRevision;
    }

    for (auto *input : node.getInputs()) {
      if (input->kind() != kind)
        continue;

      const uint64_t revision = input->revision();
      auto [it, inserted] = inputRevisions.emplace(input->getId(), revision);
      if (inserted) {
        changed = true;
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

  void pushExecEvent(std::deque<PhGraphExecEvent> &queue,
                     PhGraphExecEvent event) {
    for (auto &queued : queue) {
      if (queued.target == event.target) {
        queued = std::move(event);
        return;
      }
    }
    queue.push_back(std::move(event));
  }

  void enqueueExecOutputs(PhGraphNode &node, const PhGraphPlan &plan,
                          const std::unordered_set<PhGraphNode *> &ranNodes) {
    for (auto *output : node.getOutputs()) {
      if (!output->isExec())
        continue;

      const uint64_t revision = output->revision();
      auto [revisionIt, inserted] =
          execOutputRevisions.emplace(output->getId(), revision);
      if (inserted) {
        if (revision == 0)
          continue;
      } else if (revisionIt->second == revision) {
        continue;
      } else {
        revisionIt->second = revision;
      }

      auto targetsIt = plan.execTargets.find(output);
      if (targetsIt == plan.execTargets.end())
        continue;

      for (auto *target : targetsIt->second) {
        auto *targetNode = target ? target->getNode() : nullptr;
        PhGraphExecEvent event{output, target, output->value(), revision};
        if (!targetNode || ranNodes.find(targetNode) != ranNodes.end())
          pushExecEvent(nextExecQueue, std::move(event));
        else
          pushExecEvent(execQueue, std::move(event));
      }
    }
  }

  void carryDeferredExecEvents() {
    while (!nextExecQueue.empty()) {
      auto event = std::move(nextExecQueue.front());
      nextExecQueue.pop_front();
      pushExecEvent(execQueue, std::move(event));
    }
  }

  void drainExecQueue(const PhGraphPlan &plan,
                      std::unordered_set<PhGraphNode *> &ranNodes) {
    size_t processed = 0;
    while (!execQueue.empty() && processed < limits.maxExecEventsPerTick) {
      auto event = std::move(execQueue.front());
      execQueue.pop_front();

      auto *target = event.target;
      auto *targetNode = target ? target->getNode() : nullptr;
      if (!targetNode)
        continue;

      if (ranNodes.find(targetNode) != ranNodes.end()) {
        pushExecEvent(nextExecQueue, std::move(event));
        continue;
      }

      target->setValue(std::move(event.value));
      pullDataInputs(*targetNode, plan);
      targetNode->process();
      snapshotInputs(*targetNode);
      ranNodes.insert(targetNode);
      enqueueExecOutputs(*targetNode, plan, ranNodes);
      ++processed;
    }

    while (!execQueue.empty()) {
      auto event = std::move(execQueue.front());
      execQueue.pop_front();
      pushExecEvent(nextExecQueue, std::move(event));
    }
  }
};

PhGraphExecutor::PhGraphExecutor() : _impl(std::make_unique<Impl>()) {}
PhGraphExecutor::~PhGraphExecutor() = default;

void PhGraphExecutor::processAll(PhGraphScene &scene) {
  const PhGraphPlan plan = buildPlan(scene);
  _impl->carryDeferredExecEvents();
  std::unordered_set<PhGraphNode *> ranNodes;
  for (auto *node : plan.order) {
    _impl->pullDataInputs(*node, plan);
    node->process();
    _impl->snapshotInputs(*node);
    ranNodes.insert(node);
    _impl->enqueueExecOutputs(*node, plan, ranNodes);
  }
  _impl->drainExecQueue(plan, ranNodes);
}

void PhGraphExecutor::processNode(PhGraphScene &scene, PhGraphNode *node) {
  if (!node)
    return;
  const PhGraphPlan plan = buildPlan(scene);
  _impl->carryDeferredExecEvents();
  std::unordered_set<PhGraphNode *> ranNodes;
  _impl->pullDataInputs(*node, plan);
  node->process();
  _impl->snapshotInputs(*node);
  ranNodes.insert(node);
  _impl->enqueueExecOutputs(*node, plan, ranNodes);
  _impl->drainExecQueue(plan, ranNodes);
}

void PhGraphExecutor::update(PhGraphScene &scene,
                             const PhGraphFrameContext &context) {
  (void)context;
  const PhGraphPlan plan = buildPlan(scene);
  _impl->carryDeferredExecEvents();
  std::unordered_set<PhGraphNode *> ranNodes;
  for (auto *node : plan.order) {
    _impl->pullDataInputs(*node, plan);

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
      shouldProcess = false;
      break;
    case PhGraphExecutionPolicy::Manual:
      _impl->snapshotInputs(*node);
      break;
    }

    if (!shouldProcess && node->needsGraphTick())
      shouldProcess = true;

    if (shouldProcess) {
      node->process();
      _impl->snapshotInputs(*node);
      ranNodes.insert(node);
      _impl->enqueueExecOutputs(*node, plan, ranNodes);
    }
  }
  _impl->drainExecQueue(plan, ranNodes);
}

PhGraphExecutionLimits PhGraphExecutor::executionLimits() const {
  return _impl->limits;
}

void PhGraphExecutor::setExecutionLimits(const PhGraphExecutionLimits &limits) {
  _impl->limits = limits;
}

void PhGraphExecutor::reset() {
  _impl->inputRevisions.clear();
  _impl->execOutputRevisions.clear();
  _impl->execQueue.clear();
  _impl->nextExecQueue.clear();
}
