#pragma once

#include "core/PhTensor.hpp"
#include "reflection/PhApi.hpp"

#include <functional>
#include <map>
#include <memory>
#include <string>

// Training data: a feature matrix [nrow, ncol] and per-row labels [nrow].
// Features are Float32 or Float64; labels are Float32 (regression target or
// class id). Held by shared_ptr, immutable during fit().
struct PhMlDatasetView {
  std::shared_ptr<PhTensor> features;
  std::shared_ptr<PhTensor> labels;
};

// Backend-interpreted training configuration. `objective` names the task
// (e.g. "regression", "binary", "multiclass"); `params` carries
// backend-specific hyperparameters as strings.
struct PhMlTrainConfig {
  std::string objective;
  int iterations = 100;
  std::map<std::string, std::string> params;
};

// One training metric sample, reported per iteration.
struct PhMlTrainMetric {
  int iteration = 0;
  double value = 0.0; // primary training metric / loss
  std::string name;   // metric name (e.g. "l2")
};

// Abstract trainer: fits a model on a dataset and can save it so it loads back
// as a PhMlSession. Implemented by plugins whose backend supportsTraining()
// (LightGBM now; Torch later). fit() is blocking; callers run it off-thread and
// receive per-iteration metrics through the callback.
class PH_API PhMlTrainer {
public:
  using MetricCallback = std::function<void(const PhMlTrainMetric &)>;

  virtual ~PhMlTrainer() = default;

  virtual bool fit(const PhMlDatasetView &data, const PhMlTrainConfig &config,
                   const MetricCallback &onMetric) = 0;

  // Persist the trained model to `path` (loadable via the matching backend).
  virtual bool save(const std::string &path) = 0;
};
