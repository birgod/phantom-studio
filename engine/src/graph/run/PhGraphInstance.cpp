#include "graph/run/PhGraphInstance.hpp"

#include "graph/PhContainerNode.hpp"
#include "graph/PhGraphArchive.hpp"
#include "graph/PhGraphNode.hpp"
#include "graph/PhGraphRun.hpp"
#include "graph/run/PhGraphRunRecord.hpp"
#include "serialization/PhIdRemap.hpp"

#include <algorithm>

PhGraphInstance::PhGraphInstance(PhArchive graph, const std::string &name,
                                 std::shared_ptr<PhGraphRun> run)
    : _run(std::move(run)) {
  _ids = PhIdRemap::freshen(graph);
  if (_run->record) {
    std::unordered_map<std::string, std::string> files;
    files.reserve(_ids.size());
    for (const auto &[file, own] : _ids)
      files.emplace(own, file);
    _run->record->know(std::move(files));
  }
  _graph.setName(name);
  _graph.beginRun(_run);
  PhGraphArchive::loadGraph(_graph, graph);
}

PhGraphInstance::~PhGraphInstance() {
  // Stops what is still at work before its nodes go.
  _graph.stopNode();
  _graph.unloadNode();
}

PhGraphNode *PhGraphInstance::node(const std::string &id) const {
  const auto own = _ids.find(id);
  return own != _ids.end() ? _graph.findNodeRecursive(own->second) : nullptr;
}

std::string PhGraphInstance::ownId(const std::string &id) const {
  const auto own = _ids.find(id);
  return own != _ids.end() ? own->second : std::string();
}

std::string PhGraphInstance::fileId(const std::string &ownId) const {
  for (const PhGraphNode *node = _graph.findNodeRecursive(ownId); node;
       node = node->getParent())
    if (const auto id = std::ranges::find(
            _ids, node->getId(),
            [](const auto &entry) -> const auto & { return entry.second; });
        id != _ids.end())
      return id->first;
  return {};
}

void PhGraphInstance::open() {
  _graph.loadNode();
  _graph.startNode();
  _graph.updateNode(0.0);
}

void PhGraphInstance::begin(const PhGraphNode &node,
                            const std::function<void()> &fire) {
  if (_run->record)
    _run->record->begin();
  const auto now = PhGraphRunRecord::Clock::now();
  fire();
  if (_run->record)
    _run->record->ran(node, now, now);
}

bool PhGraphInstance::step(double deltaTime) {
  if (_ending) {
    if (_graph.isAnyGoing())
      _graph.updateNode(deltaTime);
    return !_graph.isAnyGoing();
  }
  if (_run->failed() || _run->stop.stop_requested() || _graph.isIdle())
    return true;
  _graph.updateNode(deltaTime);
  return false;
}

void PhGraphInstance::end() {
  if (!_ending)
    _graph.endGoing();
  _ending = true;
}
