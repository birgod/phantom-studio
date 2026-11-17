#include "ml/PhMlBackend.hpp"

#include "core/PhTensor.hpp"
#include "PhTestProviders.hpp"

#include <gtest/gtest.h>

// The ML backends the engine has: its own passthrough, and those added; which
// one a model runs on.
namespace {

// A backend that claims .onnx to exercise extension resolution.
class FakeOnnxBackend : public PhMlBackend {
public:
  std::string name() const override { return "fake-onnx"; }
  std::vector<std::string> supportedExtensions() const override {
    return {".onnx"};
  }
  std::unique_ptr<PhMlSession> createSession(const PhModelDesc &) override {
    return nullptr; // resolution is what we test here
  }
};

// The engine's own, as the engine adds it before any plugin's.
struct WithBuiltin {
  PhTestProviders providers;
  WithBuiltin() { providers.add(phCreateBuiltinMlBackend()); }
};

} // namespace

TEST(PhMlBackends, TheBuiltinIsTheDefaultWhenAlone) {
  WithBuiltin f;
  EXPECT_NE(phMlBackend("builtin"), nullptr);
  ASSERT_NE(phDefaultMlBackend(), nullptr);
  EXPECT_EQ(phDefaultMlBackend()->name(), "builtin");
}

TEST(PhMlBackends, BuiltinSessionPassthrough) {
  WithBuiltin f;
  PhModelDesc desc;
  desc.backend = "builtin";
  auto session = phCreateMlSession(desc);
  ASSERT_TRUE(session && session->isValid());

  float vals[4] = {1, 2, 3, 4};
  PhTensorMap inputs;
  inputs["x"] = PhTensor::fromFloats({1, 4}, vals);
  auto outputs = session->run(inputs);

  ASSERT_TRUE(outputs.contains("x"));
  ASSERT_TRUE(outputs["x"]);
  EXPECT_FLOAT_EQ(outputs["x"]->floatData()[3], 4.0f);
}

TEST(PhMlBackends, BuiltinSessionAppliesScaleOption) {
  WithBuiltin f;
  PhModelDesc desc;
  desc.backend = "builtin";
  desc.options["scale"] = "2.0";
  auto session = phCreateMlSession(desc);
  ASSERT_TRUE(session);

  float vals[2] = {3, 5};
  PhTensorMap inputs;
  inputs["a"] = PhTensor::fromFloats({2}, vals);
  auto outputs = session->run(inputs);
  ASSERT_TRUE(outputs["a"]);
  EXPECT_FLOAT_EQ(outputs["a"]->floatData()[0], 6.0f);
  EXPECT_FLOAT_EQ(outputs["a"]->floatData()[1], 10.0f);
}

TEST(PhMlBackends, ResolvesBackendByExtension) {
  WithBuiltin f;
  f.providers.add(std::make_shared<FakeOnnxBackend>());

  EXPECT_EQ(phMlBackendForPath("/models/resnet.onnx")->name(), "fake-onnx");
  EXPECT_EQ(phMlBackendForPath("/models/resnet.ONNX")->name(), "fake-onnx");
  EXPECT_EQ(phMlBackendForPath("/models/tree.txt"), nullptr);
}

// A named backend that is not there is not quietly swapped for the default.
TEST(PhMlBackends, ANamedBackendThatIsNotThereMakesNoSession) {
  WithBuiltin f;
  PhModelDesc desc;
  desc.backend = "nowhere";
  EXPECT_EQ(phCreateMlSession(desc), nullptr);
}
