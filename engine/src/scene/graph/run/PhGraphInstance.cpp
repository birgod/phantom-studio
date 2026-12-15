#include "scene/graph/run/PhGraphInstance.hpp"

#include "scene/PhSceneIdRemap.hpp"
#include "scene/graph/PhGraphArchive.hpp"
#include "scene/graph/PhGraphNode.hpp"
#include "scene/graph/PhGraphRun.hpp"
#include "scene/graph/PhGroupNode.hpp"
#include "scene/graph/run/PhGraphRunRecord.hpp"

#include <algorithm>

PhGraphInstance::PhGraphInstance(PhArchive graph, const std::string &name,
                                 std::shared_ptr<PhGraphRun> run)
    : _run(std::move(run)) {
  _ids = PhSceneIdRemap::freshen(graph);
  if (_run->record) {
    std::unordered_map<std::string, std::string> files;
    files.reserve(_ids.size());
    for (const auto &[file, own] : _ids)
      files.emplace(own, file);
    _run->record->know(std::move(files));
  }
  _scene.setName(name);
  _scene.beginRun(_run);
  PhGraphArchive::loadScene(_scene, graph);
}

PhGraphInstance::~PhGraphInstance() {
  // Stops what is still at work before its nodes go.
  _scene.stop();
  _scene.unload();
}

PhGraphNode *PhGraphInstance::node(const std::string &id) const {
  const auto own = _ids.find(id);
  return own != _ids.end() ? _scene.findNodeRecursive(own->second) : nullptr;
}

std::string PhGraphInstance::ownId(const std::string &id) const {
  const auto own = _ids.find(id);
  return own != _ids.end() ? own->second : std::string();
}

std::string PhGraphInstance::fileId(const std::string &ownId) const {
  for (const PhGraphNode *node = _scene.findNodeRecursive(ownId); node;
       node = node->getParent())
    if (const auto id = std::ranges::find(
            _ids, node->getId(),
            [](const auto &entry) -> const auto & { return entry.second; });
        id != _ids.end())
      return id->first;
  return {};
}

void PhGraphInstance::open() {
  _scene.load();
  _scene.start();
  _scene.update(0.0);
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
    if (_scene.isAnyGoing())
      _scene.update(deltaTime);
    return !_scene.isAnyGoing();
  }
  if (_run->failed() || _run->stop.stop_requested() || _scene.isIdle())
    return true;
  _scene.update(deltaTime);
  return false;
}

void PhGraphInstance::end() {
  if (!_ending)
    _scene.endGoing();
  _ending = true;
}
