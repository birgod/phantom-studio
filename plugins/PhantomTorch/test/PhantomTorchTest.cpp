#include <ml/PhMlBackend.hpp>
#include <ml/PhTensor.hpp>
#include "PhTorchBackend.hpp"

#include <filesystem>
#include <random>
#include <string_view>

#include <gtest/gtest.h>
#include <torch/cuda.h>
#include <torch/script.h>

namespace {

// A TorchScript `y = x * 3`, scripted and saved by libtorch itself, so the
// test needs no shipped .pt and no Python.
std::string writeTimesThreeModel() {
  const auto path = std::filesystem::temp_directory_path() /
                    ("phantom-torch-times-three-" +
                     std::to_string(std::random_device{}()) + ".pt");
  torch::jit::Module module("TimesThree");
  module.define(R"(
def forward(self, x):
    return x * 3
)");
  module.save(path.string());
  return path.string();
}

} // namespace

TEST(PhTorchBackendTest, Metadata) {
  PhTorchBackend backend;
  EXPECT_EQ(backend.name(), "torch");
  const auto exts = backend.supportedExtensions();
  ASSERT_EQ(exts.size(), 2u);
  EXPECT_EQ(exts[0], ".pt");
  EXPECT_TRUE(backend.supportsDevice(PhMlDevice::Cpu));
  // A GPU build runs on it only where there is a GPU it can use.
  const std::string_view device = PH_TEST_TORCH_DEVICE;
  EXPECT_EQ(backend.supportsDevice(PhMlDevice::Cuda),
            device != "cpu" && torch::cuda::is_available())
      << device;
}

TEST(PhTorchBackendTest, MissingModelYieldsNoSession) {
  PhTorchBackend backend;
  PhModelDesc desc;
  desc.path = "/nonexistent/model.pt";
  EXPECT_EQ(backend.createSession(desc), nullptr);
}

// End-to-end inference against a real TorchScript module.
TEST(PhTorchBackendTest, RealModelInference) {
  const std::string path = writeTimesThreeModel();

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
  std::filesystem::remove(path);
}

// A device the build or machine does not have is refused, not run elsewhere.
TEST(PhTorchBackendTest, AnAbsentDeviceIsRefused) {
  if (PhTorchBackend().supportsDevice(PhMlDevice::Cuda))
    GTEST_SKIP() << "this libtorch has a GPU to run on";
  const std::string path = writeTimesThreeModel();
  PhTorchBackend backend;
  PhModelDesc desc;
  desc.path = path;
  desc.device = PhMlDevice::Cuda;
  EXPECT_EQ(backend.createSession(desc), nullptr);
  desc.device = PhMlDevice::Auto;
  EXPECT_NE(backend.createSession(desc), nullptr);
  std::filesystem::remove(path);
}
