#include "PhLightGbmBackend.hpp"
#include <LightGBM/c_api.h>
#include <PhMlBackend.hpp>
#include <PhTensor.hpp>
#include <filesystem>
#include <gtest/gtest.h>
#include <vector>

// Metadata and graceful failure on a missing model so a bad path never crashes
// the graph.

TEST(PhLightGbmBackendTest, Metadata) {
  PhLightGbmBackend backend;
  EXPECT_EQ(backend.name(), "lightgbm");
  const auto exts = backend.supportedExtensions();
  ASSERT_FALSE(exts.empty());
  EXPECT_EQ(exts[0], ".txt");
  EXPECT_TRUE(backend.supportsDevice(PhMlDevice::Cpu));
}

TEST(PhLightGbmBackendTest, MissingModelYieldsNoSession) {
  PhLightGbmBackend backend;
  PhModelDesc desc;
  desc.path = "/nonexistent/model.txt";
  EXPECT_EQ(backend.createSession(desc), nullptr);
}

namespace {

// Train a trivial regression model (label = sum of 4 features) with the
// LightGBM C API and save it, returning the model path. Exercises the training
// path and gives the inference test a real model without any external asset.
std::string trainTinyModel() {
  constexpr int nrow = 40;
  constexpr int ncol = 4;
  std::vector<double> data(static_cast<size_t>(nrow) * ncol);
  std::vector<float> label(nrow);
  for (int r = 0; r < nrow; ++r) {
    double sum = 0.0;
    for (int c = 0; c < ncol; ++c) {
      const double v = ((r + c) % 5) * 0.25;
      data[static_cast<size_t>(r) * ncol + c] = v;
      sum += v;
    }
    label[r] = static_cast<float>(sum);
  }

  DatasetHandle dataset = nullptr;
  EXPECT_EQ(LGBM_DatasetCreateFromMat(data.data(), C_API_DTYPE_FLOAT64, nrow,
                                      ncol, /*is_row_major=*/1, "", nullptr,
                                      &dataset),
            0);
  EXPECT_EQ(LGBM_DatasetSetField(dataset, "label", label.data(), nrow,
                                 C_API_DTYPE_FLOAT32),
            0);

  BoosterHandle booster = nullptr;
  EXPECT_EQ(LGBM_BoosterCreate(
                dataset,
                "objective=regression num_leaves=3 min_data_in_leaf=1 verbose=-1",
                &booster),
            0);
  for (int i = 0; i < 20; ++i) {
    int finished = 0;
    LGBM_BoosterUpdateOneIter(booster, &finished);
    if (finished)
      break;
  }

  const std::string path =
      (std::filesystem::temp_directory_path() / "ph_lgbm_test_model.txt")
          .string();
  EXPECT_EQ(LGBM_BoosterSaveModel(booster, 0, 0,
                                  C_API_FEATURE_IMPORTANCE_SPLIT, path.c_str()),
            0);

  LGBM_BoosterFree(booster);
  LGBM_DatasetFree(dataset);
  return path;
}

} // namespace

// End-to-end: train a model with the real library, load it through the backend,
// and predict.
TEST(PhLightGbmBackendTest, TrainLoadPredict) {
  const std::string modelPath = trainTinyModel();
  ASSERT_TRUE(std::filesystem::exists(modelPath));

  PhLightGbmBackend backend;
  PhModelDesc desc;
  desc.path = modelPath;
  auto session = backend.createSession(desc);
  ASSERT_TRUE(session && session->isValid());

  const auto ins = session->inputSpecs();
  ASSERT_EQ(ins.size(), 1u);
  EXPECT_EQ(ins[0].shape.back(), 4);
  ASSERT_EQ(session->outputSpecs().size(), 1u);
  EXPECT_EQ(session->outputSpecs()[0].dtype, PhTensorDType::Float64);

  // Two rows: all-zeros (label ~0) and all-ones (label ~4).
  float feats[8] = {0, 0, 0, 0, 1, 1, 1, 1};
  PhTensorMap inputs;
  inputs["input"] = PhTensor::fromFloats({2, 4}, feats);
  auto outputs = session->run(inputs);

  ASSERT_TRUE(outputs.contains("output"));
  ASSERT_TRUE(outputs["output"] && outputs["output"]->doubleData());
  EXPECT_EQ(outputs["output"]->dim(0), 2);
  const double *y = outputs["output"]->doubleData();
  // The model learned label = sum(features); row 1 (ones) should predict higher
  // than row 0 (zeros).
  EXPECT_GT(y[1], y[0]);

  std::filesystem::remove(modelPath);
}
