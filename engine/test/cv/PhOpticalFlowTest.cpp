#include "cv/PhOpticalFlow.hpp"

#include "PhEngine.hpp"
#include "core/PhImage.hpp"
#include "core/PhProviderServer.hpp"
#include "core/PhTensor.hpp"
#include "cv/PhFlowModel.hpp"
#include "cv/PhOpticalFlowProvider.hpp"
#include "device/sensor/PhSensors.hpp"
#include "ml/PhMlBackend.hpp"
#include "resource/cv/PhOpticalFlowResource.hpp"
#include "resource/ml/PhModelResource.hpp"
#include "scene/graph/PhGraphPort.hpp"
#include "scene/graph/nodes/cv/PhOpticalFlowNode.hpp"
#include "serialization/PhReflectionArchive.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <functional>
#include <thread>

#include <gtest/gtest.h>

namespace {

// A picture with something to see everywhere, its content moved (dx, dy).
std::shared_ptr<PhImage> textured(int width, int height, float dx = 0.0f,
                                  float dy = 0.0f) {
  auto image = std::make_shared<PhImage>(width, height, PhPixelFormat::RGB8);
  for (int y = 0; y < height; ++y)
    for (int x = 0; x < width; ++x) {
      const float u = x - dx, v = y - dy;
      const float value = 128.0f + 55.0f * std::sin(u * 0.31f + v * 0.17f) +
                          40.0f * std::cos(u * 0.13f - v * 0.29f);
      uint8_t *p = image->data() + (static_cast<size_t>(y) * width + x) * 3;
      p[0] = p[1] = p[2] =
          static_cast<uint8_t>(std::clamp(value, 0.0f, 255.0f));
    }
  return image;
}

// A flow picture moving everything (dx, dy).
std::shared_ptr<PhImage> uniform(int width, int height, float dx, float dy) {
  auto flow = std::make_shared<PhImage>(width, height, PhPixelFormat::RG32F);
  float *v = reinterpret_cast<float *>(flow->data());
  for (int i = 0; i < width * height; ++i) {
    v[i * 2] = dx;
    v[i * 2 + 1] = dy;
  }
  return flow;
}

void setFlow(PhImage &flow, int x, int y, float dx, float dy) {
  float *v = reinterpret_cast<float *>(flow.data()) +
             (static_cast<size_t>(y) * flow.width() + x) * 2;
  v[0] = dx;
  v[1] = dy;
}

const uint8_t *pixel(const PhImage &image, int x, int y) {
  return image.data() +
         (static_cast<size_t>(y) * image.width() + x) * image.bytesPerPixel();
}

// The shift between two pictures, the best whole pixels within 6: what a way
// of finding flow answers for a picture that moved all of a piece.
PhVector2f wholeShift(const PhImage &a, const PhImage &b) {
  float best = 1e30f;
  PhVector2f shift = PhVector2f::Zero();
  for (int dy = -6; dy <= 6; ++dy)
    for (int dx = -6; dx <= 6; ++dx) {
      double sum = 0.0;
      int n = 0;
      for (int y = 8; y < a.height() - 8; y += 2)
        for (int x = 8; x < a.width() - 8; x += 2) {
          sum += std::abs(int(pixel(a, x, y)[0]) -
                          int(pixel(b, x + dx, y + dy)[0]));
          ++n;
        }
      const float mean = static_cast<float>(sum / n);
      if (mean < best) {
        best = mean;
        shift = PhVector2f(static_cast<float>(dx), static_cast<float>(dy));
      }
    }
  return shift;
}

struct FakeRecord {
  std::atomic<int> continued{0};
  std::atomic<int> runs{0};
};

class FakeShiftStep final : public PhDenseFlowStep {
  std::shared_ptr<FakeRecord> _record;

public:
  explicit FakeShiftStep(std::shared_ptr<FakeRecord> record)
      : _record(std::move(record)) {}
  bool run(const PhImage &previous, const PhImage &next, bool continues,
           PhImage &flow, std::string &error) override {
    if (previous.format() != PhPixelFormat::RGB8) {
      error = "not RGB8";
      return false;
    }
    ++_record->runs;
    if (continues)
      ++_record->continued;
    const PhVector2f s = wholeShift(previous, next);
    flow = std::move(*uniform(next.width(), next.height(), s.x(), s.y()));
    return true;
  }
};

// Each point moved the whole shift; a point left of `blindX` is lost, and
// followed back, lands `backError` pixels from where it started.
class FakePointsStep final : public PhPointFlowStep {
public:
  float blindX = -1.0f;
  float backError = 0.0f;
  bool forward = true;
  bool run(const PhImage &previous, const PhImage &next,
           const std::vector<PhVector2f> &points,
           std::vector<PhVector2f> &moved, std::vector<uint8_t> &found,
           std::string &) override {
    const PhVector2f s = wholeShift(previous, next);
    moved.clear();
    found.clear();
    for (const PhVector2f &p : points) {
      PhVector2f to = p + s;
      if (!forward && p.y() > 30.0f)
        to.x() += backError;
      moved.push_back(to);
      found.push_back(p.x() >= blindX ? 1 : 0);
    }
    forward = !forward;
    return true;
  }
};

class FakeProvider final : public PhOpticalFlowProvider {
public:
  std::shared_ptr<FakeRecord> record = std::make_shared<FakeRecord>();
  float backError = 0.0f;
  std::string name() const override { return "fake"; }
  std::vector<PhFlowMethod> methods() const override {
    PhFlowMethod shift;
    shift.name = "Fake Shift";
    PhFlowMethod points;
    points.name = "Fake Points";
    points.kind = PhFlowKind::Points;
    PhFlowMethod model;
    model.name = "Fake Model";
    model.needsModel = true;
    model.modelType = "ModelResource";
    return {shift, points, model};
  }
  std::unique_ptr<PhDenseFlowStep> createDense(const std::string &method,
                                               const std::string &,
                                               const PhFlowStepOptions &,
                                               std::string &error) override {
    if (method != "Fake Shift" && method != "Fake Model") {
      error = "not dense";
      return nullptr;
    }
    return std::make_unique<FakeShiftStep>(record);
  }
  std::unique_ptr<PhPointFlowStep> createPoints(const std::string &,
                                                const std::string &,
                                                const PhFlowStepOptions &,
                                                std::string &) override {
    auto step = std::make_unique<FakePointsStep>();
    step->backError = backError;
    return step;
  }
};

class FakeCamera final : public PhSensorSourceResource {
public:
  FakeCamera() { setSensors({color}); }
  std::shared_ptr<PhCameraSensor> color =
      std::make_shared<PhCameraSensor>("Color");
  void show(std::shared_ptr<PhImage> image) {
    PhCameraFrame frame;
    frame.image = std::move(image);
    color->publish(std::move(frame));
  }
};

bool waitFor(const std::function<bool()> &condition, double seconds = 6.0) {
  const auto start = std::chrono::steady_clock::now();
  while (std::chrono::duration<double>(std::chrono::steady_clock::now() - start)
             .count() < seconds) {
    if (condition())
      return true;
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  }
  return condition();
}

PhTensorSpec spec(const std::string &name, std::vector<int64_t> shape,
                  PhTensorDType dtype = PhTensorDType::Float32) {
  return {name, std::move(shape), dtype};
}

} // namespace

// ── What is done with a flow ──────────────────────────────────────────────

TEST(PhOpticalFlow, AStillPictureIsWhiteAndTheHueIsTheDirection) {
  auto flow = uniform(4, 1, 0.0f, 0.0f);
  setFlow(*flow, 1, 0, 2.0f, 0.0f);  // right
  setFlow(*flow, 2, 0, -2.0f, 0.0f); // left
  setFlow(*flow, 3, 0, 0.0f, -2.0f); // up
  auto colour = phColorizeFlow(*flow, 2.0f);
  ASSERT_TRUE(colour);
  EXPECT_EQ(colour->format(), PhPixelFormat::RGB8);
  for (int c = 0; c < 3; ++c)
    EXPECT_EQ(pixel(*colour, 0, 0)[c], 255) << c;
  // Right is red, left cyan, up purple (the Middlebury wheel).
  EXPECT_EQ(pixel(*colour, 1, 0)[0], 255);
  EXPECT_LT(pixel(*colour, 1, 0)[1], 20);
  EXPECT_LT(pixel(*colour, 2, 0)[0], 20);
  EXPECT_GT(pixel(*colour, 2, 0)[1], 200);
  EXPECT_GT(pixel(*colour, 2, 0)[2], 200);
  EXPECT_GT(pixel(*colour, 3, 0)[2], 200);
  EXPECT_LT(pixel(*colour, 3, 0)[1], 60);
  // Half the motion is half the colour.
  auto half = phColorizeFlow(*uniform(1, 1, 1.0f, 0.0f), 2.0f);
  EXPECT_NEAR(pixel(*half, 0, 0)[1], 128, 2);
}

TEST(PhOpticalFlow, DarkColoursAreBlackWhereNothingMoves) {
  // As OpenCV's tutorial draws it: hue the angle, brightness the speed.
  auto flow = uniform(5, 1, 0.0f, 0.0f);
  setFlow(*flow, 1, 0, 2.0f, 0.0f);  // right: red
  setFlow(*flow, 2, 0, 0.0f, 2.0f);  // down (90 degrees): yellow-green
  setFlow(*flow, 3, 0, -2.0f, 0.0f); // left: cyan
  setFlow(*flow, 4, 0, 1.0f, 0.0f);  // right, half as fast: half as bright
  auto colour = phColorizeFlow(*flow, 2.0f, PhFlowColours::Dark);
  ASSERT_TRUE(colour);
  const auto rgb = [&](int x) {
    const uint8_t *p = pixel(*colour, x, 0);
    return std::array<int, 3>{p[0], p[1], p[2]};
  };
  EXPECT_EQ(rgb(0), (std::array<int, 3>{0, 0, 0}));
  EXPECT_EQ(rgb(1), (std::array<int, 3>{255, 0, 0}));
  EXPECT_EQ(rgb(2), (std::array<int, 3>{128, 255, 0}));
  EXPECT_EQ(rgb(3), (std::array<int, 3>{0, 255, 255}));
  EXPECT_EQ(rgb(4), (std::array<int, 3>{128, 0, 0}));
}

TEST(PhOpticalFlow, AFlowResizedSaysTheMotionAtItsNewSize) {
  auto flow = uniform(40, 30, 2.0f, -1.0f);
  auto big = phResizeFlow(*flow, 80, 90);
  ASSERT_TRUE(big);
  EXPECT_EQ(big->format(), PhPixelFormat::RG32F);
  const PhVector2f m = phFlowAt(*big, 40.0f, 45.0f);
  EXPECT_FLOAT_EQ(m.x(), 4.0f);
  EXPECT_FLOAT_EQ(m.y(), -3.0f);
  // Between pixels, between their motions.
  auto ramp = uniform(2, 1, 0.0f, 0.0f);
  setFlow(*ramp, 1, 0, 4.0f, 0.0f);
  EXPECT_FLOAT_EQ(phFlowAt(*ramp, 0.25f, 0.0f).x(), 1.0f);
  EXPECT_FLOAT_EQ(phLargestMotion(*ramp), 4.0f);
}

TEST(PhOpticalFlow, AMeasureSaysWhatMovesWhereAndHowMuch) {
  // 100 wide; the right half moves 2 pixels down, the left is still.
  auto flow = uniform(100, 50, 0.0f, 0.0f);
  for (int y = 0; y < 50; ++y)
    for (int x = 50; x < 100; ++x)
      setFlow(*flow, x, y, 0.0f, 2.0f);
  const PhFlowMeasure all = phMeasureFlow(*flow, {}, 0.005f);
  EXPECT_NEAR(all.activity, 0.5f, 1e-6f);
  EXPECT_NEAR(all.motion.y(), 0.02f, 1e-6f); // of what moves, in widths
  EXPECT_NEAR(all.speed, 0.01f, 1e-6f);      // of everything
  EXPECT_NEAR(all.direction, 90.0f, 1e-4f);  // down
  const PhFlowMeasure left =
      phMeasureFlow(*flow, {0.0f, 0.0f, 0.5f, 1.0f}, 0.005f);
  EXPECT_EQ(left.activity, 0.0f);
  EXPECT_EQ(left.motion, PhVector2f::Zero());
  // Under the threshold is the camera's noise.
  EXPECT_EQ(phMeasureFlow(*flow, {}, 0.05f).activity, 0.0f);
  const auto cells = phMeasureFlowGrid(*flow, 2, 1, 0.005f);
  ASSERT_EQ(cells.size(), 2u);
  EXPECT_EQ(cells[0].activity, 0.0f);
  EXPECT_FLOAT_EQ(cells[1].activity, 1.0f);
}

TEST(PhOpticalFlow, APictureIsShrunkByAveraging) {
  // Alternate columns black and white: shrunk by two, every pixel is grey.
  auto picture = std::make_shared<PhImage>(8, 4, PhPixelFormat::RGBA8);
  for (int y = 0; y < 4; ++y)
    for (int x = 0; x < 8; ++x) {
      uint8_t *p = picture->data() + (y * 8 + x) * 4;
      p[0] = p[1] = p[2] = x % 2 ? 255 : 0;
      p[3] = 255;
    }
  auto small = phFlowPicture(picture, 2);
  ASSERT_TRUE(small);
  EXPECT_EQ(small->format(), PhPixelFormat::RGB8);
  EXPECT_EQ(small->width(), 4);
  EXPECT_EQ(small->height(), 2);
  EXPECT_NEAR(pixel(*small, 1, 1)[0], 128, 1);
  // Not shrunk past its own size.
  EXPECT_EQ(phFlowPicture(picture, 0)->width(), 8);
}

TEST(PhOpticalFlow, ASequenceGivesAFlowFromTheSecondPicture) {
  auto record = std::make_shared<FakeRecord>();
  PhFlowSequence sequence(std::make_unique<FakeShiftStep>(record));
  std::shared_ptr<PhImage> flow;
  std::string error;
  EXPECT_FALSE(sequence.push(textured(64, 48), 0, flow, error));
  EXPECT_EQ(error, "");
  ASSERT_TRUE(sequence.push(textured(64, 48, 3.0f, -2.0f), 0, flow, error))
      << error;
  ASSERT_TRUE(flow);
  EXPECT_EQ(phFlowAt(*flow, 30.0f, 20.0f), PhVector2f(3.0f, -2.0f));
  EXPECT_EQ(record->continued.load(), 0);
  ASSERT_TRUE(sequence.push(textured(64, 48, 4.0f, -2.0f), 0, flow, error));
  EXPECT_EQ(record->continued.load(), 1); // it went on from the pair before
  // Another size is the first again.
  EXPECT_FALSE(sequence.push(textured(32, 24), 0, flow, error));
  EXPECT_EQ(error, "");
  // At a resolution, the flow is that size's.
  sequence.reset();
  EXPECT_FALSE(sequence.push(textured(128, 96), 48, flow, error));
  ASSERT_TRUE(sequence.push(textured(128, 96, 8.0f, 0.0f), 48, flow, error));
  EXPECT_EQ(flow->width(), 64);
  EXPECT_EQ(phFlowAt(*flow, 30.0f, 20.0f).x(), 4.0f);
}

TEST(PhOpticalFlow, PointsAreFollowedAndTheUnsureOnesLost) {
  auto step = std::make_unique<FakePointsStep>();
  step->blindX = 10.0f;
  step->backError = 3.0f;
  PhPointTracker tracker(std::move(step));
  tracker.seed({{20.0f, 10.0f}, {5.0f, 10.0f}, {20.0f, 40.0f}, {-4.0f, 4.0f}});
  std::string error;
  ASSERT_TRUE(tracker.track(textured(64, 48), error));
  ASSERT_EQ(tracker.points().size(), 4u);
  EXPECT_TRUE(tracker.points()[0].found);
  EXPECT_FALSE(tracker.points()[3].found); // outside the picture
  ASSERT_TRUE(tracker.track(textured(64, 48, 2.0f, 1.0f), error)) << error;
  const auto &points = tracker.points();
  EXPECT_TRUE(points[0].found);
  EXPECT_EQ(points[0].position, PhVector2f(22.0f, 11.0f));
  EXPECT_EQ(points[0].error, 0.0f);
  EXPECT_FALSE(points[1].found); // the way lost it
  EXPECT_EQ(points[1].position, PhVector2f(5.0f, 10.0f));
  // Followed back it lands 3 pixels off: something went in front of it.
  EXPECT_FALSE(points[2].found);
  EXPECT_FLOAT_EQ(points[2].error, 3.0f);
  EXPECT_EQ(tracker.foundCount(), 1);
}

TEST(PhOpticalFlow, ADenseWayFollowsPointsThroughItsFlow) {
  auto record = std::make_shared<FakeRecord>();
  PhPointTracker tracker(
      phPointsThroughFlow(std::make_unique<FakeShiftStep>(record)));
  tracker.setMaxError(0.0f);
  tracker.seed({{30.0f, 20.0f}, {62.5f, 20.0f}});
  std::string error;
  ASSERT_TRUE(tracker.track(textured(64, 48), error));
  ASSERT_TRUE(tracker.track(textured(64, 48, -3.0f, 2.0f), error)) << error;
  EXPECT_EQ(tracker.points()[0].position, PhVector2f(27.0f, 22.0f));
  EXPECT_TRUE(tracker.points()[0].found);
  ASSERT_TRUE(tracker.track(textured(64, 48, 0.0f, 2.0f), error)) << error;
  EXPECT_EQ(tracker.points()[0].position, PhVector2f(30.0f, 22.0f));
  EXPECT_EQ(record->continued.load(), 1);
}

// ── A network's flow ──────────────────────────────────────────────────────

TEST(PhFlowModel, AFlowModelIsToldByWhatItTakesAndGives) {
  const PhFlowModel raft = phFlowModelOf(
      {spec("image1", {1, 3, -1, -1}), spec("image2", {1, 3, -1, -1})},
      {spec("flow_low", {1, 2, -1, -1}), spec("flow_up", {1, 2, -1, -1})});
  ASSERT_TRUE(raft.valid()) << raft.error;
  EXPECT_EQ(raft.first, "image1");
  EXPECT_EQ(raft.second, "image2");
  EXPECT_EQ(raft.flow, "flow_up"); // the last: the finest
  EXPECT_EQ(raft.width, 0);
  const PhFlowModel fixed =
      phFlowModelOf({spec("a", {1, 480, 640, 3}), spec("b", {1, 480, 640, 3})},
                    {spec("flow", {1, 480, 640, 2})});
  ASSERT_TRUE(fixed.valid()) << fixed.error;
  EXPECT_TRUE(fixed.nhwc);
  EXPECT_TRUE(fixed.flowNhwc);
  EXPECT_EQ(fixed.width, 640);
  EXPECT_EQ(fixed.describe(), "a 640x480 flow model");
  // One picture of six channels, a model that does not give a flow, half
  // precision: each says so.
  EXPECT_FALSE(phFlowModelOf({spec("pair", {1, 6, -1, -1})},
                             {spec("flow", {1, 2, -1, -1})})
                   .valid());
  EXPECT_FALSE(
      phFlowModelOf({spec("a", {1, 3, -1, -1}), spec("b", {1, 3, -1, -1})},
                    {spec("depth", {1, 1, -1, -1})})
          .valid());
  EXPECT_NE(phFlowModelOf({spec("a", {1, 3, -1, -1}, PhTensorDType::Float16),
                           spec("b", {1, 3, -1, -1}, PhTensorDType::Float16)},
                          {spec("flow", {1, 2, -1, -1})})
                .error.find("fp32"),
            std::string::npos);
}

namespace {

// A 64x48 network: whatever it is given it says moved 4 of its pixels right
// and 2 up; it remembers the values it was given.
class FakeFlowSession final : public PhMlSession {
public:
  float largestValue = 0.0f;
  bool isValid() const override { return true; }
  std::vector<PhTensorSpec> inputSpecs() const override {
    return {spec("first", {1, 3, 48, 64}), spec("second", {1, 3, 48, 64})};
  }
  std::vector<PhTensorSpec> outputSpecs() const override {
    return {spec("flow", {1, 2, 48, 64})};
  }
  PhTensorMap run(const PhTensorMap &inputs) override {
    const auto &a = inputs.at("first");
    largestValue =
        *std::max_element(a->floatData(), a->floatData() + a->elementCount());
    auto flow = PhTensor::zeros({1, 2, 48, 64});
    for (int i = 0; i < 48 * 64; ++i) {
      flow->floatData()[i] = 4.0f;
      flow->floatData()[48 * 64 + i] = -2.0f;
    }
    return {{"flow", flow}};
  }
};

} // namespace

TEST(PhFlowModel, AFixedSizeModelsFlowIsBroughtToThePictures) {
  auto session = std::make_unique<FakeFlowSession>();
  FakeFlowSession *seen = session.get();
  std::string error;
  auto step =
      phCreateModelFlowStep(std::move(session), PhFlowModelValues::Auto, error);
  ASSERT_TRUE(step) << error;
  PhImage flow;
  // The pictures twice the model's size: the motion is twice as many pixels.
  ASSERT_TRUE(
      step->run(*textured(128, 96), *textured(128, 96), false, flow, error))
      << error;
  EXPECT_EQ(flow.width(), 128);
  EXPECT_EQ(flow.height(), 96);
  const PhVector2f m = phFlowAt(flow, 60.0f, 40.0f);
  EXPECT_FLOAT_EQ(m.x(), 8.0f);
  EXPECT_FLOAT_EQ(m.y(), -4.0f);
  // Auto gives RAFT's 0..255.
  EXPECT_GT(seen->largestValue, 100.0f);
}

// ── The server, the asset and the nodes ───────────────────────────────────

namespace {

class PhOpticalFlowFixture : public ::testing::Test {
protected:
  static bool _ready;
  static void SetUpTestSuite() {
    _ready = PhEngine::getInstance().initialize();
  }
  static void TearDownTestSuite() {
    if (_ready)
      PhEngine::getInstance().finalize();
  }
  void SetUp() override {
    if (!_ready)
      GTEST_SKIP() << "engine init failed";
    server = PhEngine::getInstance().findSubsystem<PhProviderServer>();
    ASSERT_NE(server, nullptr);
    // The plugin's ways, if it is here, go: these tests choose their own.
    for (const std::string &name :
         server->getNames(std::string(PhOpticalFlowProvider::kKind)))
      if (name != kPhModelFlowProvider)
        server->remove(PhOpticalFlowProvider::kKind, name);
    provider = std::make_shared<FakeProvider>();
    server->add(provider);
  }
  void TearDown() override {
    if (_ready && server)
      server->remove(PhOpticalFlowProvider::kKind, "fake");
  }

  PhProviderServer *server = nullptr;
  std::shared_ptr<FakeProvider> provider;
};

bool PhOpticalFlowFixture::_ready = false;

} // namespace

TEST_F(PhOpticalFlowFixture, TheEngineHasANetworksWayAndThePluginsAreAdded) {
  const auto names = phFlowMethodNames();
  EXPECT_NE(std::find(names.begin(), names.end(), kPhModelFlowMethod),
            names.end());
  EXPECT_NE(std::find(names.begin(), names.end(), "Fake Shift"), names.end());
  // The default is the first that needs no model.
  EXPECT_EQ(phDefaultFlowMethod(PhFlowKind::Dense), "Fake Shift");
  EXPECT_EQ(phDefaultFlowMethod(PhFlowKind::Points), "Fake Points");
  std::string error;
  EXPECT_FALSE(phCreateDenseFlow(kPhModelFlowMethod, "", {}, error));
  EXPECT_NE(error.find("needs a model"), std::string::npos) << error;
  error.clear();
  EXPECT_FALSE(phCreateDenseFlow("Fake Points", "", {}, error));
  EXPECT_NE(error.find("follows points"), std::string::npos) << error;
  error.clear();
  EXPECT_FALSE(phCreateDenseFlow("Nothing", "", {}, error));
  EXPECT_NE(error.find("OpenCV"), std::string::npos) << error;
  // The choices name the default.
  EXPECT_NE(PhOpticalFlowResource::methodChoicesOf(false).find(
                "Default (Fake Shift)"),
            std::string::npos);
  EXPECT_EQ(PhOpticalFlowResource::methodChoicesOf(false).find("Fake Points"),
            std::string::npos);
  EXPECT_NE(PhOpticalFlowResource::methodChoicesOf(true).find(
                "Default (Fake Points)"),
            std::string::npos);
}

TEST_F(PhOpticalFlowFixture, AStepOutlivesItsProviderAndSaysSo) {
  std::string error;
  auto dense = phCreateDenseFlow("Fake Shift", "", {}, error);
  auto points = phCreatePointFlow("Fake Shift", "", {}, error);
  ASSERT_TRUE(dense && points) << error;
  PhImage flow;
  ASSERT_TRUE(
      dense->run(*textured(32, 24), *textured(32, 24), false, flow, error));
  server->remove(PhOpticalFlowProvider::kKind, "fake");
  EXPECT_FALSE(
      dense->run(*textured(32, 24), *textured(32, 24), false, flow, error));
  EXPECT_NE(error.find("is gone"), std::string::npos) << error;
  std::vector<PhVector2f> moved;
  std::vector<uint8_t> found;
  EXPECT_FALSE(points->run(*textured(32, 24), *textured(32, 24), {{1, 1}},
                           moved, found, error));
}

TEST_F(PhOpticalFlowFixture, AnAssetFollowsACamerasPicture) {
  auto camera = std::make_shared<FakeCamera>();
  auto flow = std::make_shared<PhOpticalFlowResource>();
  flow->setResolution(0);
  flow->setSource(
      PhRef<PhResource>(std::static_pointer_cast<PhResource>(camera)));
  EXPECT_TRUE(flow->hasDeviceSource());
  flow->enable();
  const auto data = flow->find<PhCameraSensor>("Flow");
  const auto shown = flow->find<PhCameraSensor>("Picture");
  ASSERT_TRUE(data && shown);
  float shift = 0.0f;
  ASSERT_TRUE(waitFor([&] {
    shift += 1.0f;
    camera->show(textured(64, 48, std::fmod(shift, 5.0f), 0.0f));
    const auto frame = data->latest();
    return frame && frame->image;
  })) << flow->getStatus().message;
  const auto made = data->latest()->image;
  EXPECT_EQ(made->format(), PhPixelFormat::RG32F);
  EXPECT_EQ(made->width(), 64);
  ASSERT_TRUE(waitFor([&] { return shown->latest() != nullptr; }));
  EXPECT_EQ(shown->latest()->image->format(), PhPixelFormat::RGB8);
  EXPECT_TRUE(waitFor([&] {
    return flow->getStatus().message.find("Fake Shift at 64x48") !=
           std::string::npos;
  })) << flow->getStatus().message;
  EXPECT_TRUE(flow->isStreaming());

  // A way that needs a model says so.
  flow->setMethod("Fake Model");
  EXPECT_TRUE(flow->methodNeedsModel());
  EXPECT_TRUE(waitFor([&] {
    return flow->getStatus().message.find("needs a model") != std::string::npos;
  })) << flow->getStatus().message;
  flow->disable();
  EXPECT_EQ(flow->getStatus(), PhDiagnostic::notInUse());
}

TEST_F(PhOpticalFlowFixture, ItsSettingsSurviveAnAsset) {
  PhOpticalFlowResource flow;
  flow.setMethod("Fake Shift");
  flow.setQuality(PhFlowQuality::Fine);
  flow.setResolution(120);
  flow.setMaxMotion(0.05f);
  const auto saved = PhReflectionArchive::save(&flow, flow.getTypeInfo());
  PhOpticalFlowResource back;
  ASSERT_TRUE(PhReflectionArchive::load(&back, back.getTypeInfo(), saved));
  EXPECT_EQ(back.getMethod(), "Fake Shift");
  EXPECT_EQ(back.getQuality(), PhFlowQuality::Fine);
  EXPECT_EQ(back.getResolution(), 120);
  EXPECT_FLOAT_EQ(back.getMaxMotion(), 0.05f);
}

TEST_F(PhOpticalFlowFixture, TheNodeGivesAFlowFromTheSecondPicture) {
  PhOpticalFlowNode node;
  node.setResolution(0);
  node.onAsyncReset();
  node.findInput("image")->setValue(PhVariant(textured(64, 48)));
  ASSERT_TRUE(node.prepareJob());
  node.runJob();
  node.publishResult();
  EXPECT_FALSE(node.findOutput("flow")->value().getAs<PhImage>());
  EXPECT_EQ(node.findOutput("error")->value().toString(), "");
  // The same picture again is no motion.
  EXPECT_FALSE(node.prepareJob());

  node.findInput("image")->setValue(PhVariant(textured(64, 48, 2.0f, 3.0f)));
  ASSERT_TRUE(node.prepareJob());
  node.runJob();
  node.publishResult();
  const auto flow = node.findOutput("flow")->value().getAs<PhImage>();
  ASSERT_TRUE(flow) << node.findOutput("error")->value().toString();
  EXPECT_EQ(phFlowAt(*flow, 30.0f, 20.0f), PhVector2f(2.0f, 3.0f));
  EXPECT_TRUE(node.findOutput("image")->value().getAs<PhImage>());

  // No way at all says why.
  server->remove(PhOpticalFlowProvider::kKind, "fake");
  node.setMethod("");
  node.findInput("image")->setValue(PhVariant(textured(64, 48)));
  ASSERT_TRUE(node.prepareJob());
  node.runJob();
  node.publishResult();
  EXPECT_NE(node.findOutput("error")->value().toString().find("OpenCV"),
            std::string::npos);
}

TEST_F(PhOpticalFlowFixture, StatsTurnOnAtTheTriggerAndOffUnderHalf) {
  PhFlowStatsNode node;
  node.setTrigger(0.4f);
  node.setThreshold(0.005f);
  node.setColumns(2);
  node.setRows(1);
  node.onStart();
  const auto show = [&](float share) {
    // The left `share` of a 100-wide flow moves right 2 pixels.
    auto flow = uniform(100, 10, 0.0f, 0.0f);
    for (int y = 0; y < 10; ++y)
      for (int x = 0; x < static_cast<int>(share * 100); ++x)
        setFlow(*flow, x, y, 2.0f, 0.0f);
    node.findInput("flow")->setValue(PhVariant(flow));
    const uint64_t started = node.findOutput("started")->revision();
    const uint64_t stopped = node.findOutput("stopped")->revision();
    node.process();
    return std::pair<bool, bool>(
        node.findOutput("started")->revision() != started,
        node.findOutput("stopped")->revision() != stopped);
  };
  EXPECT_EQ(show(0.1f), std::make_pair(false, false));
  EXPECT_FALSE(node.findOutput("moving")->value().toBool());
  EXPECT_EQ(show(0.5f), std::make_pair(true, false));
  EXPECT_TRUE(node.findOutput("moving")->value().toBool());
  EXPECT_NEAR(node.findOutput("activity")->value().toDouble(), 0.5, 1e-6);
  EXPECT_NEAR(node.findOutput("direction")->value().toDouble(), 0.0, 1e-6);
  const auto motion = node.findOutput("motion")->value().getAs<PhVector2f>();
  ASSERT_TRUE(motion);
  EXPECT_NEAR(motion->x(), 0.02f, 1e-6f);
  // Under the trigger but over half of it: still on.
  EXPECT_EQ(show(0.3f), std::make_pair(false, false));
  EXPECT_TRUE(node.findOutput("moving")->value().toBool());
  EXPECT_EQ(show(0.1f), std::make_pair(false, true));
  EXPECT_FALSE(node.findOutput("moving")->value().toBool());
  const auto grid = node.findOutput("grid")->value().getAs<PhTensor>();
  ASSERT_TRUE(grid);
  EXPECT_EQ(grid->shape(), (std::vector<int64_t>{2, 4}));
  EXPECT_NEAR(grid->floatData()[3], 0.2f, 1e-6f); // the left cell's activity
  EXPECT_EQ(grid->floatData()[7], 0.0f);
}

TEST_F(PhOpticalFlowFixture, TrackPointsFollowsWhatItIsSeededWith) {
  PhTrackPointsNode node;
  node.setMaxError(0.0f);
  node.onAsyncReset();
  const float seed[] = {20.0f, 10.0f, 0.9f, 40.0f, 30.0f, 0.5f};
  node.findInput("points")->setValue(
      PhVariant(PhTensor::fromFloats({2, 3}, seed)));
  node.findInput("image")->setValue(PhVariant(textured(64, 48)));
  ASSERT_TRUE(node.prepareJob());
  node.runJob();
  node.publishResult();
  EXPECT_EQ(node.findOutput("count")->value().toDouble(), 2.0);

  node.findInput("image")->setValue(PhVariant(textured(64, 48, 2.0f, -1.0f)));
  ASSERT_TRUE(node.prepareJob());
  node.runJob();
  node.publishResult();
  EXPECT_EQ(node.findOutput("error")->value().toString(), "");
  const auto rows = node.findOutput("points")->value().getAs<PhTensor>();
  ASSERT_TRUE(rows);
  EXPECT_EQ(rows->shape(), (std::vector<int64_t>{2, 4}));
  EXPECT_FLOAT_EQ(rows->floatData()[0], 22.0f);
  EXPECT_FLOAT_EQ(rows->floatData()[1], 9.0f);
  EXPECT_FLOAT_EQ(rows->floatData()[2], 1.0f);
  EXPECT_FLOAT_EQ(rows->floatData()[4], 42.0f);
  EXPECT_TRUE(node.findOutput("image")->value().getAs<PhImage>());

  // New points on the pin are not taken until asked for.
  const float other[] = {5.0f, 5.0f};
  node.findInput("points")->setValue(
      PhVariant(PhTensor::fromFloats({1, 2}, other)));
  node.findInput("image")->setValue(PhVariant(textured(64, 48, 2.0f, -1.0f)));
  ASSERT_TRUE(node.prepareJob());
  node.runJob();
  node.publishResult();
  EXPECT_EQ(node.findOutput("points")->value().getAs<PhTensor>()->dim(0), 2);
  node.findInput("seed")->receivePulse(PhVariant(1.0));
  ASSERT_TRUE(node.prepareJob());
  node.runJob();
  node.publishResult();
  EXPECT_EQ(node.findOutput("points")->value().getAs<PhTensor>()->dim(0), 1);
}
