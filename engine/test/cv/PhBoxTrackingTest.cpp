#include "cv/PhBoxTracking.hpp"

#include "PhEngine.hpp"
#include "core/PhImage.hpp"
#include "core/PhProviderServer.hpp"
#include "core/PhTensor.hpp"
#include "cv/PhBoxTrackingProvider.hpp"
#include "ml/PhMlBackend.hpp"
#include "resource/ml/PhModelResource.hpp"
#include "scene/graph/PhGraphPort.hpp"
#include "scene/graph/nodes/cv/PhDetectPeopleNode.hpp"
#include "scene/graph/nodes/cv/PhTrackBoxNode.hpp"
#include "PhTestProviders.hpp"

#include <algorithm>
#include <cstring>
#include <filesystem>

#include <gtest/gtest.h>

namespace {

// A grey picture with a white square where the thing is (none for an empty
// box).
std::shared_ptr<PhImage> scene(const PhRectf &thing, int width = 160,
                               int height = 120) {
  auto image = std::make_shared<PhImage>(width, height, PhPixelFormat::RGB8);
  std::memset(image->data(), 60, image->totalBytes());
  for (int y = 0; y < height; ++y)
    for (int x = 0; x < width; ++x)
      if (x >= thing.x() && x < thing.x() + thing.width() && y >= thing.y() &&
          y < thing.y() + thing.height())
        std::fill_n(image->data() + (static_cast<size_t>(y) * width + x) * 3, 3,
                    uint8_t(240));
  return image;
}

// Finds the white square (the box around the bright pixels); says it is how
// sure `score`, and lost when there is none.
class FakeBoxStep final : public PhBoxTrackerStep {
public:
  float score = -1.0f;
  int starts = 0;
  bool start(const PhImage &, const PhRectf &, std::string &) override {
    ++starts;
    return true;
  }
  bool follow(const PhImage &picture, PhRectf &box, float &said, bool &found,
              std::string &) override {
    int x0 = picture.width(), y0 = picture.height(), x1 = -1, y1 = -1;
    for (int y = 0; y < picture.height(); ++y)
      for (int x = 0; x < picture.width(); ++x)
        if (picture.data()[(static_cast<size_t>(y) * picture.width() + x) * 3] >
            200) {
          x0 = std::min(x0, x);
          y0 = std::min(y0, y);
          x1 = std::max(x1, x);
          y1 = std::max(y1, y);
        }
    found = x1 >= 0;
    said = score;
    if (found)
      box = PhRectf(static_cast<float>(x0), static_cast<float>(y0),
                    static_cast<float>(x1 - x0 + 1),
                    static_cast<float>(y1 - y0 + 1));
    return true;
  }
};

class FakeBoxProvider final : public PhBoxTrackingProvider {
public:
  std::string name() const override { return "fake"; }
  std::vector<PhBoxMethod> methods() const override {
    PhBoxMethod plain;
    plain.name = "Fake Box";
    PhBoxMethod network;
    network.name = "Fake Network";
    network.models = {"backbone", "head"};
    network.modelType = "ModelResource";
    network.scores = true;
    return {plain, network};
  }
  std::unique_ptr<PhBoxTrackerStep> createStep(const std::string &method,
                                               const std::vector<std::string> &,
                                               std::string &) override {
    auto step = std::make_unique<FakeBoxStep>();
    if (method == "Fake Network")
      step->score = 0.8f;
    return step;
  }
};

PhRectf rowBox(const PhTensor &rows, int row = 0) {
  const float *r = rows.floatData() + row * rows.dim(1);
  return PhRectf(r[0], r[1], r[2], r[3]);
}

PhVariant boxes(std::initializer_list<PhRectf> list) {
  std::vector<float> rows;
  for (const PhRectf &box : list)
    rows.insert(rows.end(),
                {box.x(), box.y(), box.width(), box.height(), 0.9f});
  return PhVariant(PhTensor::fromFloats({static_cast<int64_t>(list.size()), 5},
                                        rows.data()));
}

} // namespace

TEST(PhBoxTracking, OverlapAndTheBoxWithinThePicture) {
  EXPECT_FLOAT_EQ(phBoxOverlap({0, 0, 10, 10}, {0, 0, 10, 10}), 1.0f);
  EXPECT_FLOAT_EQ(phBoxOverlap({0, 0, 10, 10}, {5, 0, 10, 10}), 50.0f / 150.0f);
  EXPECT_EQ(phBoxOverlap({0, 0, 10, 10}, {20, 0, 10, 10}), 0.0f);
  const PhRectf cut = phBoxWithin({-5, 90, 20, 50}, 100, 100);
  EXPECT_EQ(cut.x(), 0.0f);
  EXPECT_EQ(cut.width(), 15.0f);
  EXPECT_EQ(cut.height(), 10.0f);
}

TEST(PhBoxTracking, AFollowerFollowsAndSaysWhenItIsLost) {
  auto step = std::make_unique<FakeBoxStep>();
  FakeBoxStep *fake = step.get();
  PhBoxFollower follower(std::move(step));
  std::string error;
  // Nothing to learn outside the picture.
  EXPECT_FALSE(
      follower.start(scene({20, 20, 16, 16}), {200, 20, 16, 16}, error));
  EXPECT_NE(error.find("not in the picture"), std::string::npos);
  ASSERT_TRUE(follower.start(scene({20, 20, 16, 16}), {18, 18, 20, 20}, error));
  EXPECT_TRUE(follower.found());
  ASSERT_TRUE(follower.follow(scene({30, 25, 16, 16}), error));
  EXPECT_TRUE(follower.found());
  EXPECT_EQ(follower.box().x(), 30.0f);
  EXPECT_EQ(follower.score(), -1.0f);
  // Gone: lost, and the box stays where it was last seen.
  ASSERT_TRUE(follower.follow(scene({0, 0, 0, 0}), error));
  EXPECT_FALSE(follower.found());
  EXPECT_EQ(follower.box().x(), 30.0f);
  // Back: found again (the way looked on).
  ASSERT_TRUE(follower.follow(scene({40, 25, 16, 16}), error));
  EXPECT_TRUE(follower.found());
  // A way less sure than the least it may be is lost.
  fake->score = 0.2f;
  follower.setMinScore(0.3f);
  ASSERT_TRUE(follower.follow(scene({42, 25, 16, 16}), error));
  EXPECT_FALSE(follower.found());
  EXPECT_FLOAT_EQ(follower.score(), 0.2f);
}

namespace {

// A YOLOX of people as mmdeploy exports it, 416 square: it sees a person at
// (100, 50)-(200, 250) of its input, and a dog.
class FakePeopleSession final : public PhMlSession {
public:
  bool isValid() const override { return true; }
  std::vector<PhTensorSpec> inputSpecs() const override {
    return {{"input", {1, 3, 416, 416}, PhTensorDType::Float32}};
  }
  std::vector<PhTensorSpec> outputSpecs() const override {
    return {{"dets", {1, -1, 5}, PhTensorDType::Float32},
            {"labels", {1, -1}, PhTensorDType::Int64}};
  }
  PhTensorMap run(const PhTensorMap &) override {
    const float dets[] = {100, 50, 200, 250, 0.9f, 10, 10, 60, 60, 0.95f};
    auto labels = std::make_shared<PhTensor>(std::vector<int64_t>{1, 2},
                                             PhTensorDType::Int64);
    reinterpret_cast<int64_t *>(labels->data())[0] = 0;
    reinterpret_cast<int64_t *>(labels->data())[1] = 16;
    return {{"dets", PhTensor::fromFloats({1, 2, 5}, dets)},
            {"labels", labels}};
  }
};

class FakePeopleBackend final : public PhMlBackend {
public:
  std::string name() const override { return "fakepeople"; }
  std::vector<std::string> supportedExtensions() const override {
    return {".fakepeople"};
  }
  std::unique_ptr<PhMlSession> createSession(const PhModelDesc &) override {
    return std::make_unique<FakePeopleSession>();
  }
};

class PhBoxTrackingFixture : public ::testing::Test {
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
    for (const std::string &name :
         server->getNames(std::string(PhBoxTrackingProvider::kKind)))
      server->remove(PhBoxTrackingProvider::kKind, name);
    server->add(std::make_shared<FakeBoxProvider>());
  }
  void TearDown() override {
    if (_ready && server)
      server->remove(PhBoxTrackingProvider::kKind, "fake");
  }
  // One picture through a node, as the graph runs it.
  static void step(PhAsyncGraphNode &node, std::shared_ptr<PhImage> picture) {
    node.findInput("image")->setValue(PhVariant(picture));
    if (node.prepareJob()) {
      node.runJob();
      node.publishResult();
    }
  }
  static uint64_t pulses(PhGraphNode &node, const char *name) {
    return node.findOutput(name)->revision();
  }

  PhProviderServer *server = nullptr;
};

bool PhBoxTrackingFixture::_ready = false;

} // namespace

TEST_F(PhBoxTrackingFixture, TheServerSaysWhatEachWayNeeds) {
  EXPECT_EQ(phDefaultBoxMethod(), "Fake Box");
  std::string error;
  EXPECT_FALSE(phCreateBoxTracker("Fake Network", {"a.onnx"}, error));
  EXPECT_NE(error.find("needs its head model"), std::string::npos) << error;
  auto step = phCreateBoxTracker("Fake Box", {}, error);
  ASSERT_TRUE(step) << error;
  server->remove(PhBoxTrackingProvider::kKind, "fake");
  PhRectf box(0, 0, 8, 8);
  float score = 0.0f;
  bool found = false;
  EXPECT_FALSE(step->follow(*scene({0, 0, 8, 8}), box, score, found, error));
  EXPECT_NE(error.find("is gone"), std::string::npos) << error;
}

TEST_F(PhBoxTrackingFixture, TrackBoxStartsFromABoxAndSaysWhenItLosesIt) {
  PhTrackBoxNode node;
  node.onAsyncReset();
  // The first box starts it; the second row is not the one taken.
  node.findInput("box")->setValue(boxes({{20, 20, 16, 16}, {90, 60, 10, 10}}));
  uint64_t started = pulses(node, "started"), lost = pulses(node, "lost");
  step(node, scene({20, 20, 16, 16}));
  EXPECT_EQ(node.findOutput("error")->value().toString(), "");
  EXPECT_NE(pulses(node, "started"), started);
  EXPECT_TRUE(node.findOutput("found")->value().toBool());
  step(node, scene({35, 30, 16, 16}));
  auto out = node.findOutput("box")->value().getAs<PhTensor>();
  ASSERT_TRUE(out);
  EXPECT_EQ(rowBox(*out).x(), 35.0f);
  EXPECT_EQ(node.findOutput("score")->value().toDouble(), -1.0);
  EXPECT_TRUE(node.findOutput("image")->value().getAs<PhImage>());

  // A new box while it follows is not taken (a detector's every frame).
  started = pulses(node, "started");
  node.findInput("box")->setValue(boxes({{90, 60, 10, 10}}));
  step(node, scene({40, 30, 16, 16}));
  EXPECT_EQ(pulses(node, "started"), started);
  EXPECT_EQ(rowBox(*node.findOutput("box")->value().getAs<PhTensor>()).x(),
            40.0f);

  // Gone: `lost` once, and the box stays.
  step(node, scene({0, 0, 0, 0}));
  EXPECT_NE(pulses(node, "lost"), lost);
  EXPECT_FALSE(node.findOutput("found")->value().toBool());
  lost = pulses(node, "lost");
  step(node, scene({0, 0, 0, 0}));
  EXPECT_EQ(pulses(node, "lost"), lost);

  // Stopped, the next box starts it again -- the row asked for.
  node.findInput("stop")->receivePulse(PhVariant(1.0));
  step(node, scene({0, 0, 0, 0}));
  EXPECT_FALSE(node.findOutput("box")->value().getAs<PhTensor>());
  node.setRow(1);
  started = pulses(node, "started");
  node.findInput("box")->setValue(boxes({{5, 5, 8, 8}, {90, 60, 12, 12}}));
  step(node, scene({90, 60, 12, 12}));
  EXPECT_NE(pulses(node, "started"), started);
  EXPECT_EQ(rowBox(*node.findOutput("box")->value().getAs<PhTensor>()).x(),
            90.0f);

  // `start` starts again from the box there is, on the same picture.
  node.setRow(0);
  started = pulses(node, "started");
  node.findInput("start")->receivePulse(PhVariant(1.0));
  step(node, scene({90, 60, 12, 12}));
  EXPECT_NE(pulses(node, "started"), started);
  EXPECT_EQ(rowBox(*node.findOutput("box")->value().getAs<PhTensor>()).x(),
            5.0f);
}

TEST_F(PhBoxTrackingFixture, ANetworkWayNeedsItsModelsAndIsLostWhenUnsure) {
  PhTrackBoxNode node;
  node.setMethod("Fake Network");
  EXPECT_TRUE(node.methodNeedsModel());
  EXPECT_TRUE(node.methodNeedsSecondModel());
  EXPECT_TRUE(node.methodScores());
  node.onAsyncReset();
  node.findInput("box")->setValue(boxes({{20, 20, 16, 16}}));
  step(node, scene({20, 20, 16, 16}));
  EXPECT_NE(node.findOutput("error")->value().toString().find("backbone"),
            std::string::npos);

  auto backbone = std::make_shared<PhModelResource>();
  backbone->loadSource("backbone.onnx");
  auto head = std::make_shared<PhModelResource>();
  head->loadSource("head.onnx");
  node.setModel(
      PhRef<PhResource>(std::static_pointer_cast<PhResource>(backbone)));
  node.setSecondModel(
      PhRef<PhResource>(std::static_pointer_cast<PhResource>(head)));
  node.findInput("start")->receivePulse(PhVariant(1.0));
  step(node, scene({20, 20, 16, 16}));
  EXPECT_EQ(node.findOutput("error")->value().toString(), "");
  step(node, scene({25, 20, 16, 16}));
  EXPECT_TRUE(node.findOutput("found")->value().toBool());
  EXPECT_FLOAT_EQ(node.findOutput("score")->value().toDouble(), 0.8);
  node.setMinScore(0.9f);
  step(node, scene({26, 20, 16, 16}));
  EXPECT_FALSE(node.findOutput("found")->value().toBool());
}

TEST_F(PhBoxTrackingFixture, DetectPeopleFindsPeopleAndOnlyPeople) {
  PhTestProviders providers;
  providers.add(std::make_shared<FakePeopleBackend>());
  PhDetectPeopleNode node;
  node.onAsyncReset();
  step(node, scene({0, 0, 0, 0}, 832, 624));
  EXPECT_NE(node.findOutput("error")->value().toString().find("detector"),
            std::string::npos);

  auto model = std::make_shared<PhModelResource>();
  model->loadSource("people.fakepeople");
  node.setModel(PhRef<PhModelResource>(model));
  step(node, scene({0, 0, 0, 0}, 832, 624));
  EXPECT_EQ(node.findOutput("error")->value().toString(), "");
  EXPECT_EQ(node.findOutput("count")->value().toDouble(), 1.0); // not the dog
  const auto people = node.findOutput("people")->value().getAs<PhTensor>();
  ASSERT_TRUE(people);
  EXPECT_EQ(people->shape(), (std::vector<int64_t>{1, 5}));
  // The picture is twice the model's input: the box is twice as big.
  const PhRectf box = rowBox(*people);
  EXPECT_FLOAT_EQ(box.x(), 200.0f);
  EXPECT_FLOAT_EQ(box.y(), 100.0f);
  EXPECT_FLOAT_EQ(box.width(), 200.0f);
  EXPECT_FLOAT_EQ(box.height(), 400.0f);
  const auto mask = node.findOutput("mask")->value().getAs<PhImage>();
  ASSERT_TRUE(mask);
  EXPECT_EQ(mask->format(), PhPixelFormat::R8);
  EXPECT_EQ(mask->width(), 832);
  EXPECT_EQ(mask->data()[300 * 832 + 300], 255);
  EXPECT_EQ(mask->data()[300 * 832 + 100], 0);
  // As Track Box takes it: the person is followed.
  PhTrackBoxNode track;
  track.onAsyncReset();
  track.findInput("box")->setValue(node.findOutput("people")->value());
  step(track, scene({200, 100, 200, 400}, 832, 624));
  EXPECT_TRUE(track.findOutput("found")->value().toBool());
}
