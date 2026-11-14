#include <PhEngine.hpp>
#include <PhImage.hpp>
#include <PhMlBackend.hpp>
#include <PhMlServer.hpp>
#include <PhObjectDetection.hpp>
#include <PhTensor.hpp>
#include <algorithm>
#include <array>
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

// ---- The RT-DETR family ----

namespace {

// The export's three outputs, Q queries: each (label, x0, y0, x1, y1, score).
struct DetrOutput {
  std::shared_ptr<PhTensor> labels, boxes, scores;

  explicit DetrOutput(const std::vector<std::array<float, 6>> &queries) {
    const auto q = static_cast<int64_t>(queries.size());
    labels = PhTensor::zeros({1, q}, PhTensorDType::Int64);
    boxes = PhTensor::zeros({1, q, 4});
    scores = PhTensor::zeros({1, q});
    auto *l = reinterpret_cast<int64_t *>(labels->data());
    for (int64_t i = 0; i < q; ++i) {
      const auto &e = queries[i];
      l[i] = static_cast<int64_t>(e[0]);
      for (int k = 0; k < 4; ++k)
        boxes->floatData()[i * 4 + k] = e[1 + k];
      scores->floatData()[i] = e[5];
    }
  }
};

// A DETR export: answers with the outputs given, and keeps what it was given.
class DetrSession final : public PhMlSession {
public:
  explicit DetrSession(DetrOutput output, int width = 640, int height = 640)
      : _output(std::move(output)), _width(width), _height(height) {}
  bool isValid() const override { return true; }
  std::vector<PhTensorSpec> inputSpecs() const override {
    // As exported: the batch free, the sizes second.
    return {{"images", {-1, 3, _height, _width}, PhTensorDType::Float32},
            {"orig_target_sizes", {-1, 2}, PhTensorDType::Int64}};
  }
  std::vector<PhTensorSpec> outputSpecs() const override {
    return {{"labels", {-1, 300}, PhTensorDType::Int64},
            {"boxes", {-1, 300, 4}, PhTensorDType::Float32},
            {"scores", {-1, 300}, PhTensorDType::Float32}};
  }
  PhTensorMap run(const PhTensorMap &inputs) override {
    given = inputs;
    return {{"labels", _output.labels},
            {"boxes", _output.boxes},
            {"scores", _output.scores}};
  }

  PhTensorMap given;

private:
  DetrOutput _output;
  int _width, _height;
};

} // namespace

// The postprocessor's boxes are corners in the picture's pixels; the unsure
// left out, the surest first.
TEST(PhObjectDetection, ReadsADetrsQueries) {
  const DetrOutput out({{0, 10, 20, 110, 220, 0.9f},
                        {32, 300, 40, 340, 80, 0.95f},
                        {5, 0, 0, 5, 5, 0.1f}});
  const auto found = phDecodeDetr(*out.labels, *out.boxes, *out.scores, 0.3f);
  ASSERT_EQ(found.size(), 2u);
  EXPECT_EQ(found[0].label, 32);
  EXPECT_EQ(phCocoLabel(found[0].label), "sports ball");
  EXPECT_FLOAT_EQ(found[0].score, 0.95f);
  EXPECT_FLOAT_EQ(found[1].x, 10.0f);
  EXPECT_FLOAT_EQ(found[1].y, 20.0f);
  EXPECT_FLOAT_EQ(found[1].width, 100.0f);
  EXPECT_FLOAT_EQ(found[1].height, 200.0f);
  // Outputs of another shape are not read.
  EXPECT_TRUE(
      phDecodeDetr(*out.labels, *PhTensor::zeros({1, 3, 5}), *out.scores)
          .empty());
}

// Told from YOLOX by its inputs and outputs; the picture is stretched to the
// model's size, RGB 0..1, and the sizes it is given are the picture's, so the
// boxes come back in its pixels.
TEST(PhObjectDetection, ADetrIsGivenThePictureStretchedAndItsSize) {
  auto session =
      std::make_unique<DetrSession>(DetrOutput({{0, 1, 2, 3, 4, 0.8f}}), 8, 4);
  auto *seen = session.get();
  PhObjectDetector detr(std::move(session));
  ASSERT_TRUE(detr.isValid()) << detr.problem();
  EXPECT_EQ(detr.kind(), PhDetectorKind::Detr);
  EXPECT_EQ(detr.classCount(), 0);

  // 16 x 4: twice as wide as the model, as tall; the left half red, the
  // right blue.
  PhImage picture(16, 4, PhPixelFormat::RGBA8);
  for (int y = 0; y < 4; ++y)
    for (int x = 0; x < 16; ++x)
      picture.setPixel(x, y,
                       x < 8 ? PhColor(1.0f, 0.0f, 0.0f, 1.0f)
                             : PhColor(0.0f, 0.0f, 1.0f, 1.0f));
  const auto found = detr.detect(picture, 0.5f);
  ASSERT_EQ(found.size(), 1u);
  EXPECT_FLOAT_EQ(found[0].width, 2.0f);

  const auto &images = seen->given.at("images");
  ASSERT_EQ(images->shape(), (std::vector<int64_t>{1, 3, 4, 8}));
  const float *p = images->floatData();
  const auto at = [&](int c, int x, int y) { return p[c * 32 + y * 8 + x]; };
  EXPECT_NEAR(at(0, 0, 0), 1.0f, 1e-3f); // red on the left
  EXPECT_NEAR(at(2, 0, 0), 0.0f, 1e-3f);
  EXPECT_NEAR(at(0, 7, 3), 0.0f, 1e-3f); // blue on the right, unpadded
  EXPECT_NEAR(at(2, 7, 3), 1.0f, 1e-3f);

  const auto &sizes = seen->given.at("orig_target_sizes");
  ASSERT_EQ(sizes->dtype(), PhTensorDType::Int64);
  const auto *v = reinterpret_cast<const int64_t *>(sizes->data());
  EXPECT_EQ(v[0], 16); // width, then height: what x0 y0 x1 y1 are scaled by
  EXPECT_EQ(v[1], 4);

  // YOLOX still reads as YOLOX.
  PhObjectDetector yolox(std::make_unique<ShapedSession>(
      std::vector<int64_t>{1, 3, 640, 640}, std::vector<int64_t>{1, 8400, 85}));
  EXPECT_EQ(yolox.kind(), PhDetectorKind::Yolox);
}

// ---- A bare DETR head (Hugging Face's exports) ----

// COCO's category ids, with the gaps the 2014 list left, as the 80.
TEST(PhObjectDetection, CategoryIdsAreTheEightyClasses) {
  EXPECT_EQ(phCocoIndexOfCategory(1), 0);
  EXPECT_EQ(phCocoLabel(phCocoIndexOfCategory(3)), "car");
  EXPECT_EQ(phCocoLabel(phCocoIndexOfCategory(8)), "truck");
  EXPECT_EQ(phCocoLabel(phCocoIndexOfCategory(90)), "toothbrush");
  EXPECT_EQ(phCocoIndexOfCategory(12), -1);
  EXPECT_EQ(phCocoIndexOfCategory(0), -1);
  EXPECT_EQ(phCocoIndexOfCategory(91), -1);
}

namespace {

// Q queries of C classes: each (class, logit, cx, cy, w, h).
struct HeadOutput {
  std::shared_ptr<PhTensor> logits, boxes;

  HeadOutput(int classes, const std::vector<std::array<float, 6>> &queries) {
    const auto q = static_cast<int64_t>(queries.size());
    logits = PhTensor::zeros({1, q, classes});
    boxes = PhTensor::zeros({1, q, 4});
    for (int64_t i = 0; i < q; ++i) {
      float *row = logits->floatData() + i * classes;
      std::fill(row, row + classes, -9.0f);
      row[static_cast<int>(queries[i][0])] = queries[i][1];
      for (int k = 0; k < 4; ++k)
        boxes->floatData()[i * 4 + k] = queries[i][2 + k];
    }
  }
};

} // namespace

// The logits through a sigmoid are the scores; the boxes, centre and size in
// fractions, come back as corners and size in the picture's pixels. Class 3
// of 91 is COCO's category 3, a car; of 80, the fourth class, a motorcycle.
TEST(PhObjectDetection, ReadsABareHeadsQueries) {
  const HeadOutput categories(91, {{3, 2.0f, 0.5f, 0.5f, 0.2f, 0.4f},
                                   {8, -3.0f, 0.1f, 0.1f, 0.1f, 0.1f}});
  const auto found = phDecodeDetrHead(*categories.logits, *categories.boxes,
                                      100, 50, 0.3f);
  ASSERT_EQ(found.size(), 1u);
  EXPECT_EQ(phCocoLabel(found[0].label), "car");
  EXPECT_NEAR(found[0].score, 1.0f / (1.0f + std::exp(-2.0f)), 1e-5f);
  EXPECT_NEAR(found[0].x, 40.0f, 1e-3f);
  EXPECT_NEAR(found[0].y, 15.0f, 1e-3f);
  EXPECT_NEAR(found[0].width, 20.0f, 1e-3f);
  EXPECT_NEAR(found[0].height, 20.0f, 1e-3f);

  const HeadOutput eighty(80, {{3, 1.0f, 0.5f, 0.5f, 0.2f, 0.4f}});
  const auto classes =
      phDecodeDetrHead(*eighty.logits, *eighty.boxes, 100, 50, 0.3f);
  ASSERT_EQ(classes.size(), 1u);
  EXPECT_EQ(phCocoLabel(classes[0].label), "motorcycle");
}

namespace {
class HeadSession final : public PhMlSession {
public:
  explicit HeadSession(int classes) : _classes(classes) {}
  bool isValid() const override { return true; }
  std::vector<PhTensorSpec> inputSpecs() const override {
    return {{"pixel_values", {-1, 3, 512, 512}, PhTensorDType::Float32}};
  }
  std::vector<PhTensorSpec> outputSpecs() const override {
    return {{"logits", {-1, 300, _classes}, PhTensorDType::Float32},
            {"pred_boxes", {-1, 300, 4}, PhTensorDType::Float32}};
  }
  PhTensorMap run(const PhTensorMap &inputs) override {
    given = inputs;
    const HeadOutput out(_classes, {{3, 3.0f, 0.25f, 0.5f, 0.5f, 0.5f}});
    return {{"logits", out.logits}, {"pred_boxes", out.boxes}};
  }

  PhTensorMap given;

private:
  int _classes;
};
} // namespace

// Told by its one picture in and logits and boxes out; given the picture
// stretched to its size, RGB 0..1.
TEST(PhObjectDetection, ABareHeadIsGivenThePictureStretched) {
  auto session = std::make_unique<HeadSession>(91);
  auto *seen = session.get();
  PhObjectDetector head(std::move(session));
  ASSERT_TRUE(head.isValid()) << head.problem();
  EXPECT_EQ(head.kind(), PhDetectorKind::DetrHead);
  EXPECT_EQ(head.inputSize(), 512);
  EXPECT_EQ(head.classCount(), 91);

  PhImage picture(200, 100, PhPixelFormat::RGBA8);
  for (int y = 0; y < 100; ++y)
    for (int x = 0; x < 200; ++x)
      picture.setPixel(x, y, PhColor(1.0f, 0.0f, 0.0f, 1.0f));
  const auto found = head.detect(picture, 0.5f);
  ASSERT_EQ(found.size(), 1u);
  EXPECT_EQ(phCocoLabel(found[0].label), "car");
  EXPECT_NEAR(found[0].x, 0.0f, 1e-3f);
  EXPECT_NEAR(found[0].y, 25.0f, 1e-3f);
  EXPECT_NEAR(found[0].width, 100.0f, 1e-3f);
  EXPECT_NEAR(found[0].height, 50.0f, 1e-3f);
  const auto &images = seen->given.at("pixel_values");
  ASSERT_EQ(images->shape(), (std::vector<int64_t>{1, 3, 512, 512}));
  EXPECT_NEAR(images->floatData()[0], 1.0f, 1e-3f); // red, 0..1
  EXPECT_NEAR(images->floatData()[2 * 512 * 512], 0.0f, 1e-3f);
}

// ---- Merging, and the looks of a plan ----

// Soft-NMS lowers a box by how much a surer one overlaps it, exp(-iou^2 /
// sigma), rather than dropping it; one apart is untouched.
TEST(PhObjectDetection, SoftNmsLowersWhatASurerBoxOverlaps) {
  const std::vector<PhDetection> found{{0, 0, 10, 10, 2, 0.9f},
                                       {0, 0, 10, 5, 2, 0.8f},
                                       {50, 50, 10, 10, 2, 0.7f}};
  const auto kept = phSoftNms(found, 0.5f, 0.1f);
  ASSERT_EQ(kept.size(), 3u);
  EXPECT_FLOAT_EQ(kept[0].score, 0.9f);
  EXPECT_FLOAT_EQ(kept[1].score, 0.7f);
  // Half of it overlapped: 0.8 * exp(-0.25 / 0.5).
  EXPECT_NEAR(kept[2].score, 0.8f * std::exp(-0.5f), 1e-5f);
  // Lowered under the minimum, it goes.
  EXPECT_EQ(phSoftNms(found, 0.5f, 0.6f).size(), 2u);
}

// WBF: two looks' boxes on one thing become their score-weighted mean, as sure
// as their mean score, of the class with the most score. What only one of two
// looks that could have seen it saw is half as sure; what only one look could
// see (outside the other's region) is not.
TEST(PhObjectDetection, WbfAveragesWhatTheLooksAgreeOn) {
  PhDetectionLook a, b;
  a.found = {{0, 0, 10, 10, 2, 0.8f}, {50, 50, 10, 10, 2, 0.6f}};
  b.found = {{1, 0, 10, 10, 7, 0.6f}};
  auto fused = phFuseBoxes({a, b}, 0.55f, 0.1f);
  ASSERT_EQ(fused.size(), 2u);
  EXPECT_NEAR(fused[0].x, 0.6f / 1.4f, 1e-4f);
  EXPECT_NEAR(fused[0].score, 0.7f, 1e-5f);
  EXPECT_EQ(phCocoLabel(fused[0].label), "car");
  EXPECT_NEAR(fused[1].score, 0.3f, 1e-5f);

  b.x = 0;
  b.y = 0;
  b.width = 20;
  b.height = 20;
  fused = phFuseBoxes({a, b}, 0.55f, 0.1f);
  ASSERT_EQ(fused.size(), 2u);
  EXPECT_NEAR(fused[1].score, 0.6f, 1e-5f);
}

namespace {

// A bare head that finds one car wherever it is asked: the same box, as
// fractions of its input, whatever the picture.
class OneBoxSession final : public PhMlSession {
public:
  OneBoxSession(float cx, float cy, float w, float h)
      : _box{cx, cy, w, h} {}
  bool isValid() const override { return true; }
  std::vector<PhTensorSpec> inputSpecs() const override {
    return {{"pixel_values", {-1, 3, 512, 512}, PhTensorDType::Float32}};
  }
  std::vector<PhTensorSpec> outputSpecs() const override {
    return {{"logits", {-1, 1, 80}, PhTensorDType::Float32},
            {"pred_boxes", {-1, 1, 4}, PhTensorDType::Float32}};
  }
  PhTensorMap run(const PhTensorMap &inputs) override {
    given.push_back(inputs.at("pixel_values"));
    const HeadOutput out(
        80, {{2, 3.0f, _box[0], _box[1], _box[2], _box[3]}});
    return {{"logits", out.logits}, {"pred_boxes", out.boxes}};
  }

  std::vector<std::shared_ptr<PhTensor>> given;

private:
  std::array<float, 4> _box;
};

PhImage picture200x100() {
  PhImage picture(200, 100, PhPixelFormat::RGBA8);
  for (int y = 0; y < 100; ++y)
    for (int x = 0; x < 200; ++x)
      picture.setPixel(x, y, PhColor(0.2f, 0.4f, 0.6f, 1.0f));
  return picture;
}

} // namespace

// Letterboxed, the picture keeps its aspect in the input's top-left corner and
// the rest is grey; the boxes come back in the picture's pixels all the same.
TEST(PhObjectDetection, ALetterboxedDetrKeepsThePicturesAspect) {
  auto session = std::make_unique<OneBoxSession>(0.25f, 0.5f, 0.5f, 0.5f);
  auto *seen = session.get();
  PhObjectDetector head(std::move(session));
  ASSERT_TRUE(head.isValid()) << head.problem();
  head.setResize(PhDetectorResize::Letterbox);
  const auto found = head.detect(picture200x100(), 0.5f);
  ASSERT_EQ(found.size(), 1u);
  // The input is a 200 x 200 canvas of the picture's pixels.
  EXPECT_NEAR(found[0].x, 0.0f, 1e-3f);
  EXPECT_NEAR(found[0].y, 50.0f, 1e-3f);
  EXPECT_NEAR(found[0].width, 100.0f, 1e-3f);
  EXPECT_NEAR(found[0].height, 100.0f, 1e-3f);
  const float *in = seen->given.front()->floatData();
  EXPECT_NEAR(in[100 * 512 + 100], 0.2f, 0.01f);           // the picture
  EXPECT_NEAR(in[400 * 512 + 100], 114.0f / 255.0f, 1e-4f); // below it
}

// A mirrored look's boxes come back mirrored again; a part's come back where
// the part is, and those cut by its inner edges are left out.
TEST(PhObjectDetection, APlansLooksComeBackInThePicturesPlace) {
  {
    PhObjectDetector head(
        std::make_unique<OneBoxSession>(0.25f, 0.5f, 0.5f, 0.5f));
    PhDetectionPlan plan;
    plan.flip = true;
    auto found = phDetect({&head}, picture200x100(), plan);
    ASSERT_EQ(found.size(), 2u);
    std::ranges::sort(found, {}, &PhDetection::x);
    EXPECT_NEAR(found[0].x, 0.0f, 1e-3f);
    EXPECT_NEAR(found[1].x, 100.0f, 1e-3f);
    // Fused, each was seen by one look of the two that could.
    plan.merge = PhDetectionMerge::Wbf;
    found = phDetect({&head}, picture200x100(), plan);
    ASSERT_EQ(found.size(), 2u);
    EXPECT_NEAR(found[0].score, 0.5f / (1.0f + std::exp(-3.0f)), 1e-4f);
  }
  {
    PhObjectDetector head(
        std::make_unique<OneBoxSession>(0.5f, 0.5f, 0.4f, 0.4f));
    PhDetectionPlan plan;
    plan.focusMin = PhVector2f(0.5f, 0.0f);
    plan.focusMax = PhVector2f(1.0f, 1.0f);
    plan.focusOnly = true;
    const auto found = phDetect({&head}, picture200x100(), plan);
    ASSERT_EQ(found.size(), 1u);
    EXPECT_NEAR(found[0].x, 130.0f, 1e-3f);
    EXPECT_NEAR(found[0].y, 30.0f, 1e-3f);
    EXPECT_NEAR(found[0].width, 40.0f, 1e-3f);
  }
  {
    // Against the part's left edge, which is inside the picture: cut.
    PhObjectDetector head(
        std::make_unique<OneBoxSession>(0.2f, 0.5f, 0.4f, 0.4f));
    PhDetectionPlan plan;
    plan.focusMin = PhVector2f(0.5f, 0.0f);
    plan.focusMax = PhVector2f(1.0f, 1.0f);
    plan.focusOnly = true;
    EXPECT_TRUE(phDetect({&head}, picture200x100(), plan).empty());
  }
}

// The official RT-DETRv4 (or D-FINE, DEIM) export on a picture, against the
// same steps in Python with onnxruntime and OpenCV (detr_ref.py: stretched,
// INTER_AREA). Set PHANTOM_DETR_MODEL, PHANTOM_DETR_IMAGE and
// PHANTOM_DETR_REFERENCE (its JSON, detections at least 0.3 sure).
TEST(PhObjectDetection, ADetrFindsWhatPythonFound) {
  const auto modelPath = env("PHANTOM_DETR_MODEL");
  const auto imagePath = env("PHANTOM_DETR_IMAGE");
  const auto referencePath = env("PHANTOM_DETR_REFERENCE");
  if (modelPath.empty() || imagePath.empty() || referencePath.empty())
    GTEST_SKIP() << "PHANTOM_DETR_* are not set";
  ASSERT_TRUE(PhEngine::getInstance().initialize());
  auto *ml = PhEngine::getInstance().getSubsystem<PhMlServer>();
  ASSERT_NE(ml, nullptr);
  PhModelDesc desc;
  desc.path = modelPath.string();
  PhObjectDetector detector(ml->createSession(desc));
  ASSERT_TRUE(detector.isValid()) << detector.problem();
  EXPECT_EQ(detector.kind(), PhDetectorKind::Detr);

  PhImage picture(imagePath.string().c_str());
  ASSERT_TRUE(picture.isValid());
  const auto found = detector.detect(picture, 0.3f);
  const auto reference = nlohmann::json::parse(std::ifstream(referencePath));
  std::vector<PhDetection> expected;
  for (const auto &e : reference["detections"])
    expected.push_back({e["x"].get<float>(), e["y"].get<float>(),
                        e["width"].get<float>(), e["height"].get<float>(),
                        e["label"].get<int>(), e["score"].get<float>()});
  ASSERT_FALSE(expected.empty());

  // Each sure one of either side is on the other: the same class, nearly the
  // same box and score. The resampling differs a little from OpenCV's, so
  // those near the threshold may fall either way.
  const auto matches = [](const std::vector<PhDetection> &of,
                          const PhDetection &d) {
    return std::ranges::any_of(of, [&](const PhDetection &o) {
      return o.label == d.label && phDetectionOverlap(o, d) > 0.9f &&
             std::abs(o.score - d.score) < 0.05f;
    });
  };
  for (const auto &e : expected)
    if (e.score >= 0.4f)
      EXPECT_TRUE(matches(found, e)) << phCocoLabel(e.label) << " " << e.score
                                     << " at " << e.x << ", " << e.y;
  for (const auto &f : found)
    if (f.score >= 0.4f)
      EXPECT_TRUE(matches(expected, f))
          << phCocoLabel(f.label) << " " << f.score << " at " << f.x << ", "
          << f.y;
  PhEngine::getInstance().finalize();
}
