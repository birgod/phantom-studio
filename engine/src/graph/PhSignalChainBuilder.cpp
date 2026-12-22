#include "graph/PhSignalChainBuilder.hpp"

#include "graph/PhContainerNode.hpp"
#include "graph/PhGraphConnection.hpp"
#include "graph/PhGraphContainer.hpp"
#include "graph/PhGraphPort.hpp"
#include "graph/PhSignalExpressionCompiler.hpp"
#include "graph/PhSignalGraphNode.hpp"
#include "graph/nodes/signal/PhSignalOutputNode.hpp"

#include <algorithm>
#include <format>
#include <functional>
#include <map>
#include <set>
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

// One signal link, resolved from a connection: which pin of which node, counted
// among those that carry signal.
struct Link {
  PhGraphNode *from = nullptr;
  int output = 0;
  PhGraphNode *to = nullptr;
  int input = 0;
};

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

// What a node's step is called from one chain to the next.
uint64_t stepKey(const PhGraphNode *node, bool isLoopEnd = false) {
  const uint64_t key = std::hash<std::string>{}(node->id());
  return std::max<uint64_t>(1, isLoopEnd ? ~key : key);
}

// A group joins the signal graph when its interface carries signal, and what
// it contributes is one processor: its contents are folded into a single
// per-sample program rather than compiled into steps of this chain. That is
// the whole point of a group here -- two signals meeting at one operator, and
// a value reaching back a sample, neither of which a chain can express.
PhContainerNode *asSignalGroup(PhGraphNode *node) {
  auto *group = dynamic_cast<PhContainerNode *>(node);
  if (!group)
    return nullptr;
  for (PhGraphPort *port : group->allPorts())
    if (isSignalPort(port))
      return group;
  return nullptr;
}

bool isSignalUnit(PhGraphNode *node) {
  return dynamic_cast<PhSignalGraphNode *>(node) || asSignalGroup(node);
}

PhSignalRole roleOf(PhGraphNode *node) {
  if (auto *signal = dynamic_cast<PhSignalGraphNode *>(node))
    return signal->signalRole();
  return PhSignalRole::Processor;
}

// How many channels a folded group writes: one per output node inside it.
int groupOutputChannels(PhContainerNode *group) {
  int outputs = 0;
  for (PhGraphNode *node : group->container().nodes())
    if (roleOf(node) == PhSignalRole::DeviceOutput)
      ++outputs;
  return std::max(1, outputs);
}

// The width of each buffer the node writes. A group has one, whatever pins it
// has: its outputs are channels of it.
std::vector<int> outputWidths(PhGraphNode *node, const std::vector<int> &inputs,
                              int deviceChannels) {
  if (auto *signal = dynamic_cast<PhSignalGraphNode *>(node)) {
    std::vector<int> widths;
    const size_t count = signalPorts(node->outputs()).size();
    for (size_t i = 0; i < count; ++i)
      widths.push_back(
          std::max(1, signal->outputPortChannels(static_cast<int>(i), inputs,
                                                 deviceChannels)));
    return widths;
  }
  if (auto *group = asSignalGroup(node))
    return {groupOutputChannels(group)};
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
      group->container(), setup.inputChannels, setup.outputChannels);
  if (!folded.error.empty()) {
    error = std::format("\"{}\": {}", group->name(), folded.error);
    return nullptr;
  }
  return std::make_unique<PhAudioExpressionProcessor>(
      std::move(folded.program));
}

std::shared_ptr<const PhAudioParameters> parametersOf(PhGraphNode *node) {
  auto *signal = dynamic_cast<PhSignalGraphNode *>(node);
  return signal ? signal->parameters() : nullptr;
}

std::vector<PhGraphNode *> signalNodes(const PhGraphContainer &container) {
  std::vector<PhGraphNode *> nodes;
  for (PhGraphNode *node : container.nodes())
    if (isSignalUnit(node))
      nodes.push_back(node);
  return nodes;
}

std::vector<Link> signalLinks(const PhGraphContainer &container) {
  std::vector<Link> links;
  for (PhGraphConnection *conn : container.connections()) {
    const PhGraphPort *from = conn ? conn->fromPort() : nullptr;
    const PhGraphPort *to = conn ? conn->toPort() : nullptr;
    if (!isSignalPort(from) || !isSignalPort(to))
      continue;
    PhGraphNode *fromNode = from->node();
    PhGraphNode *toNode = to->node();
    if (fromNode && toNode && isSignalUnit(fromNode) && isSignalUnit(toNode))
      links.push_back({fromNode,
                       indexIn(signalPorts(fromNode->outputs()), from), toNode,
                       indexIn(signalPorts(toNode->inputs()), to)});
  }
  return links;
}

// Whether what `node` gives comes back to it.
bool isInLoop(PhGraphNode *node, const std::vector<Link> &links) {
  std::set<PhGraphNode *> seen;
  std::vector<PhGraphNode *> pending{node};
  while (!pending.empty()) {
    PhGraphNode *at = pending.back();
    pending.pop_back();
    for (const Link &link : links) {
      if (link.from != at)
        continue;
      if (link.to == node)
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

} // namespace

std::vector<std::string> phSignalBuses(const PhGraphContainer &container) {
  std::vector<std::string> buses;
  for (PhGraphNode *node : container.nodes()) {
    if (roleOf(node) != PhSignalRole::DeviceOutput)
      continue;
    const auto *output = dynamic_cast<const PhSignalOutputNode *>(node);
    const std::string bus = output ? output->bus() : std::string();
    if (std::ranges::find(buses, bus) == buses.end())
      buses.push_back(bus);
  }
  return buses;
}

uint64_t phSignalChainSignature(const PhGraphContainer &container) {
  uint64_t seed = 14695981039346656037ull;

  // Document order is the container's own, and it is what the compile falls
  // back on, so it belongs in the signature rather than being sorted away.
  for (PhGraphNode *node : signalNodes(container)) {
    seed = hashInto(seed, node->id());
    seed = hashInto(seed, static_cast<uint64_t>(roleOf(node)));
    if (auto *signal = dynamic_cast<PhSignalGraphNode *>(node))
      seed = hashInto(seed, signal->processorSignature());
    // A group's whole interior is baked into one program, so an edit anywhere
    // inside it is a different program -- which the same walk finds.
    if (auto *group = asSignalGroup(node))
      seed = hashInto(seed, phSignalChainSignature(group->container()));
  }
  for (PhGraphConnection *conn : container.connections()) {
    const PhGraphPort *from = conn ? conn->fromPort() : nullptr;
    const PhGraphPort *to = conn ? conn->toPort() : nullptr;
    if (!isSignalPort(from) || !isSignalPort(to))
      continue;
    seed = hashInto(seed, from->id());
    seed = hashInto(seed, to->id());
  }
  return seed;
}

PhSignalChainBuild phBuildSignalChain(const PhGraphContainer &container,
                                      const PhAudioProcessSetup &setup,
                                      const std::string &bus) {
  PhSignalChainBuild result;
  result.signature = phSignalChainSignature(container);

  const std::vector<PhGraphNode *> nodes = signalNodes(container);
  const std::vector<Link> links = signalLinks(container);

  std::vector<PhGraphNode *> outputs;
  for (PhGraphNode *node : nodes)
    if (roleOf(node) == PhSignalRole::DeviceOutput && playsTo(node, bus))
      outputs.push_back(node);

  auto chain = std::make_unique<PhAudioChain>();

  // No destination, no program. This is what leaves the engine's own mix alone
  // until a patch says otherwise -- adding a filter should not silence
  // everything just because nothing yet says where its output goes.
  if (outputs.empty()) {
    result.chain = std::move(chain);
    return result;
  }

  // Only what reaches the output is compiled. An object wired to nothing is
  // inaudible in Max too; here it simply is not in the program.
  std::map<PhGraphNode *, std::vector<Link>> feeders;
  for (const Link &link : links)
    feeders[link.to].push_back(link);

  std::set<PhGraphNode *> reachable;
  std::vector<PhGraphNode *> pending = outputs;
  while (!pending.empty()) {
    PhGraphNode *node = pending.back();
    pending.pop_back();
    if (!reachable.insert(node).second)
      continue;
    for (const Link &link : feeders[node])
      pending.push_back(link.from);
  }

  // A loop is cut at the nodes that can hold it back: what one gives does not
  // depend on what it is given this block. Only there -- anywhere else a delay
  // line is one step, and may be as short as it likes.
  std::set<PhGraphNode *> cut;
  for (PhGraphNode *node : nodes)
    if (auto *signal = dynamic_cast<PhSignalGraphNode *>(node);
        signal && reachable.count(node) && signal->canCloseLoop() &&
        isInLoop(node, links))
      cut.insert(node);

  // Kahn over the reachable nodes, seeded in document order so equally-ready
  // nodes keep the order a person sees.
  std::map<PhGraphNode *, int> indegree;
  for (PhGraphNode *node : nodes)
    if (reachable.count(node))
      indegree[node] = 0;
  for (const Link &link : links)
    if (reachable.count(link.to) && reachable.count(link.from) &&
        !cut.count(link.to))
      ++indegree[link.to];

  std::vector<PhGraphNode *> order;
  std::set<PhGraphNode *> emitted;
  for (bool progress = true; progress;) {
    progress = false;
    for (PhGraphNode *node : nodes) {
      if (!reachable.count(node) || emitted.count(node) || indegree[node] != 0)
        continue;
      emitted.insert(node);
      order.push_back(node);
      for (const Link &link : links)
        if (link.from == node && reachable.count(link.to) &&
            !cut.count(link.to))
          --indegree[link.to];
      progress = true;
      break;
    }
  }
  if (order.size() != reachable.size()) {
    result.error = "the signal graph feeds itself; a loop needs a Delay Line "
                   "in it";
    return result;
  }

  const int deviceChannels = std::max(1, setup.outputChannels);

  // Bus 0 is silence: what an unconnected signal input reads, as in Max, where
  // an unconnected inlet is zero rather than whatever was last there.
  const int silenceBus = chain->addBuffer(deviceChannels);
  chain->addClear(silenceBus);

  int deviceInputBus = -1;
  // What each node writes, by output pin.
  std::map<PhGraphNode *, std::vector<int>> busesOf;

  const auto resolveInput = [&](PhGraphNode *node,
                                int input) -> PhAudioChain::Port {
    std::vector<int> sources;
    for (const Link &link : feeders[node]) {
      if (link.input != input)
        continue;
      const auto it = busesOf.find(link.from);
      if (it == busesOf.end() || it->second.empty())
        continue;
      sources.push_back(it->second[std::clamp<size_t>(
          static_cast<size_t>(std::max(0, link.output)), 0,
          it->second.size() - 1)]);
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
  const auto resolveInputs = [&](PhGraphNode *node) {
    std::vector<PhAudioChain::Port> inputs;
    const size_t count = signalPorts(node->inputs()).size();
    for (size_t i = 0; i < count; ++i)
      inputs.push_back(resolveInput(node, static_cast<int>(i)));
    return inputs;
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
  for (PhGraphNode *node : order) {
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
      if (std::ranges::find(outputs, node) != outputs.end())
        outputBuses.push_back(input);
      break;
    }

    case PhSignalRole::Processor: {
      if (cut.count(node)) {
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
        chain->addProcess(std::move(ends.read),
                          std::vector<PhAudioChain::Port>{}, buffers,
                          parametersOf(node), stepKey(node));
        busesOf[node] = buffers;
        loopEnds.push_back({node, std::move(ends.write)});
        break;
      }

      // Widths first: a node that has to size something to the speaker layout
      // needs to be told what it is being built for, not to remember what it
      // was asked last time.
      const std::vector<PhAudioChain::Port> inputs = resolveInputs(node);
      const std::vector<int> inputWidths = widthsOf(inputs);
      const std::vector<int> widths =
          outputWidths(node, inputWidths, deviceChannels);

      PhAudioProcessSetup own = setup;
      own.inputChannels = sumOf(inputWidths);
      own.outputChannels = sumOf(widths);

      std::string failure;
      auto processor = processorOf(node, own, failure);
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
                        parametersOf(node), stepKey(node));
      busesOf[node] = buffers;
      break;
    }
    }
  }
  for (LoopEnd &end : loopEnds)
    chain->addProcess(std::move(end.write), resolveInputs(end.node),
                      std::vector<int>{}, parametersOf(end.node),
                      stepKey(end.node, true));

  // Always a fresh bus at the device's width, even for a single contributor:
  // what reaches the destination may be one channel, and the device is not,
  // so something has to widen it. Doing it here means one rule instead of two.
  const int finalBus = chain->addBuffer(deviceChannels);
  chain->addClear(finalBus);
  for (int source : outputBuses)
    chain->addSum(source, finalBus);
  chain->setOutputBuffer(finalBus);

  chain->prepare(setup);
  result.chain = std::move(chain);
  return result;
}
