#pragma once

#include "reflection/PhApi.hpp"
#include "scene/graph/PhAsyncGraphNode.hpp"

#include <memory>
#include <string>

// Trains an ML model from a feature matrix + labels using a training-capable
// backend (resolved by name, PhProviderServer), then saves it so a
// PhModelResource / PhModelInferNode can load it back. The blocking fit() runs
// off the graph thread via PhAsyncGraphNode. Inputs: "trigger" (exec),
// "features" (tensor [N,F]), "labels" (tensor [N]). Outputs: "modelPath",
// "metric" (final training metric), "error", "done" and "failed" (exec).
class PH_API PhTrainNode : public PhAsyncGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhTrainNode();
  ~PhTrainNode() override;

  // Backend name (e.g. "lightgbm"); empty uses the default backend.
  const std::string &backend() const;
  void setBackend(const std::string &backend);
  const std::string &objective() const;
  void setObjective(const std::string &objective);
  int iterations() const;
  void setIterations(int iterations);
  // File the trained model is written to (loadable via the same backend).
  const std::string &savePath() const;
  void setSavePath(const std::string &savePath);

protected:
  bool prepareJob() override;
  void runJob() override;
  void publishResult() override;
  void onProcessTick() override;
  void onAsyncReset() override;
};
