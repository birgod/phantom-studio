#pragma once

#include "PhApi.hpp"
#include "PhAsyncGraphNode.hpp"
#include "PhRef.hpp"
#include <memory>

class PhModelResource;

// Runs inference on a referenced ML model. Input/output tensor ports are built
// dynamically from the model's I/O specs (one "tensor" port per spec). The
// blocking session run happens on a worker thread (PhAsyncGraphNode); results
// are published back to the output ports. This turns a node graph into a
// real-time inference pipeline (sensor -> tensor -> model -> control).
class PH_API PhModelInferNode : public PhAsyncGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhModelInferNode();
  ~PhModelInferNode() override;

  PhSharedRef<PhModelResource> model() const;
  void setModel(PhSharedRef<PhModelResource> model);

protected:
  void onLoad() override;
  void onUnload() override;

  bool prepareJob() override;
  void runJob() override;
  void publishResult() override;
  void onProcessTick() override;
  void onAsyncReset() override;

private:
  void syncPorts();
};
