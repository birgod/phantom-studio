#include "PhLightGbmTrainer.hpp"

#include <core/PhLog.hpp>
#include <core/PhTensor.hpp>

#include <string>
#include <vector>

#include <LightGBM/c_api.h>

namespace {

std::string buildParams(const PhMlTrainConfig &config) {
  std::string params = "objective=" + config.objective;
  bool hasVerbose = false;
  for (const auto &[k, v] : config.params) {
    params += " " + k + "=" + v;
    if (k == "verbose")
      hasVerbose = true;
  }
  if (!hasVerbose)
    params += " verbose=-1";
  return params;
}

// Feature matrix pointer + LightGBM dtype. Null on unsupported dtype.
const void *matrixData(const PhTensor &t, int &dtype) {
  if (t.dtype() == PhTensorDType::Float32) {
    dtype = C_API_DTYPE_FLOAT32;
    return t.data();
  }
  if (t.dtype() == PhTensorDType::Float64) {
    dtype = C_API_DTYPE_FLOAT64;
    return t.data();
  }
  return nullptr;
}

// Labels as float32 (LightGBM's label field dtype).
std::vector<float> labelsAsFloat(const PhTensor &t) {
  const int64_t n = t.elementCount();
  std::vector<float> out(static_cast<size_t>(n));
  if (const float *f = t.floatData()) {
    for (int64_t i = 0; i < n; ++i)
      out[i] = f[i];
  } else if (const double *d = t.doubleData()) {
    for (int64_t i = 0; i < n; ++i)
      out[i] = static_cast<float>(d[i]);
  } else {
    out.clear();
  }
  return out;
}

std::vector<std::string> evalNames(BoosterHandle booster, int nEval) {
  std::vector<std::string> names;
  if (nEval <= 0)
    return names;
  const size_t bufLen = 128;
  std::vector<std::vector<char>> bufs(nEval, std::vector<char>(bufLen, 0));
  std::vector<char *> ptrs(nEval);
  for (int i = 0; i < nEval; ++i)
    ptrs[i] = bufs[i].data();
  int outLen = 0;
  size_t outBufLen = 0;
  if (LGBM_BoosterGetEvalNames(booster, nEval, &outLen, bufLen, &outBufLen,
                               ptrs.data()) == 0) {
    for (int i = 0; i < nEval && i < outLen; ++i)
      names.emplace_back(ptrs[i]);
  }
  return names;
}

} // namespace

struct PhLightGbmTrainer::Impl {
  BoosterHandle booster = nullptr;
  DatasetHandle dataset = nullptr;

  ~Impl() {
    if (booster)
      LGBM_BoosterFree(booster);
    if (dataset)
      LGBM_DatasetFree(dataset);
  }
};

PhLightGbmTrainer::PhLightGbmTrainer() : _impl(std::make_unique<Impl>()) {}
PhLightGbmTrainer::~PhLightGbmTrainer() = default;

bool PhLightGbmTrainer::fit(const PhMlDatasetView &data,
                            const PhMlTrainConfig &config,
                            const MetricCallback &onMetric) {
  if (!data.features || !data.labels || data.features->rank() != 2) {
    PH_LOG_ERROR("LightGBM train: features must be a [nrow, ncol] matrix");
    return false;
  }
  const int32_t nrow = static_cast<int32_t>(data.features->dim(0));
  const int32_t ncol = static_cast<int32_t>(data.features->dim(1));

  int dtype = 0;
  const void *matrix = matrixData(*data.features, dtype);
  std::vector<float> labels = labelsAsFloat(*data.labels);
  if (!matrix || labels.size() != static_cast<size_t>(nrow)) {
    PH_LOG_ERROR("LightGBM train: unsupported feature/label dtype or size");
    return false;
  }

  const std::string params = buildParams(config);

  // Fresh booster/dataset for this fit.
  if (_impl->booster) {
    LGBM_BoosterFree(_impl->booster);
    _impl->booster = nullptr;
  }
  if (_impl->dataset) {
    LGBM_DatasetFree(_impl->dataset);
    _impl->dataset = nullptr;
  }

  if (LGBM_DatasetCreateFromMat(matrix, dtype, nrow, ncol, /*is_row_major=*/1,
                                params.c_str(), nullptr,
                                &_impl->dataset) != 0) {
    PH_LOG_ERROR("LightGBM train: dataset create failed: {}",
                 LGBM_GetLastError());
    return false;
  }
  if (LGBM_DatasetSetField(_impl->dataset, "label", labels.data(), nrow,
                           C_API_DTYPE_FLOAT32) != 0) {
    PH_LOG_ERROR("LightGBM train: set label failed: {}", LGBM_GetLastError());
    return false;
  }
  if (LGBM_BoosterCreate(_impl->dataset, params.c_str(), &_impl->booster) !=
      0) {
    PH_LOG_ERROR("LightGBM train: booster create failed: {}",
                 LGBM_GetLastError());
    return false;
  }

  int nEval = 0;
  LGBM_BoosterGetEvalCounts(_impl->booster, &nEval);
  const std::vector<std::string> names = evalNames(_impl->booster, nEval);
  std::vector<double> results(nEval > 0 ? nEval : 1);

  const int iterations = config.iterations > 0 ? config.iterations : 100;
  for (int it = 0; it < iterations; ++it) {
    int finished = 0;
    if (LGBM_BoosterUpdateOneIter(_impl->booster, &finished) != 0) {
      PH_LOG_ERROR("LightGBM train: update failed: {}", LGBM_GetLastError());
      return false;
    }
    if (onMetric && nEval > 0) {
      int outLen = 0;
      if (LGBM_BoosterGetEval(_impl->booster, 0, &outLen, results.data()) ==
              0 &&
          outLen > 0) {
        PhMlTrainMetric m;
        m.iteration = it;
        m.value = results[0];
        m.name = names.empty() ? std::string() : names[0];
        onMetric(m);
      }
    }
    if (finished)
      break;
  }
  return true;
}

bool PhLightGbmTrainer::save(const std::string &path) {
  if (!_impl->booster)
    return false;
  if (LGBM_BoosterSaveModel(_impl->booster, 0, 0,
                            C_API_FEATURE_IMPORTANCE_SPLIT,
                            path.c_str()) != 0) {
    PH_LOG_ERROR("LightGBM train: save failed: {}", LGBM_GetLastError());
    return false;
  }
  return true;
}
