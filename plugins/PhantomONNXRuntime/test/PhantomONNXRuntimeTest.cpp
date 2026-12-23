#include <ml/PhMlBackend.hpp>
#include <ml/PhTensor.hpp>
#include "PhOnnxBackend.hpp"

#include <filesystem>
#include <fstream>
#include <random>
#include <string_view>

#include <gtest/gtest.h>

namespace {

// y = x * 3 (input "x", output "y", float [1,4], opset 13), as the onnx
// package serialises it -- so the test needs no shipped .onnx and no Python.
const unsigned char kTimesThree[] = {
    0x08, 0x07, 0x12, 0x00, 0x3a, 0x5c, 0x0a, 0x12, 0x0a, 0x01, 0x78, 0x0a,
    0x05, 0x74, 0x68, 0x72, 0x65, 0x65, 0x12, 0x01, 0x79, 0x22, 0x03, 0x4d,
    0x75, 0x6c, 0x12, 0x0b, 0x74, 0x69, 0x6d, 0x65, 0x73, 0x5f, 0x74, 0x68,
    0x72, 0x65, 0x65, 0x2a, 0x0f, 0x10, 0x01, 0x22, 0x04, 0x00, 0x00, 0x40,
    0x40, 0x42, 0x05, 0x74, 0x68, 0x72, 0x65, 0x65, 0x5a, 0x13, 0x0a, 0x01,
    0x78, 0x12, 0x0e, 0x0a, 0x0c, 0x08, 0x01, 0x12, 0x08, 0x0a, 0x02, 0x08,
    0x01, 0x0a, 0x02, 0x08, 0x04, 0x62, 0x13, 0x0a, 0x01, 0x79, 0x12, 0x0e,
    0x0a, 0x0c, 0x08, 0x01, 0x12, 0x08, 0x0a, 0x02, 0x08, 0x01, 0x0a, 0x02,
    0x08, 0x04, 0x42, 0x04, 0x0a, 0x00, 0x10, 0x0d,
};

std::string writeTimesThreeModel() {
  const auto path = std::filesystem::temp_directory_path() /
                    ("phantom-onnx-times-three-" +
                     std::to_string(std::random_device{}()) + ".onnx");
  std::ofstream(path, std::ios::binary)
      .write(reinterpret_cast<const char *>(kTimesThree), sizeof(kTimesThree));
  return path.string();
}

} // namespace

TEST(PhOnnxBackendTest, Metadata) {
  PhOnnxBackend backend;
  EXPECT_EQ(backend.name(), "onnx");
  ASSERT_EQ(backend.supportedExtensions().size(), 1u);
  EXPECT_EQ(backend.supportedExtensions()[0], ".onnx");
  EXPECT_TRUE(backend.supportsDevice(PhMlDevice::Cpu));
  // A GPU build has the CUDA provider built in, whether or not CUDA is there.
  const std::string_view device = PH_TEST_ONNXRUNTIME_DEVICE;
  EXPECT_EQ(backend.supportsDevice(PhMlDevice::Cuda),
            device.starts_with("cuda"))
      << device;
}

TEST(PhOnnxBackendTest, MissingModelYieldsNoSession) {
  PhOnnxBackend backend;
  PhModelDesc desc;
  desc.path = "/nonexistent/model.onnx";
  auto session = backend.createSession(desc);
  EXPECT_EQ(session, nullptr);
}

// End-to-end inference against a real model.
TEST(PhOnnxBackendTest, RealModelInference) {
  const std::string path = writeTimesThreeModel();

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
  std::filesystem::remove(path);
}

// A device the build does not have is refused, not run elsewhere; Auto runs.
TEST(PhOnnxBackendTest, AnAbsentDeviceIsRefused) {
  if (PhOnnxBackend().supportsDevice(PhMlDevice::Cuda))
    GTEST_SKIP() << "this ONNX Runtime has the CUDA provider";
  const std::string path = writeTimesThreeModel();
  PhOnnxBackend backend;
  PhModelDesc desc;
  desc.path = path;
  desc.device = PhMlDevice::Cuda;
  EXPECT_EQ(backend.createSession(desc), nullptr);
  desc.device = PhMlDevice::Auto;
  EXPECT_NE(backend.createSession(desc), nullptr);
  std::filesystem::remove(path);
}
