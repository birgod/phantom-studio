#include "PhLightGbmBackend.hpp"
#include <LightGBM/c_api.h>
#include <PhMlBackend.hpp>
#include <PhMlTrainer.hpp>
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

// Train a trivial monotonic regression model (label = single feature) with the
// LightGBM C API and save it, returning the model path. Exercises the training
// path and gives the inference test a real, learnable model without any
// external asset.
std::string trainTinyModel() {
  constexpr int nrow = 100;
  constexpr int ncol = 1;
  std::vector<double> data(static_cast<size_t>(nrow) * ncol);
  std::vector<float> label(nrow);
  for (int r = 0; r < nrow; ++r) {
    const double x = r / static_cast<double>(nrow - 1); // 0..1
    data[r] = x;
    label[r] = static_cast<float>(x);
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
  EXPECT_EQ(LGBM_BoosterCreate(dataset,
                               "objective=regression learning_rate=0.5 "
                               "num_leaves=15 min_data_in_leaf=1 "
                               "min_data_in_bin=1 min_sum_hessian_in_leaf=0 "
                               "min_gain_to_split=0 verbose=-1",
                               &booster),
            0);
  for (int i = 0; i < 50; ++i) {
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
  EXPECT_EQ(ins[0].shape.back(), 1);
  ASSERT_EQ(session->outputSpecs().size(), 1u);
  EXPECT_EQ(session->outputSpecs()[0].dtype, PhTensorDType::Float64);

  // Two in-distribution rows; the model learned label = feature, so the larger
  // input predicts higher.
  float feats[2] = {0.2f, 0.8f};
  PhTensorMap inputs;
  inputs["input"] = PhTensor::fromFloats({2, 1}, feats);
  auto outputs = session->run(inputs);

  ASSERT_TRUE(outputs.contains("output"));
  ASSERT_TRUE(outputs["output"] && outputs["output"]->doubleData());
  EXPECT_EQ(outputs["output"]->dim(0), 2);
  const double *y = outputs["output"]->doubleData();
  EXPECT_GT(y[1], y[0]);

  std::filesystem::remove(modelPath);
}

// Train through the PhMlTrainer abstraction (tensor dataset -> fit with metrics
// -> save), then load the saved model back through the backend and predict.
TEST(PhLightGbmBackendTest, TrainerFitSaveLoadPredict) {
  PhLightGbmBackend backend;
  ASSERT_TRUE(backend.supportsTraining());
  auto trainer = backend.createTrainer();
  ASSERT_TRUE(trainer);

  // Monotonic single-feature dataset: label = feature.
  constexpr int nrow = 100;
  std::vector<float> feats(nrow), labels(nrow);
  for (int r = 0; r < nrow; ++r) {
    const float x = r / static_cast<float>(nrow - 1);
    feats[r] = x;
    labels[r] = x;
  }

  PhMlDatasetView data;
  data.features = PhTensor::fromFloats({nrow, 1}, feats.data());
  data.labels = PhTensor::fromFloats({nrow}, labels.data());

  PhMlTrainConfig config;
  config.objective = "regression";
  config.iterations = 30;
  config.params = {{"learning_rate", "0.5"},
                   {"num_leaves", "15"},
                   {"min_data_in_leaf", "1"},
                   {"min_data_in_bin", "1"}};

  std::vector<PhMlTrainMetric> metrics;
  ASSERT_TRUE(trainer->fit(data, config,
                           [&](const PhMlTrainMetric &m) { metrics.push_back(m); }));
  EXPECT_FALSE(metrics.empty());       // per-iteration metrics streamed
  EXPECT_EQ(metrics.back().iteration, 29);

  const std::string path =
      (std::filesystem::temp_directory_path() / "ph_lgbm_trained.txt").string();
  ASSERT_TRUE(trainer->save(path));
  ASSERT_TRUE(std::filesystem::exists(path));

  // Load back and predict: larger input predicts higher.
  PhModelDesc desc;
  desc.path = path;
  auto session = backend.createSession(desc);
  ASSERT_TRUE(session && session->isValid());
  float in[2] = {0.2f, 0.8f};
  PhTensorMap inputs;
  inputs["input"] = PhTensor::fromFloats({2, 1}, in);
  auto out = session->run(inputs);
  ASSERT_TRUE(out.contains("output") && out["output"]->doubleData());
  EXPECT_GT(out["output"]->doubleData()[1], out["output"]->doubleData()[0]);

  std::filesystem::remove(path);
}
