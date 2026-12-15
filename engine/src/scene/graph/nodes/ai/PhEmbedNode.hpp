#pragma once

#include "reflection/PhApi.hpp"
#include "scene/graph/PhRequestGraphNode.hpp"

#include <memory>

// Embeds text into a vector with the embedder wired into `embedder` (a
// plugin's embedding node). The blocking call runs off the graph thread via
// PhAsyncGraphNode. The embedding is emitted as a 1-D Float32 "tensor", so it
// flows straight into the ML graph. Inputs: "trigger" (exec), "text",
// "embedder". Outputs: "embedding" (tensor), "error", "done" and "failed"
// (exec).
class PH_API PhEmbedNode : public PhRequestGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhEmbedNode();
  ~PhEmbedNode() override;

protected:
  bool prepareJob() override;
  PhRequestOutcome runRequest() override;
  void publishResult() override;
  void onProcessTick() override;
  void onAsyncReset() override;
};
