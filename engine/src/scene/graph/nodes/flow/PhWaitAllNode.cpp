#include "scene/graph/nodes/flow/PhWaitAllNode.hpp"

#include "reflection/PhReflection.hpp"
#include "scene/graph/PhGraphConnection.hpp"
#include "scene/graph/PhGraphContainer.hpp"
#include "scene/graph/PhGraphPort.hpp"

#include <algorithm>
#include <map>
#include <set>
#include <string>
#include <utility>
#include <vector>

struct PhWaitAllNode::Impl {
  int branches = 2;
  std::map<std::string, uint64_t> seen; // the pulses, by pin
  std::set<std::string> came;

  static std::string nameOf(int input) {
    return "in" + std::to_string(input + 1);
  }

  // The inputs something is wired to, with what it is from.
  static std::vector<std::pair<std::string, const PhGraphPort *>>
  wired(const PhWaitAllNode &node) {
    std::vector<std::pair<std::string, const PhGraphPort *>> pins;
    if (const auto *container = node.owningContainer())
      for (const auto *wire : container->connectionsForNode(&node))
        if (wire->toPort() && wire->toPort()->getNode() == &node)
          pins.emplace_back(wire->toPort()->getName(), wire->fromPort());
    return pins;
  }
};

PhWaitAllNode::PhWaitAllNode() : _impl(std::make_unique<Impl>()) {
  setName("Wait All");
  setExecutionPolicy(PhGraphExecutionPolicy::OnExecute);
  addExecInput(Impl::nameOf(0));
  addExecInput(Impl::nameOf(1));
  addExecOutput("done");
}

PhWaitAllNode::~PhWaitAllNode() = default;

int PhWaitAllNode::branches() const { return _impl->branches; }
void PhWaitAllNode::setBranches(int count) {
  count = std::clamp(count, 2, 16);
  if (_impl->branches == count)
    return;
  for (int i = _impl->branches; i < count; ++i)
    if (!findInput(Impl::nameOf(i)))
      addExecInput(Impl::nameOf(i));
  for (int i = count; i < _impl->branches; ++i)
    if (auto *port = findInput(Impl::nameOf(i)))
      removePort(port);
  _impl->branches = count;
  notifyPropertyChanged("branches");
}

bool PhWaitAllNode::isWaiting() const { return !_impl->came.empty(); }

std::string PhWaitAllNode::waitsFor() const {
  std::string missing;
  if (isWaiting())
    for (const auto &[name, from] : Impl::wired(*this))
      if (!_impl->came.contains(name))
        missing +=
            (missing.empty() ? "" : ", ") + name +
            (from && from->getNode() ? " (" + from->getNode()->getName() +
                                           ": " + from->getName() + ")"
                                     : "");
  return missing.empty() ? std::string()
                         : "\"" + getName() + "\" waits for " + missing;
}

void PhWaitAllNode::process() {
  for (const auto *input : getInputs())
    if (std::exchange(_impl->seen[input->getName()], input->revision()) !=
        input->revision())
      _impl->came.insert(input->getName());
  const auto wired = Impl::wired(*this);
  if (_impl->came.empty() || !std::ranges::all_of(wired, [&](const auto &pin) {
        return _impl->came.contains(pin.first);
      }))
    return;
  _impl->came.clear();
  trigger("done");
}

void PhWaitAllNode::onStart() {
  _impl->came.clear();
  for (const auto *input : getInputs())
    _impl->seen[input->getName()] = input->revision();
}

PH_REGISTRATION {
  PhType<PhWaitAllNode>("WaitAllNode")
      .module("SceneGraph")
      .constructor<>()
      .base_class<PhGraphNode>()
      .type_meta(PhMeta::Category, "Flow")
      .type_meta("label", std::string("Wait All"))
      .type_meta(PhMeta::Description,
                 "Goes on once every input something is wired to has had its "
                 "pulse: work that goes on side by side, and what needs all "
                 "of it. For branches of which only one comes, wire both to "
                 "the same input instead.")
      .property("branches", &PhWaitAllNode::branches,
                &PhWaitAllNode::setBranches)
      .meta(PhMeta::Min, 2)
      .meta(PhMeta::Max, 16)
      .meta(PhMeta::Description, "How many inputs it has.")
      .readonly_property("waitsFor", &PhWaitAllNode::waitsFor)
      .meta(PhMeta::Description, "What has not come yet.");
}
