#include "graph/nodes/channels/PhMergeChannelsNode.hpp"

#include "graph/PhChannels.hpp"
#include "graph/PhGraphPort.hpp"
#include "reflection/PhReflection.hpp"

#include <algorithm>
#include <format>
#include <map>
#include <utility>
#include <vector>

struct PhMergeChannelsNode::Impl {
  explicit Impl(PhMergeChannelsNode *node) : status(node) {}

  std::string text = "in1, in2";
  std::vector<std::string> pins;
  PhStatus status;
  // Pins `inputNames` no longer names, to come back with their wires when it
  // does again.
  std::map<std::string, std::shared_ptr<PhGraphPort>> formerPins;
  // The names of the last answer, given again for as long as they are the same.
  std::shared_ptr<const PhChannels::Names> names;
};

PhMergeChannelsNode::PhMergeChannelsNode()
    : _impl(std::make_unique<Impl>(this)) {
  setName("Merge Channels");
  setExecutionPolicy(PhGraphExecutionPolicy::OnInputChanged);
  _impl->status.ok("Ready");
  addOutput("out", "channels");
  syncPins();
}

PhMergeChannelsNode::~PhMergeChannelsNode() = default;

const std::string &PhMergeChannelsNode::inputNames() const {
  return _impl->text;
}
void PhMergeChannelsNode::setInputNames(const std::string &names) {
  if (_impl->text == names)
    return;
  _impl->text = names;
  syncPins();
  notifyPropertyChanged("inputNames");
}

PhDiagnostic PhMergeChannelsNode::status() const { return _impl->status.get(); }

PhGraphPort *PhMergeChannelsNode::pinNamed(const std::string &name) const {
  for (PhGraphPort *port : inputs())
    if (port->name() == name && port->drivesProperty().empty())
      return port;
  return nullptr;
}

void PhMergeChannelsNode::syncPins() {
  _impl->pins.clear();
  for (const PhChannelPattern &word : PhChannelPattern::read(_impl->text))
    if (std::ranges::find(_impl->pins, word.word()) == _impl->pins.end())
      _impl->pins.push_back(word.word());

  // All of them, to be put back in the order of the text.
  for (PhGraphPort *port : inputs())
    if (port->drivesProperty().empty())
      _impl->formerPins[port->name()] = detachPort(port);
  for (const std::string &name : _impl->pins)
    if (auto former = _impl->formerPins.extract(name))
      addPort(std::move(former.mapped()));
    else
      addInput(name, "channels");
}

void PhMergeChannelsNode::process() {
  PhChannels::Names names;
  std::vector<double> values;
  std::string unread;
  for (const std::string &name : _impl->pins) {
    const PhGraphPort *port = pinNamed(name);
    if (!port || !port->value().isValid() || port->value().isNull())
      continue;
    const auto channels = PhChannels::from(port->value(), name);
    if (!channels) {
      if (unread.empty())
        unread = name;
      continue;
    }
    names.insert(names.end(), channels->names()->begin(),
                 channels->names()->end());
    values.insert(values.end(), channels->values().begin(),
                  channels->values().end());
  }
  if (unread.empty())
    _impl->status.ok("Ready");
  else
    _impl->status.error(std::format("{} is not numbers", unread));
  PhChannels::makeUnique(names);
  if (!_impl->names || *_impl->names != names)
    _impl->names = std::make_shared<const PhChannels::Names>(std::move(names));
  findOutput("out")->setValue(
      PhVariant(std::make_shared<PhChannels>(_impl->names, std::move(values))));
}

PH_REGISTRATION {
  PhType<PhMergeChannelsNode>("MergeChannelsNode")
      .module("Graph")
      .constructor<>()
      .base<PhGraphNode>()
      .typeMeta(PhMeta::Category, "Channels")
      .typeMeta(PhMeta::Label, "Merge Channels")
      .typeMeta(PhMeta::Description,
                "Puts numbers, vectors, lists of numbers and other channels "
                "together on one wire, each under a name.")
      .property("inputNames", &PhMergeChannelsNode::inputNames,
                &PhMergeChannelsNode::setInputNames)
      .meta(PhMeta::Description,
            "The names of the inputs, such as speed, position. A number is "
            "named after its input, a vector position.x and position.y, a "
            "list speed1 and speed2; channels keep the names they have.")
      .readOnlyProperty("status", &PhMergeChannelsNode::status)
      .meta(PhMeta::Description, "Whether all that comes in are numbers.");
}
