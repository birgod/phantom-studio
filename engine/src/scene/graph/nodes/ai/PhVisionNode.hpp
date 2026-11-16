#pragma once

#include "reflection/PhApi.hpp"
#include "scene/graph/PhAsyncGraphNode.hpp"

#include <memory>

// Sends an image plus a prompt to the model wired into `model` (one that sees
// images) and returns its text answer. The image is encoded (PNG/JPEG) and
// attached to the request as a multimodal message; the blocking call runs off
// the graph thread via PhAsyncGraphNode. This bridges the image graph and the
// viewport into the AI. Inputs: "trigger" (exec), "prompt", "image", "model".
// Outputs: "response", "error", "done" and "failed" (exec).
class PH_API PhVisionNode : public PhAsyncGraphNode {
public:
  enum class Format { Png, Jpeg };

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhVisionNode();
  ~PhVisionNode() override;

  Format format() const;
  void setFormat(Format format);

protected:
  bool prepareJob() override;
  void runJob() override;
  void publishResult() override;
  void onProcessTick() override;
  void onAsyncReset() override;
};
