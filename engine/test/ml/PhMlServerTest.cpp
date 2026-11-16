#include "ml/PhMlServer.hpp"

#include "core/PhTensor.hpp"
#include "ml/PhMlBackend.hpp"

#include <gtest/gtest.h>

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

} // namespace

TEST(PhMlServerTest, BuiltinBackendRegisteredByDefault) {
  PhMlServer server;
  ASSERT_TRUE(server.initialize());
  EXPECT_TRUE(server.hasBackend("builtin"));
  EXPECT_EQ(server.getDefaultBackend()->name(), "builtin");
  server.finalize();
}

TEST(PhMlServerTest, BuiltinSessionPassthrough) {
  PhMlServer server;
  server.initialize();

  PhModelDesc desc;
  desc.backend = "builtin";
  auto session = server.createSession(desc);
  ASSERT_TRUE(session && session->isValid());

  float vals[4] = {1, 2, 3, 4};
  PhTensorMap inputs;
  inputs["x"] = PhTensor::fromFloats({1, 4}, vals);
  auto outputs = session->run(inputs);

  ASSERT_TRUE(outputs.contains("x"));
  ASSERT_TRUE(outputs["x"]);
  EXPECT_FLOAT_EQ(outputs["x"]->floatData()[3], 4.0f);
  server.finalize();
}

TEST(PhMlServerTest, BuiltinSessionAppliesScaleOption) {
  PhMlServer server;
  server.initialize();

  PhModelDesc desc;
  desc.backend = "builtin";
  desc.options["scale"] = "2.0";
  auto session = server.createSession(desc);
  ASSERT_TRUE(session);

  float vals[2] = {3, 5};
  PhTensorMap inputs;
  inputs["a"] = PhTensor::fromFloats({2}, vals);
  auto outputs = session->run(inputs);
  ASSERT_TRUE(outputs["a"]);
  EXPECT_FLOAT_EQ(outputs["a"]->floatData()[0], 6.0f);
  EXPECT_FLOAT_EQ(outputs["a"]->floatData()[1], 10.0f);
  server.finalize();
}

TEST(PhMlServerTest, ResolvesBackendByExtension) {
  PhMlServer server;
  server.initialize();
  server.registerBackend(std::make_shared<FakeOnnxBackend>());

  EXPECT_EQ(server.findBackendForPath("/models/resnet.onnx")->name(),
            "fake-onnx");
  EXPECT_EQ(server.findBackendForPath("/models/resnet.ONNX")->name(),
            "fake-onnx");
  EXPECT_EQ(server.findBackendForPath("/models/tree.txt"), nullptr);
  server.finalize();
}
