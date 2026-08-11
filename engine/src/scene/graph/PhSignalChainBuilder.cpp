#include "PhSignalChainBuilder.hpp"
#include "PhGraphConnection.hpp"
#include "PhGraphContainer.hpp"
#include "PhGraphPort.hpp"
#include "PhSignalGraphNode.hpp"
#include <algorithm>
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

// One signal link between two signal nodes, resolved from a connection.
struct Link {
  PhSignalGraphNode *from = nullptr;
  PhSignalGraphNode *to = nullptr;
};

std::vector<PhSignalGraphNode *>
signalNodes(const PhGraphContainer &container) {
  std::vector<PhSignalGraphNode *> nodes;
  for (PhGraphNode *node : container.getNodes())
    if (auto *signal = dynamic_cast<PhSignalGraphNode *>(node))
      nodes.push_back(signal);
  return nodes;
}

std::vector<Link> signalLinks(const PhGraphContainer &container) {
  std::vector<Link> links;
  for (PhGraphConnection *conn : container.getConnections()) {
    const PhGraphPort *from = conn ? conn->fromPort() : nullptr;
    const PhGraphPort *to = conn ? conn->toPort() : nullptr;
    if (!isSignalPort(from) || !isSignalPort(to))
      continue;
    auto *fromNode = dynamic_cast<PhSignalGraphNode *>(from->getNode());
    auto *toNode = dynamic_cast<PhSignalGraphNode *>(to->getNode());
    if (fromNode && toNode && fromNode != toNode)
      links.push_back({fromNode, toNode});
  }
  return links;
}

} // namespace

uint64_t phSignalChainSignature(const PhGraphContainer &container) {
  uint64_t seed = 14695981039346656037ull;

  // Document order is the container's own, and it is what the compile falls
  // back on, so it belongs in the signature rather than being sorted away.
  for (PhSignalGraphNode *node : signalNodes(container)) {
    seed = hashInto(seed, node->getId());
    seed = hashInto(seed, node->processorSignature());
    seed = hashInto(seed, static_cast<uint64_t>(node->signalRole()));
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

  const std::vector<PhSignalGraphNode *> nodes = signalNodes(container);
  const std::vector<Link> links = signalLinks(container);

  std::vector<PhSignalGraphNode *> outputs;
  for (PhSignalGraphNode *node : nodes)
    if (node->signalRole() == PhSignalRole::DeviceOutput)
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
  std::map<PhSignalGraphNode *, std::vector<PhSignalGraphNode *>> feeders;
  for (const Link &link : links)
    feeders[link.to].push_back(link.from);

  std::set<PhSignalGraphNode *> reachable;
  std::vector<PhSignalGraphNode *> pending = outputs;
  while (!pending.empty()) {
    PhSignalGraphNode *node = pending.back();
    pending.pop_back();
    if (!reachable.insert(node).second)
      continue;
    for (PhSignalGraphNode *feeder : feeders[node])
      pending.push_back(feeder);
  }

  // Kahn over the reachable nodes, seeded in document order so equally-ready
  // nodes keep the order a person sees.
  std::map<PhSignalGraphNode *, int> indegree;
  for (PhSignalGraphNode *node : nodes)
    if (reachable.count(node))
      indegree[node] = 0;
  for (const Link &link : links)
    if (reachable.count(link.to) && reachable.count(link.from))
      ++indegree[link.to];

  std::vector<PhSignalGraphNode *> order;
  std::set<PhSignalGraphNode *> emitted;
  for (bool progress = true; progress;) {
    progress = false;
    for (PhSignalGraphNode *node : nodes) {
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
  const int silenceBus = chain->addBus(deviceChannels);
  chain->addClear(silenceBus);

  int deviceInputBus = -1;
  std::map<PhSignalGraphNode *, int> busOf;

  const auto resolveInput = [&](PhSignalGraphNode *node) {
    std::vector<int> sources;
    for (PhSignalGraphNode *feeder : feeders[node])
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
      width = std::max(width, chain->busChannels(bus));
    const int mixBus = chain->addBus(width);
    chain->addClear(mixBus);
    for (int bus : sources)
      chain->addSum(bus, mixBus);
    return mixBus;
  };

  std::vector<int> outputBuses;
  for (PhSignalGraphNode *node : order) {
    const int inputBus = resolveInput(node);

    switch (node->signalRole()) {
    case PhSignalRole::DeviceInput:
      if (deviceInputBus < 0) {
        deviceInputBus = chain->addBus(deviceChannels);
        chain->setInputBus(deviceInputBus);
      }
      busOf[node] = deviceInputBus;
      break;

    case PhSignalRole::DeviceOutput:
      busOf[node] = inputBus;
      outputBuses.push_back(inputBus);
      break;

    case PhSignalRole::Processor: {
      // Widths first: a node that has to size something to the speaker layout
      // needs to be told what it is being built for, not to remember what it
      // was asked last time.
      const int inputWidth = chain->busChannels(inputBus);
      const int width =
          std::max(1, node->outputChannels(inputWidth, deviceChannels));

      PhAudioProcessSetup own = setup;
      own.inputChannels = inputWidth;
      own.outputChannels = width;

      auto processor = node->createProcessor(own);
      if (!processor) {
        busOf[node] = inputBus; // contributes nothing: pass its input along
        break;
      }
      const int outputBus = chain->addBus(width);
      chain->addProcess(std::move(processor), inputBus, outputBus,
                        node->parameters());
      busOf[node] = outputBus;
      break;
    }
    }
  }

  // Always a fresh bus at the device's width, even for a single contributor:
  // what reaches the destination may be one channel, and the device is not,
  // so something has to widen it. Doing it here means one rule instead of two.
  const int finalBus = chain->addBus(deviceChannels);
  chain->addClear(finalBus);
  for (int bus : outputBuses)
    chain->addSum(bus, finalBus);
  chain->setOutputBus(finalBus);

  chain->prepare(setup);
  result.chain = std::move(chain);
  return result;
}
