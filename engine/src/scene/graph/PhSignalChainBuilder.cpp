#include "scene/graph/PhSignalChainBuilder.hpp"

#include "scene/graph/PhGraphConnection.hpp"
#include "scene/graph/PhGraphContainer.hpp"
#include "scene/graph/PhGraphPort.hpp"
#include "scene/graph/PhGroupNode.hpp"
#include "scene/graph/PhSignalExpressionCompiler.hpp"
#include "scene/graph/PhSignalGraphNode.hpp"

#include <algorithm>
#include <format>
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

// One signal link, resolved from a connection.
struct Link {
  PhGraphNode *from = nullptr;
  PhGraphNode *to = nullptr;
};

// A group joins the signal graph when its interface carries signal, and what
// it contributes is one processor: its contents are folded into a single
// per-sample program rather than compiled into steps of this chain. That is
// the whole point of a group here -- two signals meeting at one operator, and
// a value reaching back a sample, neither of which a chain can express.
PhGroupNode *asSignalGroup(PhGraphNode *node) {
  auto *group = dynamic_cast<PhGroupNode *>(node);
  if (!group)
    return nullptr;
  for (PhGraphPort *port : group->getAllPorts())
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
int groupOutputChannels(PhGroupNode *group) {
  int outputs = 0;
  for (PhGraphNode *node : group->container().getNodes())
    if (roleOf(node) == PhSignalRole::DeviceOutput)
      ++outputs;
  return std::max(1, outputs);
}

int widthOf(PhGraphNode *node, int inputWidth, int deviceChannels) {
  if (auto *signal = dynamic_cast<PhSignalGraphNode *>(node))
    return signal->outputChannels(inputWidth, deviceChannels);
  if (auto *group = asSignalGroup(node))
    return groupOutputChannels(group);
  return inputWidth;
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
    error = std::format("\"{}\": {}", group->getName(), folded.error);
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
  for (PhGraphNode *node : container.getNodes())
    if (isSignalUnit(node))
      nodes.push_back(node);
  return nodes;
}

std::vector<Link> signalLinks(const PhGraphContainer &container) {
  std::vector<Link> links;
  for (PhGraphConnection *conn : container.getConnections()) {
    const PhGraphPort *from = conn ? conn->fromPort() : nullptr;
    const PhGraphPort *to = conn ? conn->toPort() : nullptr;
    if (!isSignalPort(from) || !isSignalPort(to))
      continue;
    PhGraphNode *fromNode = from->getNode();
    PhGraphNode *toNode = to->getNode();
    if (fromNode && toNode && fromNode != toNode && isSignalUnit(fromNode) &&
        isSignalUnit(toNode))
      links.push_back({fromNode, toNode});
  }
  return links;
}

} // namespace

uint64_t phSignalChainSignature(const PhGraphContainer &container) {
  uint64_t seed = 14695981039346656037ull;

  // Document order is the container's own, and it is what the compile falls
  // back on, so it belongs in the signature rather than being sorted away.
  for (PhGraphNode *node : signalNodes(container)) {
    seed = hashInto(seed, node->getId());
    seed = hashInto(seed, static_cast<uint64_t>(roleOf(node)));
    if (auto *signal = dynamic_cast<PhSignalGraphNode *>(node))
      seed = hashInto(seed, signal->processorSignature());
    // A group's whole interior is baked into one program, so an edit anywhere
    // inside it is a different program -- which the same walk finds.
    if (auto *group = asSignalGroup(node))
      seed = hashInto(seed, phSignalChainSignature(group->container()));
  }
  for (PhGraphConnection *conn : container.getConnections()) {
    const PhGraphPort *from = conn ? conn->fromPort() : nullptr;
    const PhGraphPort *to = conn ? conn->toPort() : nullptr;
    if (!isSignalPort(from) || !isSignalPort(to))
      continue;
    seed = hashInto(seed, from->getId());
    seed = hashInto(seed, to->getId());
  }
  return seed;
}

PhSignalChainBuild phBuildSignalChain(const PhGraphContainer &container,
                                      const PhAudioProcessSetup &setup) {
  PhSignalChainBuild result;
  result.signature = phSignalChainSignature(container);

  const std::vector<PhGraphNode *> nodes = signalNodes(container);
  const std::vector<Link> links = signalLinks(container);

  std::vector<PhGraphNode *> outputs;
  for (PhGraphNode *node : nodes)
    if (roleOf(node) == PhSignalRole::DeviceOutput)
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
  std::map<PhGraphNode *, std::vector<PhGraphNode *>> feeders;
  for (const Link &link : links)
    feeders[link.to].push_back(link.from);

  std::set<PhGraphNode *> reachable;
  std::vector<PhGraphNode *> pending = outputs;
  while (!pending.empty()) {
    PhGraphNode *node = pending.back();
    pending.pop_back();
    if (!reachable.insert(node).second)
      continue;
    for (PhGraphNode *feeder : feeders[node])
      pending.push_back(feeder);
  }

  // Kahn over the reachable nodes, seeded in document order so equally-ready
  // nodes keep the order a person sees.
  std::map<PhGraphNode *, int> indegree;
  for (PhGraphNode *node : nodes)
    if (reachable.count(node))
      indegree[node] = 0;
  for (const Link &link : links)
    if (reachable.count(link.to) && reachable.count(link.from))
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
        if (link.from == node && reachable.count(link.to))
          --indegree[link.to];
      progress = true;
      break;
    }
  }
  if (order.size() != reachable.size()) {
    result.error = "the signal graph has a cycle; feedback needs a node that "
                   "delays by a block";
    return result;
  }

  const int deviceChannels = std::max(1, setup.outputChannels);

  // Bus 0 is silence: what an unconnected signal input reads, as in Max, where
  // an unconnected inlet is zero rather than whatever was last there.
  const int silenceBus = chain->addBuffer(deviceChannels);
  chain->addClear(silenceBus);

  int deviceInputBus = -1;
  std::map<PhGraphNode *, int> busOf;

  const auto resolveInput = [&](PhGraphNode *node) {
    std::vector<int> sources;
    for (PhGraphNode *feeder : feeders[node])
      if (auto it = busOf.find(feeder); it != busOf.end())
        sources.push_back(it->second);

    if (sources.empty())
      return silenceBus;
    if (sources.size() == 1)
      return sources.front();

    // Several things heard at once is a sum, which is the whole reason the
    // chain is a program over buses rather than a line. The join is as wide as
    // the widest thing joining it; anything narrower spreads into it.
    int width = 1;
    for (int bus : sources)
      width = std::max(width, chain->bufferChannels(bus));
    const int mixBus = chain->addBuffer(width);
    chain->addClear(mixBus);
    for (int bus : sources)
      chain->addSum(bus, mixBus);
    return mixBus;
  };

  std::vector<int> outputBuses;
  for (PhGraphNode *node : order) {
    const int inputBuffer = resolveInput(node);

    switch (roleOf(node)) {
    case PhSignalRole::DeviceInput:
      if (deviceInputBus < 0) {
        deviceInputBus = chain->addBuffer(deviceChannels);
        chain->setInputBuffer(deviceInputBus);
      }
      busOf[node] = deviceInputBus;
      break;

    case PhSignalRole::DeviceOutput:
      busOf[node] = inputBuffer;
      outputBuses.push_back(inputBuffer);
      break;

    case PhSignalRole::Processor: {
      // Widths first: a node that has to size something to the speaker layout
      // needs to be told what it is being built for, not to remember what it
      // was asked last time.
      const int inputWidth = chain->bufferChannels(inputBuffer);
      const int width = std::max(1, widthOf(node, inputWidth, deviceChannels));

      PhAudioProcessSetup own = setup;
      own.inputChannels = inputWidth;
      own.outputChannels = width;

      std::string failure;
      auto processor = processorOf(node, own, failure);
      if (!failure.empty()) {
        result.error = failure;
        return result;
      }
      if (!processor) {
        busOf[node] = inputBuffer; // contributes nothing: pass its input along
        break;
      }
      const int outputBuffer = chain->addBuffer(width);
      chain->addProcess(std::move(processor), inputBuffer, outputBuffer,
                        parametersOf(node));
      busOf[node] = outputBuffer;
      break;
    }
    }
  }

  // Always a fresh bus at the device's width, even for a single contributor:
  // what reaches the destination may be one channel, and the device is not,
  // so something has to widen it. Doing it here means one rule instead of two.
  const int finalBus = chain->addBuffer(deviceChannels);
  chain->addClear(finalBus);
  for (int bus : outputBuses)
    chain->addSum(bus, finalBus);
  chain->setOutputBuffer(finalBus);

  chain->prepare(setup);
  result.chain = std::move(chain);
  return result;
}
