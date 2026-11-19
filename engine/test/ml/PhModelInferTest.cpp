#include "PhEngine.hpp"
#include "core/PhTensor.hpp"
#include "ml/PhMlBackend.hpp"
#include "resource/ml/PhModelResource.hpp"
#include "scene/graph/PhGraphPort.hpp"
#include "scene/graph/nodes/ml/PhModelInferNode.hpp"
#include "PhTestProviders.hpp"

#include <memory>
#include <thread>

#include <gtest/gtest.h>

namespace {

// A backend that reports real I/O specs and doubles its input, so the model
// resource + infer node can be exercised end-to-end without a plugin.
class MockSpecSession : public PhMlSession {
public:
  bool isValid() const override { return true; }
  std::vector<PhTensorSpec> inputSpecs() const override {
    return {{"input", {1, 4}, PhTensorDType::Float32}};
  }
  std::vector<PhTensorSpec> outputSpecs() const override {
    return {{"output", {1, 4}, PhTensorDType::Float32}};
  }
  PhTensorMap run(const PhTensorMap &inputs) override {
    PhTensorMap out;
    auto it = inputs.find("input");
    if (it != inputs.end() && it->second) {
      auto y = it->second->clone();
      float *p = y->floatData();
      for (int64_t i = 0; i < y->elementCount(); ++i)
        p[i] *= 2.0f;
      out["output"] = std::move(y);
    }
    return out;
  }
};

class MockSpecBackend : public PhMlBackend {
public:
  std::string name() const override { return "mock-spec"; }
  std::unique_ptr<PhMlSession> createSession(const PhModelDesc &) override {
    return std::make_unique<MockSpecSession>();
  }
};

// The mock backend, in the engine's provider server for the process.
void ensureMlBackend() {
  if (!phMlBackend("mock-spec"))
    PhTestProviders::server().add(std::make_shared<MockSpecBackend>());
}

std::shared_ptr<PhModelResource> loadMockModel() {
  auto res = std::make_shared<PhModelResource>();
  res->setBackend("mock-spec");
  res->loadSource("dummy.model");
  res->enable(); // loads -> onLoad creates the session
  return res;
}

} // namespace

TEST(PhModelResourceTest, LoadsSessionAndSpecs) {
  ensureMlBackend();
  auto res = loadMockModel();
  ASSERT_NE(res->session(), nullptr);
  ASSERT_EQ(res->inputSpecs().size(), 1u);
  EXPECT_EQ(res->inputSpecs()[0].name, "input");
  ASSERT_EQ(res->outputSpecs().size(), 1u);
  EXPECT_EQ(res->outputSpecs()[0].name, "output");
  res->disable();
}

// Another device remakes the session; one a run took before stays usable --
// a run under way is not left with a session freed under it.
TEST(PhModelResourceTest, ASessionTakenStaysUsableWhenTheModelIsRemade) {
  ensureMlBackend();
  auto res = loadMockModel();
  const std::shared_ptr<PhMlSession> held = res->session();
  ASSERT_NE(held, nullptr);
  res->setDevice(PhMlDevice::Cpu);
  ASSERT_NE(res->session(), nullptr);
  EXPECT_NE(res->session(), held);
  EXPECT_EQ(held->inputSpecs().size(), 1u);
  res->disable();
}

TEST(PhModelResourceTest, FormatsSpecInfoForPropertyPanel) {
  ensureMlBackend();
  auto res = loadMockModel();
  // Human-readable summaries shown as read-only properties.
  EXPECT_EQ(res->inputInfo(), "input [1,4] float32");
  EXPECT_EQ(res->outputInfo(), "output [1,4] float32");
  res->disable();

  // Empty before a model is loaded.
  PhModelResource empty;
  EXPECT_TRUE(empty.inputInfo().empty());
  EXPECT_TRUE(empty.outputInfo().empty());
}

TEST(PhModelResourceTest, MissingBackendNoSession) {
  ensureMlBackend();
  auto res = std::make_shared<PhModelResource>();
  res->setBackend("does-not-exist");
  res->loadSource("x.model");
  res->enable();
  EXPECT_EQ(res->session(), nullptr);
  res->disable();
}

TEST(PhModelInferNodeTest, BuildsPortsAndInfers) {
  ensureMlBackend();
  auto res = loadMockModel();

  PhModelInferNode node;
  node.setModel(res);

  // First tick builds tensor ports from the model specs.
  node.process();
  PhGraphPort *in = node.findInput("input");
  PhGraphPort *out = node.findOutput("output");
  ASSERT_NE(in, nullptr);
  ASSERT_NE(out, nullptr);
  EXPECT_EQ(in->dataType(), "tensor");

  // Feed an input tensor and drive the async node until it publishes.
  float vals[4] = {1, 2, 3, 4};
  in->setValue(PhVariant(PhTensor::fromFloats({1, 4}, vals)));

  std::shared_ptr<PhTensor> y;
  for (int i = 0; i < 200000 && !y; ++i) {
    node.process();
    y = out->value().getAs<PhTensor>();
    std::this_thread::yield();
  }

  ASSERT_TRUE(y && y->floatData());
  EXPECT_EQ(y->elementCount(), 4);
  EXPECT_FLOAT_EQ(y->floatData()[0], 2.0f);
  EXPECT_FLOAT_EQ(y->floatData()[3], 8.0f);

  res->disable();
}
