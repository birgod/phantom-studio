#pragma once

#include <ml/PhMlTrainer.hpp>

// Trains a LightGBM gradient-boosting model from a tensor dataset and saves it
// as a text model that PhLightGbmBackend can load back. Per-iteration training
// metrics are streamed through the fit() callback. The LightGBM C API stays in
// the .cpp (pimpl).
class PhLightGbmTrainer : public PhMlTrainer {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhLightGbmTrainer();
  ~PhLightGbmTrainer() override;

  bool fit(const PhMlDatasetView &data, const PhMlTrainConfig &config,
           const MetricCallback &onMetric) override;
  bool save(const std::string &path) override;
};
