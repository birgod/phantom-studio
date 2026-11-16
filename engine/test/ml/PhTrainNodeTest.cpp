#include "scene/graph/nodes/ml/PhTrainNode.hpp"

#include "PhEngine.hpp"
#include "core/PhTensor.hpp"
#include "ml/PhMlBackend.hpp"
#include "ml/PhMlServer.hpp"
#include "scene/graph/PhGraphPort.hpp"

#include <cstdio>
#include <fstream>
#include <memory>
#include <thread>

#include <gtest/gtest.h>

namespace {

// A trainer that reports per-iteration metrics and writes a dummy model file.
class MockTrainer : public PhMlTrainer {
public:
  bool fit(const PhMlDatasetView &data, const PhMlTrainConfig &config,
           const MetricCallback &onMetric) override {
    if (!data.features || !data.labels)
      return false;
    for (int i = 1; i <= config.iterations; ++i)
      onMetric({i, 1.0 / i, "loss"}); // decreasing loss
    return true;
  }
  bool save(const std::string &path) override {
    std::ofstream os(path);
    os << "trained-model";
    return static_cast<bool>(os);
  }
};

class MockTrainBackend : public PhMlBackend {
public:
  std::string name() const override { return "mock-train"; }
  bool supportsTraining() const override { return true; }
  std::unique_ptr<PhMlSession> createSession(const PhModelDesc &) override {
    return nullptr;
  }
  std::unique_ptr<PhMlTrainer> createTrainer() override {
    return std::make_unique<MockTrainer>();
  }
};

PhMlServer *ensureMlServer() {
  auto &engine = PhEngine::getInstance();
  if (!engine.findSubsystem<PhMlServer>()) {
    auto server = std::make_unique<PhMlServer>();
    server->initialize();
    engine.registerSubsystem(std::move(server));
  }
  auto *server = engine.findSubsystem<PhMlServer>();
  if (!server->hasBackend("mock-train"))
    server->registerBackend(std::make_shared<MockTrainBackend>());
  return server;
}

template <typename Pred> bool driveUntil(PhTrainNode &node, Pred pred) {
  for (int i = 0; i < 200000; ++i) {
    node.process();
    if (pred())
      return true;
    std::this_thread::yield();
  }
  return false;
}

} // namespace

TEST(PhTrainNode, TrainsAndSavesModel) {
  ensureMlServer();
  const std::string path = std::string(std::tmpnam(nullptr)) + ".model";

  {
    PhTrainNode node;
    node.setBackend("mock-train");
    node.setObjective("regression");
    node.setIterations(5);
    node.setSavePath(path);

    float feats[4] = {0.0f, 1.0f, 2.0f, 3.0f};
    float labs[2] = {0.0f, 1.0f};
    node.getInputs()[1]->setValue(
        PhVariant(PhTensor::fromFloats({2, 2}, feats)));
    node.getInputs()[2]->setValue(PhVariant(PhTensor::fromFloats({2}, labs)));
    node.getInputs()[0]->setValue(PhVariant(std::string("go")));

    std::string modelPath;
    ASSERT_TRUE(driveUntil(node, [&] {
      modelPath = node.getOutputs()[0]->value().toString();
      return !modelPath.empty();
    }));

    EXPECT_EQ(modelPath, path);
    // Final metric was the last reported loss (1.0 / iterations).
    EXPECT_NEAR(node.getOutputs()[1]->value().toDouble(), 1.0 / 5, 1e-9);

    std::ifstream check(path);
    EXPECT_TRUE(check.good()); // model file was written
  }

  std::remove(path.c_str());
  PhEngine::getInstance().finalize();
}

TEST(PhTrainNode, ErrorsWhenBackendMissing) {
  ensureMlServer();

  {
    PhTrainNode node;
    node.setBackend("does-not-exist");
    float feats[2] = {1.0f, 2.0f};
    float labs[1] = {1.0f};
    node.getInputs()[1]->setValue(
        PhVariant(PhTensor::fromFloats({1, 2}, feats)));
    node.getInputs()[2]->setValue(PhVariant(PhTensor::fromFloats({1}, labs)));
    node.getInputs()[0]->setValue(PhVariant(std::string("go")));

    std::string error;
    ASSERT_TRUE(driveUntil(node, [&] {
      error = node.getOutputs()[2]->value().toString();
      return !error.empty();
    }));
    EXPECT_NE(error.find("backend not found"), std::string::npos);
  }

  PhEngine::getInstance().finalize();
}
