#include "cv/PhMonoDepth.hpp"

#include "PhEngine.hpp"
#include "codec/PhCodecs.hpp"
#include "core/PhImage.hpp"
#include "device/depthcamera/PhDepthCamera.hpp"
#include "device/sensor/PhSensorRecording.hpp"
#include "graph/PhGraphPort.hpp"
#include "graph/nodes/cv/PhEstimateDepthNode.hpp"
#include "ml/PhMlBackend.hpp"
#include "ml/PhTensor.hpp"
#include "resource/cv/PhMonoDepthResource.hpp"
#include "resource/ml/PhModelResource.hpp"
#include "PhTestProviders.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <thread>
#include <vector>

#include <gtest/gtest.h>

namespace {

std::filesystem::path env(const char *name) {
  const char *value = std::getenv(name);
  return value ? std::filesystem::path(value) : std::filesystem::path();
}

// A depth model that says how far across its input each place is: the
// value at column x is x + 1, so what comes back shows how the picture was
// sized and scaled back.
class FakeDepthModel final : public PhMlSession {
public:
  bool isValid() const override { return true; }
  std::vector<PhTensorSpec> inputSpecs() const override {
    return {{"pixel_values", {1, 3, -1, -1}, PhTensorDType::Float32}};
  }
  std::vector<PhTensorSpec> outputSpecs() const override {
    return {{"predicted_depth", {1, -1, -1}, PhTensorDType::Float32}};
  }
  PhTensorMap run(const PhTensorMap &inputs) override {
    const auto &picture = inputs.at("pixel_values");
    const int64_t h = picture->dim(2), w = picture->dim(3);
    given = {w, h};
    auto out = PhTensor::zeros({1, h, w});
    for (int64_t y = 0; y < h; ++y)
      for (int64_t x = 0; x < w; ++x)
        out->floatData()[y * w + x] = static_cast<float>(x + 1);
    return {{"predicted_depth", out}};
  }
  std::pair<int64_t, int64_t> given;
};

class FakeDepthBackend final : public PhMlBackend {
public:
  std::string name() const override { return "fakedepth"; }
  std::vector<std::string> supportedExtensions() const override {
    return {".fakedepth"};
  }
  std::unique_ptr<PhMlSession> createSession(const PhModelDesc &) override {
    return std::make_unique<FakeDepthModel>();
  }
};

std::shared_ptr<PhImage> grey(int w, int h) {
  auto picture = std::make_shared<PhImage>(w, h, PhPixelFormat::RGB8);
  std::fill(picture->data(), picture->data() + w * h * 3, 128);
  return picture;
}

float at(const PhImage &image, int x, int y) {
  return reinterpret_cast<const float *>(
      image.data())[static_cast<size_t>(y) * image.width() + x];
}

bool waitFor(const std::function<bool()> &done, double seconds = 8.0) {
  const auto until =
      std::chrono::steady_clock::now() + std::chrono::duration<double>(seconds);
  while (std::chrono::steady_clock::now() < until) {
    if (done())
      return true;
    std::this_thread::sleep_for(std::chrono::milliseconds(3));
  }
  return done();
}

} // namespace

// A free size is fitted as Depth Anything's processor fits it: the side
// scaled least goes to 518, both are multiples of 14.
TEST(PhMonoDepth, APictureIsFittedAsTheModelWasTrained) {
  auto session = std::make_unique<FakeDepthModel>();
  auto *model = session.get();
  PhMonoDepth depth(std::move(session));
  ASSERT_TRUE(depth.isValid()) << depth.problem();
  int w = 0, h = 0;
  depth.inputSizeFor(640, 480, w, h);
  EXPECT_EQ(w, 686);
  EXPECT_EQ(h, 518);
  depth.inputSizeFor(320, 240, w, h);
  EXPECT_EQ(w, 518);
  EXPECT_EQ(h, 392);
  depth.inputSizeFor(1920, 1080, w, h);
  EXPECT_EQ(w, 924);
  EXPECT_EQ(h, 518);

  // The answer comes back at the picture's size, scaled smoothly.
  const auto out = depth.estimate(*grey(640, 480));
  ASSERT_TRUE(out);
  EXPECT_EQ(model->given, std::make_pair(int64_t{686}, int64_t{518}));
  ASSERT_EQ(out->format(), PhPixelFormat::R32F);
  EXPECT_EQ(out->width(), 640);
  EXPECT_EQ(out->height(), 480);
  EXPECT_NEAR(at(*out, 0, 0), 1.0f, 0.1f);
  EXPECT_NEAR(at(*out, 639, 0), 686.0f, 0.1f);
  EXPECT_NEAR(at(*out, 320, 240), 343.5f + 0.5f, 1.5f);
}

TEST(PhMonoDepth, AModelOfAnotherShapeIsSaidNo) {
  class Wrong final : public PhMlSession {
  public:
    bool isValid() const override { return true; }
    std::vector<PhTensorSpec> inputSpecs() const override {
      return {{"x", {1, 10}, PhTensorDType::Float32}};
    }
    std::vector<PhTensorSpec> outputSpecs() const override {
      return {{"y", {1, 2}, PhTensorDType::Float32}};
    }
    PhTensorMap run(const PhTensorMap &) override { return {}; }
  };
  PhMonoDepth depth(std::make_unique<Wrong>());
  EXPECT_FALSE(depth.isValid());
  EXPECT_FALSE(depth.problem().empty());
}

// Inverse depth spread from near to far: the nearest at Near, the farthest
// at Far, and between them linear in inverse depth, in order.
TEST(PhMonoDepth, RelativeDepthIsSpreadFromNearToFar) {
  PhImage relative(100, 1, PhPixelFormat::R32F);
  auto *values = reinterpret_cast<float *>(relative.data());
  // Depths from 1 to 4 m, as inverse depth times an unknown 7.
  for (int x = 0; x < 100; ++x)
    values[x] = 7.0f / (1.0f + 3.0f * x / 99.0f);
  const auto depth = phDepthFromRelative(relative, 1.0f, 4.0f);
  ASSERT_TRUE(depth);
  EXPECT_NEAR(at(*depth, 0, 0), 1.0f, 1e-4f);
  EXPECT_NEAR(at(*depth, 99, 0), 4.0f, 1e-4f);
  for (int x = 1; x < 100; ++x)
    EXPECT_GE(at(*depth, x, 0), at(*depth, x - 1, 0)) << x;
  // Inverse depth an affine function of the value, between the clamps.
  const auto inverse = [&](int x) { return 1.0f / at(*depth, x, 0); };
  const float slope = (inverse(60) - inverse(30)) / (values[60] - values[30]);
  for (int x = 30; x <= 60; ++x)
    EXPECT_NEAR(inverse(x), inverse(30) + slope * (values[x] - values[30]),
                1e-4f)
        << x;
  EXPECT_FALSE(phDepthFromRelative(relative, 2.0f, 1.0f));
}

// Fitted to a measured depth, the scale and shift come out, and where the
// measurement had nothing the depth is filled in.
TEST(PhMonoDepth, RelativeDepthFittedToAMeasuredOne) {
  PhImage relative(40, 30, PhPixelFormat::R32F);
  PhImage measured(40, 30, PhPixelFormat::R32F);
  auto *r = reinterpret_cast<float *>(relative.data());
  auto *z = reinterpret_cast<float *>(measured.data());
  for (int i = 0; i < 40 * 30; ++i) {
    const float truth = 0.5f + 0.01f * i;
    r[i] = 3.0f / truth + 0.5f;
    z[i] = i % 7 ? truth : 0.0f; // holes
  }
  float scale = 0.0f, shift = 0.0f;
  const auto fitted = phDepthFittedTo(relative, measured, scale, shift);
  ASSERT_TRUE(fitted);
  EXPECT_NEAR(scale, 1.0f / 3.0f, 1e-4f);
  EXPECT_NEAR(shift, -0.5f / 3.0f, 1e-4f);
  const auto *f = reinterpret_cast<const float *>(fitted->data());
  for (int i = 0; i < 40 * 30; ++i)
    EXPECT_NEAR(f[i], 0.5f + 0.01f * i, 1e-3f) << i;
}

// A metric model sees through a wider lens than it learnt with as farther:
// scaled by the focal lengths, 90 degrees across against 60 is tan 30 over
// tan 45.
TEST(PhMonoDepth, AWiderLensIsScaledNearer) {
  PhImage depth(4, 3, PhPixelFormat::R32F);
  auto *values = reinterpret_cast<float *>(depth.data());
  std::fill(values, values + 12, 2.0f);
  PhCameraIntrinsics lens;
  lens.width = 640;
  lens.height = 480;
  lens.fx = lens.fy = 320.0f; // 90 degrees across
  lens.cx = 319.5f;
  lens.cy = 239.5f;
  phDepthForLens(depth, lens, 60.0f);
  EXPECT_NEAR(values[5], 2.0f * std::tan(0.5236f), 1e-3f);
  phDepthForLens(depth, lens, 0.0f); // no training lens: as it is
  EXPECT_NEAR(values[5], 2.0f * std::tan(0.5236f), 1e-3f);
}

namespace {

class PhMonoDepthFixture : public ::testing::Test {
protected:
  static bool _ready;
  static void SetUpTestSuite() { _ready = PhEngine::instance().initialize(); }
  static void TearDownTestSuite() {
    if (_ready)
      PhEngine::instance().finalize();
  }
  void SetUp() override {
    if (!_ready)
      GTEST_SKIP() << "engine init failed";
    providers = std::make_unique<PhTestProviders>();
    providers->add(std::make_shared<FakeDepthBackend>());
  }
  void TearDown() override { providers.reset(); }
  std::shared_ptr<PhModelResource> model() {
    auto resource = std::make_shared<PhModelResource>();
    resource->loadSource("ramp.fakedepth");
    return resource;
  }
  std::unique_ptr<PhTestProviders> providers;
};

bool PhMonoDepthFixture::_ready = false;

class FakeCamera final : public PhSensorSourceResource {
public:
  FakeCamera() { setSensors({color}); }
  std::shared_ptr<PhCameraSensor> color =
      std::make_shared<PhCameraSensor>("Color");
};

} // namespace

// A webcam's pictures come out as a depth camera's depth: the picture's
// size, its colour registered, a lens of the field of view asked for.
TEST_F(PhMonoDepthFixture, ACameraBecomesADepthCamera) {
  auto camera = std::make_shared<FakeCamera>();
  PhMonoDepthResource mono;
  mono.setSource(PhRef<PhSensorSourceResource>(camera));
  EXPECT_EQ(mono.sensorOptions(), "Color");
  mono.setNearDepth(1.0f);
  mono.setFarDepth(4.0f);
  mono.enable();
  EXPECT_TRUE(waitFor([&] {
    return mono.status().message.find("model") != std::string::npos;
  })) << mono.status().message;

  mono.setModel(PhRef<PhModelResource>(model()));
  const auto depth = mono.find<PhDepthSensor>("Depth");
  ASSERT_TRUE(depth);
  ASSERT_TRUE(waitFor([&] {
    camera->color->publish(PhCameraFrame{{}, grey(160, 120), {}});
    const auto frame = depth->latest();
    return frame && frame->depth;
  })) << mono.status().message;
  const auto frame = depth->latest();
  EXPECT_EQ(frame->depth->width(), 160);
  EXPECT_EQ(frame->depth->format(), PhPixelFormat::R32F);
  ASSERT_TRUE(frame->color);
  EXPECT_EQ(frame->color->width(), 160);
  ASSERT_TRUE(frame->intrinsics.isValid());
  // 60 degrees up and down: half the height over tan(30).
  EXPECT_NEAR(frame->intrinsics.fy, 60.0f / std::tan(0.5236f), 0.5f);
  // The ramp: the right (larger, nearer) at Near, the left at Far.
  EXPECT_NEAR(at(*frame->depth, 158, 60), 1.0f, 0.05f);
  EXPECT_NEAR(at(*frame->depth, 1, 60), 4.0f, 0.2f);
  mono.disable();
}

TEST_F(PhMonoDepthFixture, TheNodeGivesDepthAndAPicture) {
  PhEstimateDepthNode node;
  node.findInput("image")->setValue(PhVariant(grey(64, 48)));
  ASSERT_TRUE(node.prepareJob());
  node.runJob();
  node.publishResult();
  EXPECT_NE(node.findOutput("error")->value().toString(), "");

  node.setModel(PhRef<PhModelResource>(model()));
  node.setValues(PhMonoDepthValues::Metres);
  ASSERT_TRUE(node.prepareJob());
  node.runJob();
  node.publishResult();
  EXPECT_EQ(node.findOutput("error")->value().toString(), "");
  const auto depth = node.findOutput("depth")->value().getAs<PhImage>();
  const auto shown = node.findOutput("image")->value().getAs<PhImage>();
  ASSERT_TRUE(depth && shown);
  EXPECT_EQ(depth->width(), 64);
  // Metres as the model gave them: the ramp's own values.
  EXPECT_GT(at(*depth, 63, 10), at(*depth, 0, 10));
  EXPECT_EQ(shown->format(), PhPixelFormat::RGBA8);
}

// The real models on a depth camera's recording, held up to its measured
// depth. Set PHANTOM_DEPTH_MODELS (a folder with da2-small.onnx, the relative
// model, and da2-metric-indoor-small.onnx, the metric indoor one -- either)
// and PHANTOM_DEPTH_TAKE (a Sensor Recorder's .mcap with colour registered to
// the depth). The relative model is fitted to each frame's measurement by
// scale and shift; the metric one is scaled for the camera's lens. Said: the
// mean of |estimate - measured| / measured over pixels both have, within 4 m.
TEST(PhMonoDepthModels, TheModelsAgreeWithADepthCamera) {
  const auto models = env("PHANTOM_DEPTH_MODELS");
  const auto take = env("PHANTOM_DEPTH_TAKE");
  if (models.empty() || take.empty())
    GTEST_SKIP() << "PHANTOM_DEPTH_MODELS / PHANTOM_DEPTH_TAKE are not set";
  ASSERT_TRUE(PhEngine::instance().initialize());
  PhSensorRecordingReader reader;
  std::string error;
  ASSERT_TRUE(reader.open(take, error)) << error;
  int depthAt = -1;
  for (size_t i = 0; i < reader.sensors().size(); ++i)
    if (reader.sensors()[i].kind == PhDepthFrame::kKind)
      depthAt = static_cast<int>(i);
  ASSERT_GE(depthAt, 0);
  // Every 60th frame with half its colour or more: two a second at most.
  std::vector<std::shared_ptr<const PhDepthFrame>> frames;
  PhDepthSensor played("Depth");
  int index = 0;
  ASSERT_TRUE(reader.read(
      0, [&](size_t which, int64_t, uint64_t, std::span<const std::byte> data) {
        if (static_cast<int>(which) != depthAt || index++ % 60)
          return true;
        phSensorRecordingCodec(PhDepthFrame::kKind)->play(played, data, 0);
        const auto frame = played.latest();
        if (!frame->color)
          return true;
        const uint8_t *c = frame->color->data();
        size_t lit = 0;
        const size_t area =
            static_cast<size_t>(frame->color->width()) * frame->color->height();
        for (size_t i = 0; i < area; ++i)
          lit += c[i * 3] + c[i * 3 + 1] + c[i * 3 + 2] > 0;
        if (lit > area / 2)
          frames.push_back(frame);
        return true;
      }));
  ASSERT_FALSE(frames.empty());

  int tried = 0;
  for (const char *name : {"da2-small", "da2-metric-indoor-small"}) {
    const auto file = models / (std::string(name) + ".onnx");
    if (!std::filesystem::exists(file))
      continue;
    ++tried;
    PhModelDesc desc;
    desc.path = file.string();
    auto session = phCreateMlSession(desc);
    ASSERT_TRUE(session);
    PhMonoDepth model(std::move(session));
    ASSERT_TRUE(model.isValid()) << model.problem();
    // PHANTOM_DEPTH_SIZE: the side pictures are fitted to (518).
    if (const auto size = env("PHANTOM_DEPTH_SIZE"); !size.empty())
      model.setInputSize(std::stoi(size.string()));
    const bool metric = std::string(name).find("metric") != std::string::npos;
    double sumError = 0.0, ms = 0.0;
    size_t pixels = 0, within = 0;
    // A metric model's measured / estimated, each frame's median: a scale
    // it is off by.
    std::vector<float> ratios;
    for (const auto &frame : frames) {
      const auto began = std::chrono::steady_clock::now();
      const auto raw = model.estimate(*frame->color);
      ms += std::chrono::duration<double, std::milli>(
                std::chrono::steady_clock::now() - began)
                .count();
      ASSERT_TRUE(raw);
      // Measured within 4 m, where the colour is (black is unregistered).
      PhImage measured(raw->width(), raw->height(), PhPixelFormat::R32F);
      auto *m = reinterpret_cast<float *>(measured.data());
      const auto *z = reinterpret_cast<const float *>(frame->depth->data());
      const uint8_t *c = frame->color->data();
      const size_t area = static_cast<size_t>(raw->width()) * raw->height();
      for (size_t i = 0; i < area; ++i)
        m[i] = z[i] > 0.2f && z[i] < 4.0f &&
                       c[i * 3] + c[i * 3 + 1] + c[i * 3 + 2] > 0
                   ? z[i]
                   : 0.0f;
      float scale = 0.0f, shift = 0.0f;
      // The metric model scaled for this lens, as the asset does by
      // default; PHANTOM_DEPTH_TRAINED_FOV another training lens, 0 none.
      if (metric) {
        const auto fov = env("PHANTOM_DEPTH_TRAINED_FOV");
        phDepthForLens(*raw, frame->intrinsics,
                       fov.empty() ? 60.0f : std::stof(fov.string()));
      }
      const auto estimate =
          metric ? raw : phDepthFittedTo(*raw, measured, scale, shift);
      ASSERT_TRUE(estimate);
      const auto *e = reinterpret_cast<const float *>(estimate->data());
      std::vector<float> ratio;
      for (size_t i = 0; i < area; i += 7)
        if (m[i] > 0.0f && e[i] > 0.0f)
          ratio.push_back(m[i] / e[i]);
      if (!ratio.empty()) {
        std::nth_element(ratio.begin(), ratio.begin() + ratio.size() / 2,
                         ratio.end());
        ratios.push_back(ratio[ratio.size() / 2]);
      }
      for (size_t i = 0; i < area; ++i) {
        if (!(m[i] > 0.0f) || !(e[i] > 0.0f))
          continue;
        const double relative = std::abs(e[i] - m[i]) / m[i];
        sumError += relative;
        within += relative < 0.25;
        ++pixels;
      }
    }
    const double absRel = sumError / static_cast<double>(pixels);
    const double delta = static_cast<double>(within) / pixels;
    std::ranges::sort(ratios);
    std::printf("%s: %zu frames, %.0f ms each, mean relative error %.3f, "
                "within 25%%: %.3f, measured / estimated %.2f (%.2f to "
                "%.2f)\n",
                name, frames.size(), ms / frames.size(), absRel, delta,
                ratios[ratios.size() / 2], ratios.front(), ratios.back());
    // A metric model's scale wanders from picture to picture; a relative
    // one fitted to each holds its shape.
    EXPECT_LT(absRel, metric ? 0.5 : 0.3) << name;
  }
  EXPECT_GT(tried, 0) << "no model in " << models;
  PhEngine::instance().finalize();
}

// The real models on a picture, against the same steps in Python with
// onnxruntime (each model's output at the picture's size, raw float32). Set
// PHANTOM_DEPTH_MODELS, PHANTOM_DEPTH_IMAGE and PHANTOM_DEPTH_REFERENCE (the
// folder of <model>.bin).
TEST(PhMonoDepthModels, TheModelsGiveWhatPythonGives) {
  const auto models = env("PHANTOM_DEPTH_MODELS");
  const auto image = env("PHANTOM_DEPTH_IMAGE");
  const auto reference = env("PHANTOM_DEPTH_REFERENCE");
  if (models.empty() || image.empty() || reference.empty())
    GTEST_SKIP() << "PHANTOM_DEPTH_MODELS / _IMAGE / _REFERENCE are not set";
  ASSERT_TRUE(PhEngine::instance().initialize());
  PhImage picture;
  PhReadImage(image.string(), picture);
  ASSERT_TRUE(picture.isValid());
  int tried = 0;
  for (const char *name : {"da2-small", "da2-metric-indoor-small"}) {
    const auto file = models / (std::string(name) + ".onnx");
    if (!std::filesystem::exists(file))
      continue;
    ++tried;
    PhModelDesc desc;
    desc.path = file.string();
    PhMonoDepth model(phCreateMlSession(desc));
    ASSERT_TRUE(model.isValid()) << model.problem();
    const auto raw = model.estimate(picture);
    ASSERT_TRUE(raw);
    const size_t area = static_cast<size_t>(raw->width()) * raw->height();
    std::vector<float> expected(area);
    std::ifstream in(reference / (std::string(name) + ".bin"),
                     std::ios::binary);
    ASSERT_TRUE(in.read(reinterpret_cast<char *>(expected.data()),
                        static_cast<std::streamsize>(area * sizeof(float))))
        << name;
    const auto *got = reinterpret_cast<const float *>(raw->data());
    double sum = 0.0;
    for (size_t i = 0; i < area; ++i)
      sum += std::abs(got[i] - expected[i]) /
             std::max(std::abs(expected[i]), 1e-3f);
    const double mean = sum / static_cast<double>(area);
    std::printf("%s: mean relative difference %.5f\n", name, mean);
    EXPECT_LT(mean, 0.01) << name;
  }
  EXPECT_GT(tried, 0);
  PhEngine::instance().finalize();
}
