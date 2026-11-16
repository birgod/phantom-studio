#pragma once

#include "core/PhRef.hpp"
#include "reflection/PhApi.hpp"
#include "scene/graph/PhAsyncGraphNode.hpp"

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

  PhRef<PhModelResource> model() const;
  void setModel(PhRef<PhModelResource> model);

protected:
  bool prepareJob() override;
  void runJob() override;
  void publishResult() override;
  void onProcessTick() override;
  void onAsyncReset() override;

private:
  void syncPorts();
};
