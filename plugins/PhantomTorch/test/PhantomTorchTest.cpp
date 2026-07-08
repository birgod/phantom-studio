#include "PhTorchBackend.hpp"
#include <PhMlBackend.hpp>
#include <PhTensor.hpp>
#include <cstdlib>
#include <gtest/gtest.h>

// Real inference is covered manually with a TorchScript file (no .pt asset is
// shipped). Here we cover backend metadata and graceful failure on a missing
// model so a bad path never crashes the graph.

TEST(PhTorchBackendTest, Metadata) {
  PhTorchBackend backend;
  EXPECT_EQ(backend.name(), "torch");
  const auto exts = backend.supportedExtensions();
  ASSERT_EQ(exts.size(), 2u);
  EXPECT_EQ(exts[0], ".pt");
  EXPECT_TRUE(backend.supportsDevice(PhMlDevice::Cpu));
  EXPECT_FALSE(backend.supportsDevice(PhMlDevice::Cuda));
}

TEST(PhTorchBackendTest, MissingModelYieldsNoSession) {
  PhTorchBackend backend;
  PhModelDesc desc;
  desc.path = "/nonexistent/model.pt";
  EXPECT_EQ(backend.createSession(desc), nullptr);
}

// End-to-end inference against a real TorchScript module. Set
// PH_TORCH_TEST_MODEL to a scripted `y = x * 3` model (single tensor in/out,
// shape [1,4]); skipped when unset so CI stays green without a shipped asset.
TEST(PhTorchBackendTest, RealModelInference) {
  const char *path = std::getenv("PH_TORCH_TEST_MODEL");
  if (!path || *path == '\0')
    GTEST_SKIP() << "PH_TORCH_TEST_MODEL not set";

  PhTorchBackend backend;
  PhModelDesc desc;
  desc.path = path;
  auto session = backend.createSession(desc);
  ASSERT_TRUE(session && session->isValid());

  float vals[4] = {1, 2, 3, 4};
  PhTensorMap inputs;
  // The scripted forward's argument name (commonly "x") drives the key.
  const auto specs = session->inputSpecs();
  const std::string key = specs.empty() ? "input" : specs[0].name;
  inputs[key] = PhTensor::fromFloats({1, 4}, vals);
  auto outputs = session->run(inputs);

  ASSERT_TRUE(outputs.contains("output0"));
  ASSERT_TRUE(outputs["output0"] && outputs["output0"]->floatData());
  const float *y = outputs["output0"]->floatData();
  EXPECT_FLOAT_EQ(y[0], 3.0f);
  EXPECT_FLOAT_EQ(y[3], 12.0f);
}
