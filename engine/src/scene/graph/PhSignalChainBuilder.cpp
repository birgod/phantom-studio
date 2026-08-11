#include "PhSignalChainBuilder.hpp"
#include "PhGraphConnection.hpp"
#include "PhGraphContainer.hpp"
#include "PhGraphPort.hpp"
#include "PhSignalGraphNode.hpp"
#include <algorithm>
#include <format>
#include <map>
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
  const PhGraphPort *fromPort = nullptr;
  const PhGraphPort *toPort = nullptr;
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
    if (fromNode && toNode)
      links.push_back({fromNode, toNode, from, to});
  }
  return links;
}

} // namespace

uint64_t phSignalChainSignature(const PhGraphContainer &container) {
  uint64_t seed = 14695981039346656037ull;

  // Document order is the container's own, and it is what the chain falls back
  // on, so it belongs in the signature rather than being sorted away.
  for (PhSignalGraphNode *node : signalNodes(container)) {
    seed = hashInto(seed, node->getId());
    seed = hashInto(seed, node->processorSignature());
  }
  for (const Link &link : signalLinks(container)) {
    seed = hashInto(seed, link.fromPort->getId());
    seed = hashInto(seed, link.toPort->getId());
  }
  return seed;
}

PhSignalChainBuild phBuildSignalChain(const PhGraphContainer &container,
                                      const PhAudioProcessSetup &setup) {
  PhSignalChainBuild result;
  result.signature = phSignalChainSignature(container);

  const std::vector<PhSignalGraphNode *> nodes = signalNodes(container);
  const std::vector<Link> links = signalLinks(container);

  std::map<const PhSignalGraphNode *, size_t> index;
  for (size_t i = 0; i < nodes.size(); ++i)
    index[nodes[i]] = i;

  // A chain is a line. Anything that would have to be summed or copied to fit
  // is refused rather than flattened, because a flattened branch is audio that
  // is wrong without looking broken.
  std::map<const PhGraphPort *, int> inCount;
  std::map<const PhGraphPort *, int> outCount;
  for (const Link &link : links) {
    ++inCount[link.toPort];
    ++outCount[link.fromPort];
  }
  for (const auto &[port, count] : inCount) {
    if (count > 1) {
      result.error = std::format("signal input \"{}\" has {} sources; summing "
                                 "needs a bus",
                                 port->getName(), count);
      return result;
    }
  }
  for (const auto &[port, count] : outCount) {
    if (count > 1) {
      result.error = std::format("signal output \"{}\" feeds {} inputs; "
                                 "fan-out needs a bus",
                                 port->getName(), count);
      return result;
    }
  }

  // Separate groups of signal nodes are separate chains, and running them one
  // after another is not the same as running them at once.
  std::vector<size_t> component(nodes.size());
  for (size_t i = 0; i < nodes.size(); ++i)
    component[i] = i;
  const auto root = [&](size_t i) {
    while (component[i] != i)
      i = component[i] = component[component[i]];
    return i;
  };
  for (const Link &link : links) {
    const size_t a = root(index[link.from]);
    const size_t b = root(index[link.to]);
    if (a != b)
      component[a] = b;
  }
  size_t components = 0;
  for (size_t i = 0; i < nodes.size(); ++i)
    if (root(i) == i)
      ++components;
  if (components > 1) {
    result.error =
        std::format("the signal nodes form {} separate chains; only one can "
                    "reach the output without a bus",
                    components);
    return result;
  }

  // Kahn, seeded in document order so an unconnected graph keeps the order a
  // person sees rather than whichever one the container happened to yield.
  std::vector<int> indegree(nodes.size(), 0);
  std::vector<std::vector<size_t>> edges(nodes.size());
  for (const Link &link : links) {
    edges[index[link.from]].push_back(index[link.to]);
    ++indegree[index[link.to]];
  }

  std::vector<size_t> order;
  order.reserve(nodes.size());
  std::vector<bool> emitted(nodes.size(), false);
  for (bool progress = true; progress;) {
    progress = false;
    for (size_t i = 0; i < nodes.size(); ++i) {
      if (emitted[i] || indegree[i] != 0)
        continue;
      emitted[i] = true;
      order.push_back(i);
      for (size_t next : edges[i])
        --indegree[next];
      progress = true;
      break; // restart so document order wins among the ready nodes
    }
  }
  if (order.size() != nodes.size()) {
    result.error = "the signal graph has a cycle; feedback needs a node that "
                   "delays by a block";
    return result;
  }

  auto chain = std::make_unique<PhAudioChain>();
  for (size_t i : order)
    chain->add(nodes[i]->createProcessor());
  chain->prepare(setup);
  result.chain = std::move(chain);
  return result;
}
