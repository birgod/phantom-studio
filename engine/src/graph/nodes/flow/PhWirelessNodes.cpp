#include "graph/nodes/flow/PhWirelessNodes.hpp"

#include "graph/PhContainerNode.hpp"
#include "graph/PhGraph.hpp"
#include "graph/PhGraphContainer.hpp"
#include "graph/PhSignalGraphNode.hpp"
#include "graph/nodes/music/PhVoicesNode.hpp"
#include "graph/nodes/signal/PhSpectralNode.hpp"
#include "reflection/PhReflection.hpp"

#include <algorithm>
#include <format>
#include <set>

struct PhWirelessNode::Impl {
  std::string channel;
  PhWirelessKind carries = PhWirelessKind::Value;
};

namespace {

const char *typeOf(PhWirelessKind kind) {
  switch (kind) {
  case PhWirelessKind::Signal:
    return PhSignalGraphNode::kSignalType;
  case PhWirelessKind::Notes:
    return PhSignalGraphNode::kEventsType;
  default:
    return "any";
  }
}

// Whether what is in it finds no other end outside.
bool isApart(const PhContainerNode &group, bool sound) {
  return group.runsApart() ||
         (sound && (dynamic_cast<const PhVoicesNode *>(&group) ||
                    dynamic_cast<const PhSpectralNode *>(&group)));
}

void collect(const PhGraphContainer &contents, bool sound,
             std::vector<const PhWirelessNode *> &found) {
  for (const PhGraphNode *node : contents.nodes())
    if (const auto *wireless = dynamic_cast<const PhWirelessNode *>(node))
      found.push_back(wireless);
    else if (const auto *group = dynamic_cast<const PhContainerNode *>(node);
             group && !isApart(*group, sound))
      collect(group->container(), sound, found);
}

bool isPair(const PhWirelessNode &a, const PhWirelessNode &b) {
  return a.sends() != b.sends() && a.carries() == b.carries() &&
         !a.channel().empty() && a.channel() == b.channel();
}

} // namespace

PhWirelessNode::PhWirelessNode(const std::string &name)
    : _impl(std::make_unique<Impl>()) {
  setName(name);
  // It is never run: see the class.
  setExecutionPolicy(PhGraphExecutionPolicy::Manual);
}

PhWirelessNode::~PhWirelessNode() = default;

const std::string &PhWirelessNode::channel() const { return _impl->channel; }
void PhWirelessNode::setChannel(const std::string &name) {
  if (_impl->channel == name)
    return;
  _impl->channel = name;
  notifyPropertyChanged("channel");
}

PhWirelessKind PhWirelessNode::carries() const { return _impl->carries; }
void PhWirelessNode::setCarries(PhWirelessKind kind) {
  if (_impl->carries == kind)
    return;
  _impl->carries = kind;
  // Another kind of wire goes to it: the ones it has do not.
  if (PhGraphPort *old = pin())
    removePort(old);
  makePin();
  notifyPropertyChanged("carries");
}

bool PhWirelessNode::isSound() const {
  return _impl->carries == PhWirelessKind::Signal ||
         _impl->carries == PhWirelessKind::Notes;
}

PhGraphPort *PhWirelessNode::pin() const {
  return sends() ? findInput("in") : findOutput("out");
}

void PhWirelessNode::makePin() {
  const bool pulse = _impl->carries == PhWirelessKind::Pulse;
  if (sends())
    pulse ? addExecInput("in") : addInput("in", typeOf(_impl->carries));
  else
    pulse ? addExecOutput("out") : addOutput("out", typeOf(_impl->carries));
}

std::vector<const PhWirelessNode *> PhWirelessNode::inReach() const {
  std::vector<const PhWirelessNode *> found;
  const PhContainerNode *around = parent();
  while (around && !isApart(*around, isSound()))
    around = around->parent();
  if (around)
    collect(around->container(), isSound(), found);
  else if (graph())
    collect(graph()->rootContainer(), isSound(), found);
  return found;
}

std::string PhWirelessNode::channelOptions() const {
  std::set<std::string> names;
  for (const PhWirelessNode *each : inReach())
    if (each->sends() != sends() && each->carries() == carries() &&
        !each->channel().empty())
      names.insert(each->channel());
  std::string options;
  for (const std::string &name : names)
    options += name + "\n";
  return options;
}

PhDiagnostic PhWirelessNode::status() const {
  if (_impl->channel.empty())
    return PhDiagnostic::warning("No name: give it the one of the other end");
  const auto around = inReach();
  const auto others = std::ranges::count_if(
      around, [&](const auto *each) { return isPair(*this, *each); });
  if (others == 0)
    return PhDiagnostic::warning(std::format("Nothing in reach {} {}",
                                             sends() ? "receives" : "sends",
                                             _impl->channel));
  const auto senders = std::ranges::count_if(around, [&](const auto *each) {
    return each->sends() && each->carries() == carries() &&
           each->channel() == _impl->channel;
  });
  if (carries() == PhWirelessKind::Value && senders > 1)
    return PhDiagnostic::warning(
        std::format("{} send {}: only the first one's value arrives", senders,
                    _impl->channel));
  return PhDiagnostic::ok("Ready");
}

PhSendNode::PhSendNode() : PhWirelessNode("Send") { makePin(); }
PhReceiveNode::PhReceiveNode() : PhWirelessNode("Receive") { makePin(); }

std::vector<
    std::pair<const PhWirelessNode *, std::vector<const PhWirelessNode *>>>
phWirelessLinks(std::span<PhGraphNode *const> nodes) {
  std::vector<const PhWirelessNode *> ends;
  for (const PhGraphNode *node : nodes)
    if (const auto *end = dynamic_cast<const PhWirelessNode *>(node))
      ends.push_back(end);
  std::vector<
      std::pair<const PhWirelessNode *, std::vector<const PhWirelessNode *>>>
      links;
  for (const PhWirelessNode *to : ends) {
    if (to->sends())
      continue;
    std::vector<const PhWirelessNode *> from;
    for (const PhWirelessNode *each : ends)
      if (isPair(*to, *each) && each->pin())
        from.push_back(each);
    if (to->pin() && !from.empty())
      links.emplace_back(to, std::move(from));
  }
  return links;
}

PH_REGISTRATION {
  PhEnum<PhWirelessKind>("WirelessKind")
      .module("Graph")
      .value("Value", PhWirelessKind::Value)
      .value("Pulse", PhWirelessKind::Pulse)
      .value("Signal", PhWirelessKind::Signal)
      .value("Notes", PhWirelessKind::Notes);

  PhType<PhWirelessNode>("WirelessNode")
      .module("Graph")
      .base<PhGraphNode>()
      .typeMeta(PhMeta::Category, "Flow")
      .property("channel", &PhWirelessNode::channel,
                &PhWirelessNode::setChannel)
      .meta(PhMeta::OptionsMethod, "channelOptions")
      .meta(PhMeta::Widget, "editableOptions")
      .meta(PhMeta::Description,
            "The name both ends have. They find each other in one graph and "
            "its groups; between graphs and scenes, use a Variables asset.")
      .method("channelOptions", &PhWirelessNode::channelOptions)
      .meta(PhMeta::ReadOnly)
      .property("carries", &PhWirelessNode::carries,
                &PhWirelessNode::setCarries)
      .meta(PhMeta::Description,
            "What goes through it, the same at both ends: values, pulses, a "
            "sound, or notes. What several Sends give is added up, but for "
            "values, of which there is one.")
      .readOnlyProperty("status", &PhWirelessNode::status)
      .meta(PhMeta::Description, "Whether there is another end to it.");

  PhType<PhSendNode>("SendNode")
      .module("Graph")
      .constructor<>()
      .base<PhWirelessNode>()
      .typeMeta(PhMeta::Category, "Flow")
      .typeMeta(PhMeta::Description,
                "A wire that is not drawn: what goes in comes out of every "
                "Receive of the same name in this graph and its groups, at "
                "once.");
  PhType<PhReceiveNode>("ReceiveNode")
      .module("Graph")
      .constructor<>()
      .base<PhWirelessNode>()
      .typeMeta(PhMeta::Category, "Flow")
      .typeMeta(PhMeta::Description,
                "The other end of a Send of the same name, in this graph and "
                "its groups.");
}
