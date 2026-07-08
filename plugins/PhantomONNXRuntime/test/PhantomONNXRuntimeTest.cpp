#include "PhOnnxBackend.hpp"
#include <PhMlBackend.hpp>
#include <PhTensor.hpp>
#include <cstdlib>
#include <gtest/gtest.h>

// Real inference is covered manually with a model file (no .onnx asset is
// shipped for the test). Here we cover backend metadata and graceful failure on
// a missing model so a bad path never crashes the graph.

TEST(PhOnnxBackendTest, Metadata) {
  PhOnnxBackend backend;
  EXPECT_EQ(backend.name(), "onnx");
  ASSERT_EQ(backend.supportedExtensions().size(), 1u);
  EXPECT_EQ(backend.supportedExtensions()[0], ".onnx");
  EXPECT_TRUE(backend.supportsDevice(PhMlDevice::Cpu));
  EXPECT_FALSE(backend.supportsDevice(PhMlDevice::Cuda));
}

TEST(PhOnnxBackendTest, MissingModelYieldsNoSession) {
  PhOnnxBackend backend;
  PhModelDesc desc;
  desc.path = "/nonexistent/model.onnx";
  auto session = backend.createSession(desc);
  EXPECT_EQ(session, nullptr);
}

// End-to-end inference against a real model. Set PH_ONNX_TEST_MODEL to a
// y = x * 3 model (input "x" / output "y", shape [1,4]); skipped when unset so
// CI stays green without a shipped asset.
TEST(PhOnnxBackendTest, RealModelInference) {
  const char *path = std::getenv("PH_ONNX_TEST_MODEL");
  if (!path || *path == '\0')
    GTEST_SKIP() << "PH_ONNX_TEST_MODEL not set";

  PhOnnxBackend backend;
  PhModelDesc desc;
  desc.path = path;
  auto session = backend.createSession(desc);
  ASSERT_TRUE(session && session->isValid());

  const auto ins = session->inputSpecs();
  ASSERT_EQ(ins.size(), 1u);
  EXPECT_EQ(ins[0].name, "x");
  EXPECT_EQ(ins[0].dtype, PhTensorDType::Float32);
  ASSERT_EQ(session->outputSpecs().size(), 1u);
  EXPECT_EQ(session->outputSpecs()[0].name, "y");

  float vals[4] = {1, 2, 3, 4};
  PhTensorMap inputs;
  inputs["x"] = PhTensor::fromFloats({1, 4}, vals);
  auto outputs = session->run(inputs);

  ASSERT_TRUE(outputs.contains("y"));
  ASSERT_TRUE(outputs["y"] && outputs["y"]->floatData());
  EXPECT_EQ(outputs["y"]->elementCount(), 4);
  const float *y = outputs["y"]->floatData();
  EXPECT_FLOAT_EQ(y[0], 3.0f);
  EXPECT_FLOAT_EQ(y[1], 6.0f);
  EXPECT_FLOAT_EQ(y[2], 9.0f);
  EXPECT_FLOAT_EQ(y[3], 12.0f);
}
