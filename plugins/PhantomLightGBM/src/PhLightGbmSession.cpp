#include "PhLightGbmSession.hpp"

#include <core/PhLog.hpp>
#include <core/PhTensor.hpp>

#include <LightGBM/c_api.h>

namespace {

// Resolve (nrow, ncol) from a tensor shape: [rows, cols] or a single [cols]
// row.
bool resolveMatrix(const PhTensor &t, int32_t &nrow, int32_t &ncol) {
  if (t.rank() == 2) {
    nrow = static_cast<int32_t>(t.dim(0));
    ncol = static_cast<int32_t>(t.dim(1));
  } else if (t.rank() == 1) {
    nrow = 1;
    ncol = static_cast<int32_t>(t.dim(0));
  } else {
    return false;
  }
  return nrow > 0 && ncol > 0;
}

} // namespace

struct PhLightGbmSession::Impl {
  BoosterHandle booster = nullptr;
  int numIterations = 0;
  int numFeature = 0;
  int64_t numClass = 1; // predictions per row
};

PhLightGbmSession::PhLightGbmSession(const PhModelDesc &desc)
    : _impl(std::make_unique<Impl>()) {
  if (LGBM_BoosterCreateFromModelfile(desc.path.c_str(), &_impl->numIterations,
                                      &_impl->booster) != 0) {
    PH_LOG_ERROR("LightGBM load failed for {}: {}", desc.path,
                 LGBM_GetLastError());
    _impl->booster = nullptr;
    return;
  }
  LGBM_BoosterGetNumFeature(_impl->booster, &_impl->numFeature);
  // Predictions-per-row (num classes) = output length for a single row.
  LGBM_BoosterCalcNumPredict(_impl->booster, 1, C_API_PREDICT_NORMAL, 0,
                             _impl->numIterations, &_impl->numClass);
}

PhLightGbmSession::~PhLightGbmSession() {
  if (_impl->booster)
    LGBM_BoosterFree(_impl->booster);
}

bool PhLightGbmSession::isValid() const { return _impl->booster != nullptr; }

std::vector<PhTensorSpec> PhLightGbmSession::inputSpecs() const {
  return {{"input", {-1, _impl->numFeature}, PhTensorDType::Float32}};
}

std::vector<PhTensorSpec> PhLightGbmSession::outputSpecs() const {
  return {{"output", {-1, _impl->numClass}, PhTensorDType::Float64}};
}

PhTensorMap PhLightGbmSession::run(const PhTensorMap &inputs) {
  if (!_impl->booster)
    return {};

  // Accept "input" (the spec name) or the single provided tensor.
  std::shared_ptr<PhTensor> in;
  if (auto it = inputs.find("input"); it != inputs.end())
    in = it->second;
  else if (inputs.size() == 1)
    in = inputs.begin()->second;
  if (!in) {
    PH_LOG_ERROR("LightGBM run missing input matrix");
    return {};
  }

  const void *data = nullptr;
  int dataType = 0;
  if (in->dtype() == PhTensorDType::Float32) {
    data = in->floatData();
    dataType = C_API_DTYPE_FLOAT32;
  } else if (in->dtype() == PhTensorDType::Float64) {
    data = in->doubleData();
    dataType = C_API_DTYPE_FLOAT64;
  } else {
    PH_LOG_ERROR("LightGBM input must be float32 or float64");
    return {};
  }

  int32_t nrow = 0, ncol = 0;
  if (!resolveMatrix(*in, nrow, ncol))
    return {};

  int64_t outLen = 0;
  LGBM_BoosterCalcNumPredict(_impl->booster, nrow, C_API_PREDICT_NORMAL, 0,
                             _impl->numIterations, &outLen);
  if (outLen <= 0)
    return {};

  auto out = std::make_shared<PhTensor>(
      std::vector<int64_t>{nrow, outLen / nrow}, PhTensorDType::Float64);
  int64_t written = 0;
  if (LGBM_BoosterPredictForMat(_impl->booster, data, dataType, nrow, ncol,
                                /*is_row_major=*/1, C_API_PREDICT_NORMAL, 0,
                                _impl->numIterations, "", &written,
                                out->doubleData()) != 0) {
    PH_LOG_ERROR("LightGBM predict failed: {}", LGBM_GetLastError());
    return {};
  }

  PhTensorMap outputs;
  outputs["output"] = std::move(out);
  return outputs;
}
