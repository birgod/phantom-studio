#include "graph/PhSignalChainBuilder.hpp"

#include "audio/dsp/PhAudioSpectral.hpp"
#include "audio/dsp/PhAudioVoices.hpp"
#include "audio/dsp/PhAudioWait.hpp"
#include "graph/PhContainerNode.hpp"
#include "graph/PhGraphConnection.hpp"
#include "graph/PhGraphContainer.hpp"
#include "graph/PhGraphPort.hpp"
#include "graph/PhSignalExpressionCompiler.hpp"
#include "graph/PhSignalExpressionNode.hpp"
#include "graph/PhSignalGraphNode.hpp"
#include "graph/nodes/flow/PhWirelessNodes.hpp"
#include "graph/nodes/music/PhVoicesNode.hpp"
#include "graph/nodes/signal/PhSignalOutputNode.hpp"
#include "graph/nodes/signal/PhSpectralNode.hpp"

#include <algorithm>
#include <format>
#include <functional>
#include <iterator>
#include <map>
#include <set>
#include <tuple>
#include <vector>

namespace {

uint64_t hashInto(uint64_t seed, std::string_view text) {
  for (unsigned char c : text) {
    seed ^= c;
    seed *= 1099511628211ull; // FNV-1a
  }
  return seed;
}

uint64_t hashInto(uint64_t seed, uint64_t value) {
  for (int i = 0; i < 8; ++i) {
    seed ^= (value >> (i * 8)) & 0xff;
    seed *= 1099511628211ull;
  }
  return seed;
}

bool isSignalPort(const PhGraphPort *port) {
  return port && port->isData() &&
         port->dataType() == PhSignalGraphNode::kSignalType;
}

bool isEventPort(const PhGraphPort *port) {
  return port && port->isData() &&
         port->dataType() == PhSignalGraphNode::kEventsType;
}

// One link of the chain, resolved from a connection: which pin of which node,
// counted among those that carry signal, or among those that carry events.
struct Link {
  PhGraphNode *from = nullptr;
  int output = 0;
  PhGraphNode *to = nullptr;
  int input = 0;
  bool events = false;
};

std::vector<PhGraphPort *> eventPorts(const std::vector<PhGraphPort *> &all) {
  std::vector<PhGraphPort *> ports;
  std::ranges::copy_if(all, std::back_inserter(ports), isEventPort);
  return ports;
}

std::vector<PhGraphPort *> signalPorts(const std::vector<PhGraphPort *> &all) {
  std::vector<PhGraphPort *> ports;
  for (PhGraphPort *port : all)
    if (isSignalPort(port))
      ports.push_back(port);
  return ports;
}

int indexIn(const std::vector<PhGraphPort *> &ports, const PhGraphPort *port) {
  const auto at = std::ranges::find(ports, port);
  return at != ports.end() ? static_cast<int>(at - ports.begin()) : -1;
}

bool hasPin(const PhGraphNode &node, bool (*is)(const PhGraphPort *)) {
  return std::ranges::any_of(node.allPorts(), is);
}

PhSignalRole roleOf(PhGraphNode *node);

// What a container is to the chain.
enum class Within {
  // Nothing in it makes a sound here: it runs apart, or has none.
  Nothing,
  // One processor: arithmetic folded into a single program that runs a sample
  // at a time, which is what lets a value reach back by one.
  Folded,
  // As if its nodes were here.
  Spliced,
  // One processor that is its contents many times over.
  Voices,
  // One that runs them on the frequencies of what comes in.
  Spectral,
};

// Whether a sound leaves or enters it, or a group in it, by no pin.
bool hasWireless(const PhGraphContainer &contents) {
  return std::ranges::any_of(contents.nodes(), [](const PhGraphNode *node) {
    if (const auto *wireless = dynamic_cast<const PhWirelessNode *>(node))
      return wireless->isSound();
    const auto *group = dynamic_cast<const PhContainerNode *>(node);
    return group && !group->runsApart() && hasWireless(group->container());
  });
}

Within withinOf(const PhContainerNode &group) {
  if (dynamic_cast<const PhVoicesNode *>(&group))
    return Within::Voices;
  if (dynamic_cast<const PhSpectralNode *>(&group))
    return Within::Spectral;
  if (group.runsApart())
    return hasPin(group, isSignalPort) ? Within::Folded : Within::Nothing;
  if (!hasPin(group, isSignalPort) || hasPin(group, isEventPort))
    return Within::Spliced;

  bool isArithmetic = !hasWireless(group.container());
  bool givesByNode = false;
  for (PhGraphNode *node : group.container().nodes()) {
    if (const auto *inside = dynamic_cast<PhContainerNode *>(node)) {
      if (hasPin(*inside, isSignalPort) || hasPin(*inside, isEventPort))
        isArithmetic = false;
      continue;
    }
    if (!dynamic_cast<PhSignalGraphNode *>(node))
      continue;
    if (roleOf(node) == PhSignalRole::DeviceOutput)
      givesByNode = true;
    else if (roleOf(node) == PhSignalRole::Processor &&
             !dynamic_cast<PhSignalExpressionNode *>(node))
      isArithmetic = false;
  }
  if (isArithmetic)
    return Within::Folded;
  // An Audio Output in a group that gives a signal is a channel of what it
  // gives, and that is a thing only a folded one has: folding it says why not.
  const bool gives = std::ranges::any_of(group.outputs(), isSignalPort);
  return givesByNode && gives ? Within::Folded : Within::Spliced;
}

// One that is a step of the chain itself.
PhContainerNode *asSignalGroup(PhGraphNode *node) {
  auto *group = dynamic_cast<PhContainerNode *>(node);
  if (!group)
    return nullptr;
  const Within within = withinOf(*group);
  return within == Within::Folded || within == Within::Voices ||
                 within == Within::Spectral
             ? group
             : nullptr;
}

PhContainerNode *asSpliced(PhGraphNode *node) {
  auto *group = dynamic_cast<PhContainerNode *>(node);
  return group && withinOf(*group) == Within::Spliced ? group : nullptr;
}

PhSignalRole roleOf(PhGraphNode *node) {
  if (auto *signal = dynamic_cast<PhSignalGraphNode *>(node))
    return signal->signalRole();
  return PhSignalRole::Processor;
}

bool isListener(PhGraphNode *node) {
  if (auto *signal = dynamic_cast<PhSignalGraphNode *>(node))
    return signal->isListener();
  // One folded into a group makes that one.
  const auto *group = dynamic_cast<PhContainerNode *>(node);
  return group && withinOf(*group) == Within::Folded &&
         std::ranges::any_of(group->container().nodes(), isListener);
}

// The width of each buffer the node writes. `widest` is that of the widest
// input something is wired to, 0 with none.
std::vector<int> outputWidths(PhGraphNode *node, const std::vector<int> &inputs,
                              int widest, int deviceChannels) {
  if (auto *signal = dynamic_cast<PhSignalGraphNode *>(node)) {
    std::vector<int> widths;
    const size_t count = signalPorts(node->outputs()).size();
    for (size_t i = 0; i < count; ++i)
      widths.push_back(
          std::max(1, signal->outputPortChannels(static_cast<int>(i), inputs,
                                                 deviceChannels)));
    return widths;
  }
  if (auto *group = asSignalGroup(node)) {
    // Its outputs are channels of one buffer when they are nodes in it, and
    // pins as wide as what comes in when they are its own.
    int channels = 0;
    for (PhGraphNode *inside : group->container().nodes())
      if (roleOf(inside) == PhSignalRole::DeviceOutput)
        ++channels;
    if (channels > 0)
      return {channels};
    return std::vector<int>(signalPorts(node->outputs()).size(),
                            std::max(1, widest));
  }
  return {};
}

std::unique_ptr<PhAudioProcessor> processorOf(PhGraphNode *node,
                                              const PhAudioProcessSetup &setup,
                                              std::string &error) {
  if (auto *signal = dynamic_cast<PhSignalGraphNode *>(node))
    return signal->createProcessor(setup);

  auto *group = asSignalGroup(node);
  if (!group)
    return nullptr;

  PhSignalExpressionBuild folded = phCompileSignalExpressions(
      *group, setup.inputChannels, setup.outputChannels);
  if (!folded.error.empty()) {
    error = std::format("\"{}\": {}", group->name(), folded.error);
    return nullptr;
  }
  return std::make_unique<PhAudioExpressionProcessor>(
      std::move(folded.program));
}

std::shared_ptr<const PhAudioParameters> parametersOf(PhGraphNode *node) {
  if (const auto *voices = dynamic_cast<const PhVoicesNode *>(node))
    return voices->voicesParameters();
  auto *signal = dynamic_cast<PhSignalGraphNode *>(node);
  return signal ? signal->parameters() : nullptr;
}

// The nodes that are steps of the chain and the links between them, those of
// the groups that are spliced in as if they were here.
class Patch {
private:
  std::vector<PhGraphNode *> _nodes;
  std::vector<Link> _links;
  std::map<const PhGraphNode *, uint64_t> _keys;
  // From an input to all that is wired to it.
  std::map<const PhGraphPort *, std::vector<const PhGraphPort *>> _wires;
  // From a pin on one side of a spliced group's edge to the one on the other
  // whose wires feed it, and from a Receive to its Sends.
  std::map<const PhGraphPort *, std::vector<const PhGraphPort *>> _across;
  std::vector<PhGraphNode *> _wireless;

  void collect(const PhGraphContainer &container, uint64_t within) {
    for (PhGraphNode *node : container.nodes()) {
      uint64_t key = std::hash<std::string>{}(node->id());
      if (within != 0)
        key = hashInto(within, key);
      if (const PhContainerNode *group = asSpliced(node)) {
        for (const PhGraphInterfaceSlot &slot : group->interfaceSlots()) {
          const PhGraphPort *outside = group->findPort(slot.externalPortId);
          const PhGraphPort *inside = group->proxyPort(slot);
          if (!isSignalPort(outside) && !isEventPort(outside))
            continue;
          if (slot.direction == PhGraphPortDirection::Input)
            _across[inside] = {outside};
          else
            _across[outside] = {inside};
        }
        collect(group->container(), std::max<uint64_t>(1, key));
      } else if (dynamic_cast<PhSignalGraphNode *>(node) ||
                 asSignalGroup(node)) {
        _nodes.push_back(node);
        _keys[node] = key;
      } else if (dynamic_cast<PhWirelessNode *>(node)) {
        _wireless.push_back(node);
      }
    }
    for (PhGraphConnection *conn : container.connections()) {
      const PhGraphPort *from = conn ? conn->fromPort() : nullptr;
      const PhGraphPort *to = conn ? conn->toPort() : nullptr;
      if ((isSignalPort(from) && isSignalPort(to)) ||
          (isEventPort(from) && isEventPort(to)))
        _wires[to].push_back(from);
    }
  }

  // Every link into `port`, through however many edges.
  void follow(const PhGraphPort *port, Link link,
              std::set<const PhGraphPort *> &seen,
              const std::map<const PhGraphPort *, int> &faces) {
    const auto wired = _wires.find(port);
    if (!seen.insert(port).second || wired == _wires.end())
      return;
    for (const PhGraphPort *from : wired->second) {
      if (const auto across = _across.find(from); across != _across.end()) {
        for (const PhGraphPort *each : across->second)
          follow(each, link, seen, faces);
        continue;
      }
      if (const auto face = faces.find(from); face != faces.end()) {
        link.from = nullptr;
        link.output = face->second;
      } else {
        link.from = from->node();
        if (!link.from || !_keys.contains(link.from))
          continue;
        link.output = indexIn(link.events ? eventPorts(link.from->outputs())
                                          : signalPorts(link.from->outputs()),
                              from);
      }
      _links.push_back(link);
    }
    // Only a way back to itself is not followed twice: what two Receives bring
    // to one input is there twice.
    seen.erase(port);
  }

public:
  // `face` is the node whose contents they are, when what comes in and goes
  // out are its pins: the links to and from it have no node at that end.
  explicit Patch(const PhGraphContainer &container,
                 const PhContainerNode *face = nullptr) {
    collect(container, 0);
    for (const auto &[receive, sends] : phWirelessLinks(_wireless))
      if (receive->isSound())
        for (const PhWirelessNode *send : sends)
          _across[receive->pin()].push_back(send->pin());

    std::map<const PhGraphPort *, int> faces;
    if (face)
      for (const bool events : {false, true}) {
        const auto ports =
            events ? eventPorts(face->inputs()) : signalPorts(face->inputs());
        for (size_t i = 0; i < ports.size(); ++i)
          if (const auto *slot = face->slotForPort(ports[i]->id()))
            faces[face->proxyPort(*slot)] = static_cast<int>(i);
      }

    const auto into = [&](const PhGraphPort *port, PhGraphNode *node, int input,
                          bool events) {
      std::set<const PhGraphPort *> seen;
      Link link;
      link.to = node;
      link.input = input;
      link.events = events;
      follow(port, link, seen, faces);
    };
    for (PhGraphNode *node : _nodes)
      for (const bool events : {false, true}) {
        const auto ports =
            events ? eventPorts(node->inputs()) : signalPorts(node->inputs());
        for (size_t i = 0; i < ports.size(); ++i)
          into(ports[i], node, static_cast<int>(i), events);
      }
    if (face)
      for (const bool events : {false, true}) {
        const auto ports =
            events ? eventPorts(face->outputs()) : signalPorts(face->outputs());
        for (size_t i = 0; i < ports.size(); ++i)
          if (const auto *slot = face->slotForPort(ports[i]->id()))
            into(face->proxyPort(*slot), nullptr, static_cast<int>(i), events);
      }
  }

  const std::vector<PhGraphNode *> &nodes() const { return _nodes; }
  const std::vector<Link> &links() const { return _links; }
  // What a node's step is called from one chain to the next.
  uint64_t keyOf(const PhGraphNode *node, bool isLoopEnd = false) const {
    const uint64_t key = _keys.at(node);
    return std::max<uint64_t>(1, isLoopEnd ? ~key : key);
  }
};

// Whether what `node` gives comes back to its first input.
bool isInLoop(PhGraphNode *node, const std::vector<Link> &links) {
  std::set<PhGraphNode *> seen;
  std::vector<PhGraphNode *> pending{node};
  while (!pending.empty()) {
    PhGraphNode *at = pending.back();
    pending.pop_back();
    for (const Link &link : links) {
      if (link.from != at || !link.to)
        continue;
      if (link.to == node && link.input == 0 && !link.events)
        return true;
      if (seen.insert(link.to).second)
        pending.push_back(link.to);
    }
  }
  return false;
}

bool playsTo(PhGraphNode *node, const std::string &bus) {
  const auto *output = dynamic_cast<const PhSignalOutputNode *>(node);
  return output ? output->bus() == bus : bus.empty();
}

// The nodes themselves, for what is asked of a graph every frame; and a group
// that is folded, as one of them.
template <typename Each>
void eachSignalNode(const PhGraphContainer &container, Each &&each) {
  for (PhGraphNode *node : container.nodes())
    if (const PhContainerNode *group = asSpliced(node))
      eachSignalNode(group->container(), each);
    else if (dynamic_cast<PhSignalGraphNode *>(node) || isListener(node))
      each(node);
}

} // namespace

std::vector<std::string> phSignalBuses(const PhGraphContainer &container) {
  std::vector<std::string> buses;
  bool listens = false;
  eachSignalNode(container, [&](PhGraphNode *node) {
    listens = listens || isListener(node);
    if (roleOf(node) != PhSignalRole::DeviceOutput)
      return;
    const auto *output = dynamic_cast<const PhSignalOutputNode *>(node);
    const std::string bus = output ? output->bus() : std::string();
    if (std::ranges::find(buses, bus) == buses.end())
      buses.push_back(bus);
  });
  // One that only listens still has to run somewhere.
  if (buses.empty() && listens)
    buses.emplace_back();
  return buses;
}

uint64_t phSignalChainSignature(const PhGraphContainer &container) {
  constexpr uint64_t kNothing = 14695981039346656037ull;
  uint64_t seed = kNothing;

  // Document order is the container's own, and it is what the compile falls
  // back on, so it belongs in the signature rather than being sorted away.
  for (PhGraphNode *node : container.nodes()) {
    if (auto *signal = dynamic_cast<PhSignalGraphNode *>(node)) {
      seed = hashInto(seed, node->id());
      seed = hashInto(seed, static_cast<uint64_t>(roleOf(node)));
      seed = hashInto(seed, signal->processorSignature());
      continue;
    }
    if (const auto *wireless = dynamic_cast<PhWirelessNode *>(node)) {
      if (wireless->isSound())
        seed = hashInto(hashInto(seed, node->id()), wireless->channel());
      continue;
    }
    // An edit anywhere inside a group is another program, which the same walk
    // finds.
    const auto *group = dynamic_cast<PhContainerNode *>(node);
    if (!group)
      continue;
    const Within within = withinOf(*group);
    if (within == Within::Nothing)
      continue;
    const uint64_t inside = phSignalChainSignature(group->container());
    if (inside == kNothing && !hasPin(*group, isSignalPort) &&
        !hasPin(*group, isEventPort))
      continue;
    seed = hashInto(seed, node->id());
    seed = hashInto(seed, static_cast<uint64_t>(within));
    seed = hashInto(seed, inside);
    if (const auto *voices = dynamic_cast<const PhVoicesNode *>(group))
      seed = hashInto(seed, voices->voicesSignature());
    if (const auto *spectral = dynamic_cast<const PhSpectralNode *>(group))
      seed = hashInto(seed, spectral->spectralSignature());
    for (const PhGraphInterfaceSlot &slot : group->interfaceSlots())
      seed = hashInto(seed,
                      slot.externalPortId + slot.proxyPortId + slot.dataType);
  }
  for (PhGraphConnection *conn : container.connections()) {
    const PhGraphPort *from = conn ? conn->fromPort() : nullptr;
    const PhGraphPort *to = conn ? conn->toPort() : nullptr;
    if (!(isSignalPort(from) && isSignalPort(to)) &&
        !(isEventPort(from) && isEventPort(to)))
      continue;
    seed = hashInto(seed, from->id());
    seed = hashInto(seed, to->id());
  }
  return seed;
}

std::string phWhyNotVoice(const PhGraphContainer &container) {
  std::string why;
  eachSignalNode(container, [&](PhGraphNode *node) {
    if (!why.empty())
      return;
    if (roleOf(node) != PhSignalRole::Processor)
      why =
          std::format("\"{}\" is for the whole mix: take the sound in and out "
                      "of a voice through its Graph Input and Output.",
                      node->name());
    else if (isListener(node))
      why = std::format("\"{}\" would hear every voice at once: put it after "
                        "the voices.",
                        node->name());
    else if (const auto *signal = dynamic_cast<PhSignalGraphNode *>(node))
      why = signal->whyNotVoice();
  });
  return why;
}

std::string phWhyNotSpectral(const PhContainerNode &group) {
  if (hasPin(group, isEventPort))
    return "Notes have no place in a spectrum: play them outside, and take "
           "the sound in here.";
  std::string why;
  eachSignalNode(group.container(), [&](PhGraphNode *node) {
    if (!why.empty())
      return;
    if (roleOf(node) != PhSignalRole::Processor)
      why = std::format("\"{}\" is for sound, and in here there are only "
                        "spectra: take it in and out through the Graph Input "
                        "and Output.",
                        node->name());
    else if (isListener(node))
      why = std::format("\"{}\" listens to sound, and in here there are only "
                        "spectra: put it outside.",
                        node->name());
  });
  for (PhGraphNode *node : group.container().nodes())
    if (const auto *inside = asSignalGroup(node);
        why.empty() && inside && withinOf(*inside) != Within::Folded)
      why = std::format("\"{}\" is made of sound, and in here there are only "
                        "spectra: put it outside.",
                        node->name());
  return why;
}

namespace {

// Of the contents of a node, what its pins bring in: how wide each signal is,
// and whether there is one.
struct Face {
  const PhContainerNode *node = nullptr;
  std::vector<int> widths;
  std::vector<bool> connected;
};

PhSignalChainBuild build(const PhGraphContainer &container,
                         const PhAudioProcessSetup &setup,
                         const std::string &bus, const Face *face,
                         int latency = 0);

// What of a container is compiled, in which order, and when a sound gets where.
struct Plan {
  Patch patch;
  // What is heard: the outputs to the bus, or what is wired to the pins.
  std::vector<PhGraphNode *> outputs;
  std::vector<PhGraphNode *> listeners;
  std::map<PhGraphNode *, std::vector<Link>> feeders;
  std::set<PhGraphNode *> heard;
  std::set<PhGraphNode *> reachable;
  // Where the loops are.
  std::set<PhGraphNode *> cut;
  std::vector<PhGraphNode *> order;
  std::string error;

  // By how many frames what comes in is late when all of it is there, and what
  // goes out then; nothing is by the edge.
  std::map<PhGraphNode *, int> arrives;
  std::map<PhGraphNode *, int> leaves;
  // Of the latest of the outputs.
  int latency = 0;

  Plan(const PhGraphContainer &container, const PhAudioProcessSetup &setup,
       const std::string &bus, const PhContainerNode *face);

  std::set<PhGraphNode *> behind(std::vector<PhGraphNode *> pending) const;
  const std::vector<Link> &into(PhGraphNode *node) const {
    static const std::vector<Link> kNone;
    const auto found = feeders.find(node);
    return found != feeders.end() ? found->second : kNone;
  }
  int leavesAt(PhGraphNode *node) const {
    const auto found = leaves.find(node);
    return found != leaves.end() ? found->second : 0;
  }

private:
  void time(const PhAudioProcessSetup &setup);
};

// That of one voice of many.
PhAudioProcessSetup setupOfVoice(PhAudioProcessSetup setup, int voice,
                                 int voices) {
  setup.voice = setup.voice * voices + voice;
  setup.voices *= voices;
  return setup;
}

int latencyOf(PhGraphNode *node, const PhAudioProcessSetup &setup) {
  // A spectrum comes all at once.
  if (setup.spectrumSize > 0)
    return 0;
  if (const auto *signal = dynamic_cast<const PhSignalGraphNode *>(node))
    return std::max(signal->latency(setup), 0);
  if (const auto *spectral = dynamic_cast<const PhSpectralNode *>(node))
    return spectral->isCompensated() ? spectral->size() : 0;
  if (const auto *voices = dynamic_cast<const PhVoicesNode *>(node))
    return Plan(voices->container(), setupOfVoice(setup, 0, voices->voices()),
                {}, voices)
        .latency;
  return 0;
}

// The contents of a group as one processor, and how wide each output is.
struct GroupBuild {
  std::unique_ptr<PhAudioProcessor> processor;
  std::vector<int> widths;
  std::string error;
};
// Those of a Voices once for each of them.
GroupBuild buildVoices(const PhVoicesNode &node,
                       const PhAudioProcessSetup &setup,
                       const std::vector<PhAudioChain::Port> &inputs,
                       const std::vector<int> &widths) {
  GroupBuild result;
  if (const std::string why = phWhyNotVoice(node.container()); !why.empty()) {
    result.error = std::format("\"{}\": {}", node.name(), why);
    return result;
  }
  Face face{&node, widths, {}};
  for (const PhAudioChain::Port &input : inputs)
    face.connected.push_back(input.connected);

  std::vector<std::unique_ptr<PhAudioChain>> voices;
  int latency = 0;
  for (int i = 0; i < node.voices(); ++i) {
    PhSignalChainBuild one = build(
        node.container(), setupOfVoice(setup, i, node.voices()), {}, &face);
    latency = one.latency;
    if (!one.error.empty()) {
      result.error = std::format("\"{}\": {}", node.name(), one.error);
      return result;
    }
    voices.push_back(std::move(one.chain));
  }
  for (const int output : voices.front()->edge().outputs)
    result.widths.push_back(voices.front()->bufferChannels(output) *
                            (node.isApart() ? node.voices() : 1));
  result.processor = std::make_unique<PhAudioVoicesProcessor>(
      std::move(voices), node.isApart(), node.playingCount(), latency);
  return result;
}

// Those of a Spectral, where every sound is two channels.
GroupBuild buildSpectral(const PhSpectralNode &node,
                         const PhAudioProcessSetup &setup,
                         const std::vector<PhAudioChain::Port> &inputs,
                         const std::vector<int> &widths) {
  GroupBuild result;
  if (const std::string why = phWhyNotSpectral(node); !why.empty()) {
    result.error = std::format("\"{}\": {}", node.name(), why);
    return result;
  }
  Face face{&node, widths, {}};
  for (int &width : face.widths)
    width *= 2;
  for (const PhAudioChain::Port &input : inputs)
    face.connected.push_back(input.connected);

  PhSignalChainBuild inside = build(
      node.container(),
      PhAudioSpectralProcessor::insideOf(setup, node.size(), node.overlap()),
      {}, &face);
  if (!inside.error.empty()) {
    result.error = std::format("\"{}\": {}", node.name(), inside.error);
    return result;
  }
  for (const int output : inside.chain->edge().outputs)
    result.widths.push_back((inside.chain->bufferChannels(output) + 1) / 2);
  result.processor = std::make_unique<PhAudioSpectralProcessor>(
      std::move(inside.chain), node.size(), node.overlap());
  return result;
}

} // namespace

PhSignalChainBuild phBuildSignalChain(const PhGraphContainer &container,
                                      const PhAudioProcessSetup &setup,
                                      const std::string &bus, int latency) {
  PhSignalChainBuild result = build(container, setup, bus, nullptr, latency);
  result.signature = phSignalChainSignature(container);
  if (result.chain)
    result.chain->prepare(setup);
  return result;
}

void phShowSignalLatency(const PhGraphContainer &container,
                         const std::string &bus, double seconds) {
  eachSignalNode(container, [&](PhGraphNode *node) {
    if (auto *output = dynamic_cast<PhSignalOutputNode *>(node);
        output && output->bus() == bus)
      output->setPlayedLatency(seconds);
  });
}

namespace {

Plan::Plan(const PhGraphContainer &container, const PhAudioProcessSetup &setup,
           const std::string &bus, const PhContainerNode *face)
    : patch(container, face) {
  const std::vector<PhGraphNode *> &nodes = patch.nodes();
  const std::vector<Link> &links = patch.links();
  for (const Link &link : links)
    if (!link.to && link.from)
      outputs.push_back(link.from);
  for (PhGraphNode *node : nodes)
    if (roleOf(node) == PhSignalRole::DeviceOutput && playsTo(node, bus))
      outputs.push_back(node);

  // What listens runs once, with the first of the buses: twice would be two
  // recordings of one thing.
  if (const std::vector<std::string> buses =
          face ? std::vector<std::string>() : phSignalBuses(container);
      !buses.empty() && buses.front() == bus)
    std::ranges::copy_if(nodes, std::back_inserter(listeners), isListener);

  // Only what reaches the output is compiled. An object wired to nothing is
  // inaudible in Max too; here it simply is not in the program.
  for (const Link &link : links)
    feeders[link.to].push_back(link);
  heard = behind(outputs);
  reachable = behind(listeners);
  reachable.insert(heard.begin(), heard.end());

  // A loop is cut at the nodes that can hold it back: what one gives does not
  // depend on what it is given this block. Only there -- anywhere else a delay
  // line is one step, and may be as short as it likes.
  for (PhGraphNode *node : nodes)
    if (auto *signal = dynamic_cast<PhSignalGraphNode *>(node);
        signal && reachable.count(node) && signal->canCloseLoop() &&
        isInLoop(node, links))
      cut.insert(node);
  const auto isCut = [&](const Link &link) {
    return link.input == 0 && !link.events && cut.count(link.to);
  };

  // Kahn over the reachable nodes, seeded in document order so equally-ready
  // nodes keep the order a person sees.
  std::map<PhGraphNode *, int> indegree;
  for (PhGraphNode *node : nodes)
    if (reachable.count(node))
      indegree[node] = 0;
  for (const Link &link : links)
    if (reachable.count(link.to) && reachable.count(link.from) && !isCut(link))
      ++indegree[link.to];

  std::set<PhGraphNode *> emitted;
  for (bool progress = true; progress;) {
    progress = false;
    for (PhGraphNode *node : nodes) {
      if (!reachable.count(node) || emitted.count(node) || indegree[node] != 0)
        continue;
      emitted.insert(node);
      order.push_back(node);
      for (const Link &link : links)
        if (link.from == node && reachable.count(link.to) && !isCut(link))
          --indegree[link.to];
      progress = true;
      break;
    }
  }
  if (order.size() != reachable.size()) {
    error = "the signal graph feeds itself; a loop needs a Delay Line in it";
    return;
  }
  time(setup);
}

std::set<PhGraphNode *> Plan::behind(std::vector<PhGraphNode *> pending) const {
  std::set<PhGraphNode *> found;
  while (!pending.empty()) {
    PhGraphNode *node = pending.back();
    pending.pop_back();
    if (!found.insert(node).second)
      continue;
    for (const Link &link : into(node))
      if (link.from)
        pending.push_back(link.from);
  }
  return found;
}

// A node starts when the latest of what it is given is there. In a loop that is
// not so of what comes round: holding it back, or what is to meet it, would
// make another echo of it. All that enters a loop enters it at one time, and
// what comes out of its delay line is late by that.
void Plan::time(const PhAudioProcessSetup &setup) {
  std::map<PhGraphNode *, int> own;
  for (PhGraphNode *node : order)
    own[node] = latencyOf(node, setup);
  if (std::ranges::none_of(own, [](const auto &each) { return each.second; }))
    return;

  std::map<PhGraphNode *, std::set<PhGraphNode *>> loops;
  std::map<PhGraphNode *, int> enters;
  for (PhGraphNode *node : cut) {
    for (PhGraphNode *other : behind({node}))
      if (behind({other}).count(node))
        loops[node].insert(other);
    enters[node] = 0;
  }

  // Once for each loop there is behind another, and once more.
  for (bool isKnown = false; !isKnown;) {
    isKnown = true;
    for (PhGraphNode *node : order) {
      int latest = 0;
      if (cut.count(node))
        latest = enters[node];
      else
        for (const Link &link : into(node))
          latest = std::max(latest, leavesAt(link.from));
      arrives[node] = latest;
      leaves[node] = latest + (cut.count(node) ? 0 : own[node]);
    }
    for (auto &[node, latest] : enters)
      for (PhGraphNode *inside : loops[node])
        for (const Link &link : into(inside))
          if (!loops[node].count(link.from) && leavesAt(link.from) > latest) {
            latest = leavesAt(link.from);
            isKnown = false;
          }
  }
  for (PhGraphNode *output : outputs)
    latency = std::max(latency, leavesAt(output));
}

// Not prepared yet: a voice is told which one it is as it is.
PhSignalChainBuild build(const PhGraphContainer &container,
                         const PhAudioProcessSetup &setup,
                         const std::string &bus, const Face *face,
                         int latency) {
  PhSignalChainBuild result;
  Plan plan(container, setup, bus, face ? face->node : nullptr);
  const Patch &patch = plan.patch;

  auto chain = std::make_unique<PhAudioChain>();

  // No destination, no program. This is what leaves the engine's own mix alone
  // until a patch says otherwise -- adding a filter should not silence
  // everything just because nothing yet says where its output goes.
  if (!face && plan.outputs.empty() && plan.listeners.empty()) {
    result.chain = std::move(chain);
    return result;
  }

  // A patch that has the bus only to listen to it leaves it as it is.
  const auto takesBus = [](PhGraphNode *node) {
    return roleOf(node) == PhSignalRole::DeviceInput;
  };
  chain->setAddsToInput(std::ranges::any_of(plan.reachable, takesBus) &&
                        std::ranges::none_of(plan.heard, takesBus));

  if (!plan.error.empty()) {
    result.error = plan.error;
    return result;
  }
  result.latency = std::max(plan.latency, latency);

  const int deviceChannels = std::max(1, setup.outputChannels);

  // Bus 0 is silence: what an unconnected signal input reads, as in Max, where
  // an unconnected inlet is zero rather than whatever was last there. One
  // channel, which is heard on all: what nothing says is not wide.
  const int silenceBus = chain->addBuffer(1);
  chain->addClear(silenceBus);

  int deviceInputBus = -1;
  // What each node writes, by output pin.
  std::map<PhGraphNode *, std::vector<int>> busesOf;
  // And where it plays, by event pin.
  std::map<PhGraphNode *, std::vector<int>> eventsOf;

  // What comes in over the edge is given by no node. A pin nothing is wired to
  // outside is one nothing is wired to in here.
  PhAudioChain::Edge edge;
  std::vector<PhAudioChain::Port> edgeInputs;
  if (face) {
    for (size_t i = 0; i < face->widths.size(); ++i) {
      edge.inputs.push_back(chain->addBuffer(face->widths[i]));
      edgeInputs.push_back(
          {edge.inputs.back(), static_cast<bool>(face->connected[i])});
    }
    const size_t events = eventPorts(face->node->inputs()).size();
    for (size_t i = 0; i < events; ++i)
      edge.eventInputs.push_back(chain->addEventBuffer());
    eventsOf[nullptr] = edge.eventInputs;
  }

  // A buffer, `frames` later: for all that want it then.
  std::map<std::tuple<bool, int, int>, int> waits;
  const auto waited = [&](int buffer, int frames, PhGraphNode *from, int output,
                          bool events) {
    if (frames <= 0)
      return buffer;
    const auto [found, isNew] = waits.try_emplace({events, buffer, frames}, -1);
    if (!isNew)
      return found->second;
    uint64_t key = hashInto(from ? patch.keyOf(from) : 0, "wait");
    for (const int part : {output, frames, events ? 1 : 0})
      key = hashInto(key, static_cast<uint64_t>(part));
    auto wait = std::make_unique<PhAudioWaitProcessor>(frames);
    if (events) {
      found->second = chain->addEventBuffer();
      chain->addProcess(std::move(wait), std::vector<PhAudioChain::Port>{},
                        std::vector<int>{}, nullptr, std::max<uint64_t>(1, key),
                        PhAudioChain::Events{{{buffer}}, {found->second}});
    } else {
      found->second = chain->addBuffer(chain->bufferChannels(buffer));
      chain->addProcess(
          std::move(wait), std::vector<PhAudioChain::Port>{{buffer}},
          std::vector<int>{found->second}, nullptr, std::max<uint64_t>(1, key));
    }
    return found->second;
  };
  // When everything a node is given is to be there; null is the edge.
  const auto arrivesAt = [&](PhGraphNode *node) {
    if (!node)
      return result.latency;
    const auto found = plan.arrives.find(node);
    return found != plan.arrives.end() ? found->second : 0;
  };

  const auto resolveInput = [&](PhGraphNode *node,
                                int input) -> PhAudioChain::Port {
    std::vector<int> sources;
    for (const Link &link : plan.into(node)) {
      if (link.events || link.input != input)
        continue;
      if (!link.from) {
        if (const auto &pin = edgeInputs[static_cast<size_t>(link.output)];
            pin.connected)
          sources.push_back(
              waited(pin.buffer, arrivesAt(node), nullptr, link.output, false));
        continue;
      }
      const auto it = busesOf.find(link.from);
      if (it == busesOf.end() || it->second.empty())
        continue;
      const int buffer = it->second[std::clamp<size_t>(
          static_cast<size_t>(std::max(0, link.output)), 0,
          it->second.size() - 1)];
      sources.push_back(waited(buffer,
                               arrivesAt(node) - plan.leavesAt(link.from),
                               link.from, link.output, false));
    }

    if (sources.empty())
      return {silenceBus, false};
    if (sources.size() == 1)
      return {sources.front(), true};

    // Several things heard at once is a sum, which is the whole reason the
    // chain is a program over buses rather than a line. The join is as wide as
    // the widest thing joining it; anything narrower spreads into it.
    int width = 1;
    for (int source : sources)
      width = std::max(width, chain->bufferChannels(source));
    const int mixBus = chain->addBuffer(width);
    chain->addClear(mixBus);
    for (int source : sources)
      chain->addSum(source, mixBus);
    return {mixBus, true};
  };
  const auto resolveInputs = [&](PhGraphNode *node, size_t first = 0) {
    std::vector<PhAudioChain::Port> inputs;
    const size_t count = signalPorts(node->inputs()).size();
    for (size_t i = first; i < count; ++i)
      inputs.push_back(resolveInput(node, static_cast<int>(i)));
    return inputs;
  };
  const auto wireEvents = [&](PhGraphNode *node) {
    PhAudioChain::Events events;
    events.inputs.resize(
        eventPorts(node ? node->inputs() : face->node->outputs()).size());
    for (const Link &link : plan.into(node)) {
      if (!link.events || link.input < 0)
        continue;
      if (const auto it = eventsOf.find(link.from); it != eventsOf.end())
        events.inputs[static_cast<size_t>(link.input)].push_back(
            waited(it->second[static_cast<size_t>(link.output)],
                   arrivesAt(node) - plan.leavesAt(link.from), link.from,
                   link.output, true));
    }
    const size_t count = node ? eventPorts(node->outputs()).size() : 0;
    for (size_t i = 0; i < count; ++i)
      events.outputs.push_back(chain->addEventBuffer());
    if (count > 0)
      eventsOf[node] = events.outputs;
    return events;
  };
  const auto widthsOf = [&](const std::vector<PhAudioChain::Port> &ports) {
    std::vector<int> widths;
    for (const PhAudioChain::Port &port : ports)
      widths.push_back(chain->bufferChannels(port.buffer));
    return widths;
  };
  const auto sumOf = [](const std::vector<int> &widths) {
    int sum = 0;
    for (const int width : widths)
      sum += width;
    return sum;
  };
  const auto addBuffers = [&](const std::vector<int> &widths) {
    std::vector<int> buffers;
    for (const int width : widths)
      buffers.push_back(chain->addBuffer(width));
    return buffers;
  };

  // The writing ends of the loops, waiting for all that they are to keep.
  struct LoopEnd {
    PhGraphNode *node = nullptr;
    std::unique_ptr<PhAudioProcessor> write;
  };
  std::vector<LoopEnd> loopEnds;

  std::vector<int> outputBuses;
  for (PhGraphNode *node : plan.order) {
    switch (roleOf(node)) {
    case PhSignalRole::DeviceInput:
      if (deviceInputBus < 0) {
        deviceInputBus = chain->addBuffer(deviceChannels);
        chain->setInputBuffer(deviceInputBus);
      }
      busesOf[node] = {deviceInputBus};
      break;

    case PhSignalRole::DeviceOutput: {
      const int input = resolveInput(node, 0).buffer;
      busesOf[node] = {input};
      if (std::ranges::find(plan.outputs, node) != plan.outputs.end())
        outputBuses.push_back(waited(
            input, result.latency - plan.leavesAt(node), node, 0, false));
      break;
    }

    case PhSignalRole::Processor: {
      if (plan.cut.count(node)) {
        // What it holds is as wide as the bus: how wide the loop is depends on
        // this very answer.
        auto *signal = static_cast<PhSignalGraphNode *>(node);
        const std::vector<int> widths(signalPorts(node->outputs()).size(),
                                      deviceChannels);
        PhAudioProcessSetup own = setup;
        own.inputChannels = deviceChannels;
        own.outputChannels = deviceChannels;
        PhSignalLoopEnds ends = signal->createLoopEnds(own);
        const std::vector<int> buffers = addBuffers(widths);
        chain->addProcess(std::move(ends.read), resolveInputs(node, 1), buffers,
                          parametersOf(node), patch.keyOf(node),
                          wireEvents(node), arrivesAt(node));
        busesOf[node] = buffers;
        loopEnds.push_back({node, std::move(ends.write)});
        break;
      }

      // Widths first: a node that has to size something to the speaker layout
      // needs to be told what it is being built for, not to remember what it
      // was asked last time.
      const std::vector<PhAudioChain::Port> inputs = resolveInputs(node);
      const std::vector<int> inputWidths = widthsOf(inputs);
      int widest = 0;
      for (const PhAudioChain::Port &input : inputs)
        if (input.connected)
          widest = std::max(widest, chain->bufferChannels(input.buffer));
      PhAudioProcessSetup own = setup;
      own.inputChannels = sumOf(inputWidths);

      std::string failure;
      std::vector<int> widths;
      std::unique_ptr<PhAudioProcessor> processor;
      if (const auto *voices = dynamic_cast<PhVoicesNode *>(node)) {
        own.outputChannels = deviceChannels;
        GroupBuild many = buildVoices(*voices, own, inputs, inputWidths);
        processor = std::move(many.processor);
        widths = std::move(many.widths);
        failure = std::move(many.error);
      } else if (const auto *spectral = dynamic_cast<PhSpectralNode *>(node)) {
        own.outputChannels = deviceChannels;
        GroupBuild one = buildSpectral(*spectral, own, inputs, inputWidths);
        processor = std::move(one.processor);
        widths = std::move(one.widths);
        failure = std::move(one.error);
      } else {
        widths = outputWidths(node, inputWidths, widest, deviceChannels);
        own.outputChannels = sumOf(widths);
        processor = processorOf(node, own, failure);
      }
      if (!failure.empty()) {
        result.error = failure;
        return result;
      }
      if (!processor) {
        // Contributes nothing: pass its input along.
        busesOf[node] = {inputs.empty() ? silenceBus : inputs.front().buffer};
        break;
      }
      const std::vector<int> buffers = addBuffers(widths);
      chain->addProcess(std::move(processor), inputs, buffers,
                        parametersOf(node), patch.keyOf(node), wireEvents(node),
                        arrivesAt(node));
      busesOf[node] = buffers;
      break;
    }
    }
  }
  for (LoopEnd &end : loopEnds)
    chain->addProcess(std::move(end.write), {resolveInput(end.node, 0)},
                      std::vector<int>{}, parametersOf(end.node),
                      patch.keyOf(end.node, true));

  if (face) {
    const size_t signals = signalPorts(face->node->outputs()).size();
    for (size_t i = 0; i < signals; ++i) {
      const PhAudioChain::Port given =
          resolveInput(nullptr, static_cast<int>(i));
      edge.outputs.push_back(given.buffer);
    }
    const PhAudioChain::Events given = wireEvents(nullptr);
    for (const std::vector<int> &sources : given.inputs)
      edge.eventOutputs.push_back(sources);
    chain->setEdge(std::move(edge));
    result.chain = std::move(chain);
    return result;
  }

  // Always a fresh bus at the device's width, even for a single contributor:
  // what reaches the destination may be one channel, and the device is not,
  // so something has to widen it. Doing it here means one rule instead of two.
  // Nothing to give is no output at all, which leaves the bus as it is.
  if (!outputBuses.empty()) {
    const int finalBus = chain->addBuffer(deviceChannels);
    chain->addClear(finalBus);
    for (int source : outputBuses)
      chain->addSum(source, finalBus);
    chain->setOutputBuffer(finalBus);
  }

  result.chain = std::move(chain);
  return result;
}

} // namespace
