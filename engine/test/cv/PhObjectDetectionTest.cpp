#include <PhEngine.hpp>
#include <PhImage.hpp>
#include <PhMlBackend.hpp>
#include <PhMlServer.hpp>
#include <PhObjectDetection.hpp>
#include <PhTensor.hpp>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

// YOLOX as Megvii exports it: the raw head decoded the way their demo decodes
// it, the picture made the way their demo makes it, and the real model against
// the demo's steps in Python.
namespace {

// A 64 square: grids of 8x8, 4x4 and 2x2 anchors.
constexpr int kSize = 64;
constexpr int kAnchors = 8 * 8 + 4 * 4 + 2 * 2;
constexpr int kWidth = 85;

struct Head {
  std::shared_ptr<PhTensor> tensor = PhTensor::zeros({1, kAnchors, kWidth});

  // An anchor of the grid of `stride` at cell (gx, gy) saying a box centred at
  // (cx, cy) of size (w, h) in the square, sure `objectness` and `classScore`
  // of `label`.
  void say(int stride, int gx, int gy, float cx, float cy, float w, float h,
           float objectness, int label, float classScore) {
    int64_t row = 0;
    for (const int s : {8, 16, 32}) {
      if (s == stride)
        break;
      row += (kSize / s) * (kSize / s);
    }
    row += gy * (kSize / stride) + gx;
    float *r = tensor->floatData() + row * kWidth;
    r[0] = cx / stride - gx;
    r[1] = cy / stride - gy;
    r[2] = std::log(w / stride);
    r[3] = std::log(h / stride);
    r[4] = objectness;
    r[5 + label] = classScore;
  }
};

std::filesystem::path env(const char *name) {
  const char *value = std::getenv(name);
  return value && *value ? std::filesystem::path(value)
                         : std::filesystem::path();
}

} // namespace

// A box in a cell of the middle grid, in the picture it was shrunk from.
TEST(PhObjectDetection, DecodesAnAnchorIntoThePicturesPixels) {
  Head head;
  head.say(16, 1, 2, 24.0f, 36.0f, 32.0f, 16.0f, 0.9f, 3, 0.8f);
  // Shrunk by half: everything twice as large in the picture.
  const auto found = phDecodeYolox(*head.tensor, kSize, kSize, 0.5f);
  ASSERT_EQ(found.size(), 1u);
  EXPECT_NEAR(found[0].x, 16.0f, 1e-3f);
  EXPECT_NEAR(found[0].y, 56.0f, 1e-3f);
  EXPECT_NEAR(found[0].width, 64.0f, 1e-3f);
  EXPECT_NEAR(found[0].height, 32.0f, 1e-3f);
  EXPECT_EQ(found[0].label, 3);
  EXPECT_NEAR(found[0].score, 0.72f, 1e-5f);
  EXPECT_EQ(phCocoLabel(3), "motorcycle");
}

// Of boxes on one thing, the surest -- whatever class each says -- and of
// apart ones, both; the unsure not at all.
TEST(PhObjectDetection, KeepsTheSurestOfWhatOverlaps) {
  Head head;
  head.say(8, 2, 2, 20.0f, 20.0f, 16.0f, 16.0f, 0.95f, 0, 0.9f);
  head.say(8, 2, 3, 21.0f, 22.0f, 16.0f, 16.0f, 0.9f, 1, 0.9f);
  head.say(32, 1, 1, 50.0f, 50.0f, 10.0f, 10.0f, 0.8f, 2, 0.7f);
  head.say(16, 0, 0, 6.0f, 6.0f, 8.0f, 8.0f, 0.5f, 4, 0.4f);
  const auto found = phDecodeYolox(*head.tensor, kSize, kSize, 1.0f, 0.3f);
  ASSERT_EQ(found.size(), 2u);
  EXPECT_EQ(found[0].label, 0);
  EXPECT_EQ(found[1].label, 2);
  EXPECT_GT(found[0].score, found[1].score);
}

// A head of another square, or one already decoded, is not read as this one.
TEST(PhObjectDetection, ReadsOnlyTheHeadOfItsSquare) {
  Head head;
  head.say(8, 0, 0, 4.0f, 4.0f, 8.0f, 8.0f, 0.9f, 0, 0.9f);
  EXPECT_TRUE(phDecodeYolox(*head.tensor, 128, 128, 1.0f).empty());
  EXPECT_TRUE(
      phDecodeYolox(*PhTensor::zeros({1, kAnchors, 5}), kSize, kSize, 1.0f)
          .empty());
}

TEST(PhObjectDetection, OverlapIsIntersectionOverUnion) {
  const PhDetection a{0, 0, 10, 10, 0, 1};
  const PhDetection b{5, 0, 10, 10, 0, 1};
  EXPECT_NEAR(phDetectionOverlap(a, b), 50.0f / 150.0f, 1e-6f);
  EXPECT_EQ(phDetectionOverlap(a, {20, 20, 5, 5, 0, 1}), 0.0f);
  EXPECT_EQ(phDetectionOverlap(a, {0, 0, 0, 0, 0, 1}), 0.0f);
}

// The picture in the square's top-left corner, BGR, 0..255, the rest 114.
TEST(PhObjectDetection, ThePictureGoesTopLeftInBgr) {
  PhImage picture(4, 2, PhPixelFormat::RGB8);
  for (int y = 0; y < 2; ++y)
    for (int x = 0; x < 4; ++x)
      picture.setPixel(x, y, PhColor(1.0f, 0.5f, 0.0f, 1.0f));
  float scale = 0.0f;
  const auto input = phDetectorInput(picture, 8, scale);
  ASSERT_TRUE(input);
  EXPECT_FLOAT_EQ(scale, 2.0f);
  ASSERT_EQ(input->shape(), (std::vector<int64_t>{1, 3, 8, 8}));
  const float *p = input->floatData();
  const auto at = [&](int c, int x, int y) { return p[c * 64 + y * 8 + x]; };
  EXPECT_NEAR(at(0, 0, 0), 0.0f, 1.0f);   // blue
  EXPECT_NEAR(at(1, 7, 3), 128.0f, 1.0f); // green
  EXPECT_NEAR(at(2, 3, 2), 255.0f, 1.0f); // red
  EXPECT_FLOAT_EQ(at(0, 0, 4), 114.0f);   // below the picture
  EXPECT_FLOAT_EQ(at(2, 7, 7), 114.0f);
}

namespace {
class ShapedSession final : public PhMlSession {
public:
  ShapedSession(std::vector<int64_t> in, std::vector<int64_t> out)
      : _in(std::move(in)), _out(std::move(out)) {}
  bool isValid() const override { return true; }
  std::vector<PhTensorSpec> inputSpecs() const override {
    return {{"images", _in, PhTensorDType::Float32}};
  }
  std::vector<PhTensorSpec> outputSpecs() const override {
    return {{"output", _out, PhTensorDType::Float32}};
  }
  PhTensorMap run(const PhTensorMap &) override { return {}; }

private:
  std::vector<int64_t> _in, _out;
};
} // namespace

// The raw head of the square is a detector; mmdeploy's export (dets / labels),
// a head of another size or no square is not, and says why.
TEST(PhObjectDetection, ADetectorIsTheRawHeadOfASquare) {
  PhObjectDetector yolox(std::make_unique<ShapedSession>(
      std::vector<int64_t>{1, 3, 640, 640}, std::vector<int64_t>{1, 8400, 85}));
  EXPECT_TRUE(yolox.isValid());
  EXPECT_EQ(yolox.inputSize(), 640);
  EXPECT_EQ(yolox.classCount(), 80);

  PhObjectDetector decoded(std::make_unique<ShapedSession>(
      std::vector<int64_t>{1, 3, 640, 640}, std::vector<int64_t>{1, 100, 5}));
  EXPECT_FALSE(decoded.isValid());
  EXPECT_NE(decoded.problem().find("raw"), std::string::npos);

  PhObjectDetector wide(std::make_unique<ShapedSession>(
      std::vector<int64_t>{1, 3, 480, 640}, std::vector<int64_t>{1, 6300, 85}));
  EXPECT_FALSE(wide.isValid());
  EXPECT_FALSE(PhObjectDetector(nullptr).isValid());
}

// Megvii's yolox_s.onnx on a picture, against the demo's steps in Python with
// onnxruntime and OpenCV (yolox_ref.py). Set PHANTOM_YOLOX_MODEL,
// PHANTOM_YOLOX_IMAGE and PHANTOM_YOLOX_REFERENCE (its JSON).
TEST(PhObjectDetection, TheModelFindsWhatTheDemoFound) {
  const auto modelPath = env("PHANTOM_YOLOX_MODEL");
  const auto imagePath = env("PHANTOM_YOLOX_IMAGE");
  const auto referencePath = env("PHANTOM_YOLOX_REFERENCE");
  if (modelPath.empty() || imagePath.empty() || referencePath.empty())
    GTEST_SKIP() << "PHANTOM_YOLOX_* are not set";
  ASSERT_TRUE(PhEngine::getInstance().initialize());
  auto *ml = PhEngine::getInstance().getSubsystem<PhMlServer>();
  ASSERT_NE(ml, nullptr);
  PhModelDesc desc;
  desc.path = modelPath.string();
  PhObjectDetector detector(ml->createSession(desc));
  ASSERT_TRUE(detector.isValid()) << detector.problem();

  PhImage picture(imagePath.string().c_str());
  ASSERT_TRUE(picture.isValid());
  const auto found = detector.detect(picture, 0.3f, 0.45f);
  const auto reference = nlohmann::json::parse(std::ifstream(referencePath));
  const auto &expected = reference["detections"];
  ASSERT_EQ(found.size(), expected.size());
  for (size_t i = 0; i < found.size(); ++i) {
    const auto &e = expected[i];
    EXPECT_EQ(found[i].label, e["label"].get<int>()) << i;
    EXPECT_NEAR(found[i].score, e["score"].get<float>(), 0.02f) << i;
    // A resampling step apart moves an edge by a pixel or two.
    EXPECT_NEAR(found[i].x, e["x"].get<float>(), 2.0f) << i;
    EXPECT_NEAR(found[i].y, e["y"].get<float>(), 2.0f) << i;
    EXPECT_NEAR(found[i].width, e["width"].get<float>(), 2.0f) << i;
    EXPECT_NEAR(found[i].height, e["height"].get<float>(), 2.0f) << i;
  }
  PhEngine::getInstance().finalize();
}
