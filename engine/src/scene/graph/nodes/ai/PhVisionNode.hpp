#pragma once

#include "PhApi.hpp"
#include "PhAsyncGraphNode.hpp"
#include <memory>
#include <string>

// Sends an image plus a prompt to a vision-capable AI provider (resolved from
// PhAiServer) and returns the model's text answer. The image is encoded
// (PNG/JPEG) and attached to the request as a multimodal message; the blocking
// provider call runs off the graph thread via PhAsyncGraphNode. This bridges
// the image graph ([[image-graph-feature]]) and the viewport into the AI.
// Inputs: "trigger" (exec), "prompt", "image". Outputs: "response", "error",
// "done" and "failed" (exec).
class PH_API PhVisionNode : public PhAsyncGraphNode {
public:
  enum class Format { Png, Jpeg };

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhVisionNode();
  ~PhVisionNode() override;

  const std::string &provider() const; // empty = default provider
  void setProvider(const std::string &provider);
  const std::string &model() const;
  void setModel(const std::string &model);
  // The dropdowns (options_method).
  std::string providerChoices() const;
  std::string modelChoices() const;
  Format format() const;
  void setFormat(Format format);
  int maxTokens() const;
  void setMaxTokens(int maxTokens);

protected:
  bool prepareJob() override;
  void runJob() override;
  void publishResult() override;
  void onProcessTick() override;
  void onAsyncReset() override;
};
