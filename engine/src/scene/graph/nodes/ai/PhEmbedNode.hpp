#pragma once

#include "PhApi.hpp"
#include "PhAsyncGraphNode.hpp"
#include <memory>
#include <string>

// Embeds text into a vector using an embedding-capable AI provider (resolved
// from PhAiServer). The blocking embed() call runs off the graph thread via
// PhAsyncGraphNode. The embedding is emitted as a 1-D Float32 "tensor", so it
// flows straight into the ML graph. Inputs: "trigger" (exec), "text". Outputs:
// "embedding" (tensor), "error", "done" and "failed" (exec).
class PH_API PhEmbedNode : public PhAsyncGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhEmbedNode();
  ~PhEmbedNode() override;

  // Provider name to use; empty picks the first embedding-capable provider
  // (falling back to the default).
  const std::string &provider() const;
  void setProvider(const std::string &provider);
  // The dropdowns (options_method).
  std::string providerChoices() const;

protected:
  bool prepareJob() override;
  void runJob() override;
  void publishResult() override;
  void onProcessTick() override;
  void onAsyncReset() override;
};
