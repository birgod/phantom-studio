#pragma once

#include "reflection/PhApi.hpp"
#include "scene/graph/PhRequestGraphNode.hpp"

#include <memory>
#include <string>

struct PhGraphSignature;

// What a PhGraphReferenceNode of a graph that runs per event has inside: runs
// it on "start" and waits for its end, with the graph it is in going on
// meanwhile. Not a node to place.
class PH_API PhGraphCallNode : public PhRequestGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhGraphCallNode();
  ~PhGraphCallNode() override;

  // The graph, by its asset's id or its path, and the pins it has.
  void setAsset(const std::string &graph, const PhGraphSignature &signature);

protected:
  void onLoad() override;
  void onUnload() override;
  bool prepareJob() override;
  PhRequestOutcome runRequest() override;
  void publishResult() override;
  void onProcessTick() override;
  void onAsyncReset() override;
};
