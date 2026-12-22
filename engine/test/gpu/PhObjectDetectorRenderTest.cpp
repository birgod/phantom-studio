#include <PhEngine.hpp>
#include <codec/PhCodecs.hpp>
#include <core/PhImage.hpp>
#include <core/PhImageOps.hpp>
#include <gpu/PhGpuServer.hpp>
#include <graph/PhGraphPort.hpp>
#include <ml/PhMlBackend.hpp>
#include <ml/PhTensor.hpp>
#include <resource/ml/PhModelResource.hpp>
#include <resource/texture/PhImageTextureResource.hpp>
#include <resource/texture/PhRenderTextureResource.hpp>
#include <scene/2d/PhNode2d.hpp>
#include <scene/2d/PhScene2d.hpp>
#include <scene/2d/components/PhCameraComponent2d.hpp>
#include <scene/2d/components/PhCountingLineComponent2d.hpp>
#include <scene/2d/components/PhDetectionTrackerComponent2d.hpp>
#include <scene/2d/components/PhObjectDetectorComponent2d.hpp>
#include <scene/2d/components/PhSpriteComponent2d.hpp>
#include <scene/PhSceneRuntime.hpp>
#include <scene/PhSceneServer.hpp>
#include <scene/graph/nodes/cv/PhLineCrossingsNode.hpp>
#include <serialization/PhArchive.hpp>
#include "PhTestProviders.hpp"

#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <fstream>
#include <functional>
#include <future>
#include <iterator>
#include <mutex>
#include <stop_token>
#include <thread>

#include <gtest/gtest.h>

// A detector on a 2D scene's camera: the scene's runtime draws the camera's
// picture, the component reads it back and runs the model, and what it finds
// lands where the camera sees it. The model is a stand-in that finds what is
// red, as YOLOX would say it.
namespace {

constexpr const char *kScenePath = "scenes/detect.scene";
constexpr int kSide = 64;
constexpr int kAnchors = 8 * 8 + 4 * 4 + 2 * 2;

// Finds the red in its picture and says it as the raw head says a person: one
// anchor of the coarsest grid, the box in its cells.
class RedSession final : public PhMlSession {
public:
  explicit RedSession(std::atomic<int> &runs) : _runs(runs) {}
  bool isValid() const override { return true; }
  std::vector<PhTensorSpec> inputSpecs() const override {
    return {{"images", {1, 3, kSide, kSide}, PhTensorDType::Float32}};
  }
  std::vector<PhTensorSpec> outputSpecs() const override {
    return {{"output", {1, kAnchors, 85}, PhTensorDType::Float32}};
  }
  PhTensorMap run(const PhTensorMap &inputs) override {
    ++_runs;
    const float *p = inputs.at("images")->floatData();
    const size_t plane = static_cast<size_t>(kSide) * kSide;
    int x0 = kSide, y0 = kSide, x1 = -1, y1 = -1;
    for (int y = 0; y < kSide; ++y)
      for (int x = 0; x < kSide; ++x) {
        const size_t i = static_cast<size_t>(y) * kSide + x;
        // BGR: red is the third plane.
        if (p[2 * plane + i] > 200.0f && p[plane + i] < 60.0f && p[i] < 60.0f) {
          x0 = std::min(x0, x);
          y0 = std::min(y0, y);
          x1 = std::max(x1, x + 1);
          y1 = std::max(y1, y + 1);
        }
      }
    auto head = PhTensor::zeros({1, kAnchors, 85});
    if (x1 > x0) {
      const float cx = (x0 + x1) * 0.5f, cy = (y0 + y1) * 0.5f;
      const int gx = static_cast<int>(cx / 32), gy = static_cast<int>(cy / 32);
      float *r = head->floatData() + (64 + 16 + gy * 2 + gx) * 85;
      r[0] = cx / 32 - gx;
      r[1] = cy / 32 - gy;
      r[2] = std::log((x1 - x0) / 32.0f);
      r[3] = std::log((y1 - y0) / 32.0f);
      r[4] = 0.9f;
      r[5] = 0.9f;
    }
    return {{"output", head}};
  }

private:
  std::atomic<int> &_runs;
};

class RedBackend final : public PhMlBackend {
public:
  std::atomic<int> runs{0};
  std::string name() const override { return "fakeyolox"; }
  std::vector<std::string> supportedExtensions() const override {
    return {".fakeyolox"};
  }
  std::unique_ptr<PhMlSession> createSession(const PhModelDesc &) override {
    return std::make_unique<RedSession>(runs);
  }
};

class PhObjectDetectorRender : public ::testing::Test {
protected:
  static bool _engineReady;
  PhSceneServer *_scenes = nullptr;
  std::unique_ptr<PhTestProviders> _providers;
  std::shared_ptr<RedBackend> _backend;
  std::shared_ptr<PhScene2d> _scene;
  PhCameraComponent2d *_camera = nullptr;
  PhNode2d *_card = nullptr;
  PhObjectDetectorComponent2d *_detector = nullptr;
  std::shared_ptr<PhImageTextureResource> _red;
  std::shared_ptr<PhModelResource> _model;

  static void SetUpTestSuite() {
    _engineReady = PhEngine::instance().initialize();
  }
  static void TearDownTestSuite() {
    if (_engineReady)
      PhEngine::instance().finalize();
  }

  void SetUp() override {
    if (!_engineReady)
      GTEST_SKIP() << "engine init failed (no display/GPU)";
    auto *gs = PhEngine::instance().findSubsystem<PhGpuServer>();
    if (!gs || !gs->device())
      GTEST_SKIP() << "no GPU";
    _scenes = PhEngine::instance().findSubsystem<PhSceneServer>();
    ASSERT_TRUE(_scenes);
    _backend = std::make_shared<RedBackend>();
    _providers = std::make_unique<PhTestProviders>();
    _providers->add(_backend);
    build();
  }

  void TearDown() override {
    if (!_engineReady || !_scenes)
      return;
    _scenes->unregisterScene(kScenePath);
    _scene.reset();
    _providers.reset();
  }

  // A camera seeing [-1, 1] both ways in 64 pixels, and a red half-unit card
  // at (0.5, 0.5): pixels 40..56 across, 8..24 down.
  void build() {
    _scene = std::make_shared<PhScene2d>();
    auto *cameraNode = _scene->createNode("Camera");
    auto camera = std::make_shared<PhCameraComponent2d>();
    camera->setSize(1.0f);
    camera->setResolution({kSide, kSide});
    camera->setBackgroundColor(PhColor(0.0f, 0.0f, 0.0f, 1.0f));
    _camera = camera.get();
    cameraNode->addComponent(std::move(camera));

    PhImage image(8, 8, PhPixelFormat::RGBA8);
    for (int y = 0; y < 8; ++y)
      for (int x = 0; x < 8; ++x)
        image.setPixel(x, y, PhColor(1.0f, 0.0f, 0.0f, 1.0f));
    _red = std::make_shared<PhImageTextureResource>();
    _red->pushImage(std::make_shared<PhImage>(std::move(image)));
    _red->update();
    _card = _scene->createNode("Card");
    _card->setPosition({0.5f, 0.5f});
    auto sprite = std::make_shared<PhSpriteComponent2d>();
    sprite->setPixelsPerUnit(16.0f);
    sprite->setTexture(PhRef<PhTextureResource>(_red));
    _card->addComponent(std::move(sprite));

    _model = std::make_shared<PhModelResource>();
    _model->loadSource("red.fakeyolox");
    auto detector = std::make_shared<PhObjectDetectorComponent2d>();
    detector->setModel(PhRef<PhModelResource>(_model));
    _detector = detector.get();
    cameraNode->addComponent(std::move(detector));

    ASSERT_TRUE(_scenes->registerScene(kScenePath, _scene));
    ASSERT_TRUE(_scenes->loadScene(_scenes->getSceneId(kScenePath)));
  }

  std::shared_ptr<PhSceneRuntime> runtime() {
    return _scenes->findRuntimeForSceneId(_scenes->getSceneId(kScenePath));
  }

  void steps(int count) {
    for (int i = 0; i < count; ++i) {
      runtime()->update();
      std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
  }

  // Steps the scene until `done`, a few seconds at most.
  bool stepUntil(const std::function<bool()> &done) {
    auto rt = runtime();
    if (!rt)
      return false;
    const auto until =
        std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (std::chrono::steady_clock::now() < until) {
      rt->update();
      if (done())
        return true;
      std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    return false;
  }

  void edit(const std::function<void()> &change) {
    auto rt = runtime();
    ASSERT_NE(rt, nullptr);
    ASSERT_TRUE(rt->runTaskSync([&](PhScene &) { change(); }));
  }

  PhVector2f centreInWorld(const PhDetection &d) const {
    return _camera->pixelToWorld({d.x + d.width * 0.5f, d.y + d.height * 0.5f});
  }
};

bool PhObjectDetectorRender::_engineReady = false;

// A camera's picture as a sprite shows it: black, with a red square whose
// top-left corner is at (x, y).
std::shared_ptr<PhImage> squareAt(int x, int y, int side = 12) {
  auto image = std::make_shared<PhImage>(kSide, kSide, PhPixelFormat::RGBA8);
  for (int py = 0; py < kSide; ++py)
    for (int px = 0; px < kSide; ++px) {
      const bool red = px >= x && px < x + side && py >= y && py < y + side;
      image->setPixel(px, py,
                      red ? PhColor(1.0f, 0.0f, 0.0f, 1.0f)
                          : PhColor(0.0f, 0.0f, 0.0f, 1.0f));
    }
  return image;
}

} // namespace

// What the camera sees is found, in its pixels, and its pixelToWorld puts it
// where the card is; the card moved is found where it went.
TEST_F(PhObjectDetectorRender, FindsWhatTheCameraSeesWhereItIs) {
  ASSERT_TRUE(stepUntil([&] { return _detector->count() > 0; }))
      << _detector->status().message;
  auto found = _detector->detections();
  ASSERT_EQ(found.size(), 1u);
  EXPECT_EQ(found[0].label, 0);
  EXPECT_NEAR(found[0].score, 0.81f, 1e-4f);
  EXPECT_NEAR(found[0].x, 40.0f, 1.5f);
  EXPECT_NEAR(found[0].y, 8.0f, 1.5f);
  EXPECT_NEAR(found[0].width, 16.0f, 2.0f);
  EXPECT_NEAR(found[0].height, 16.0f, 2.0f);
  EXPECT_NEAR(centreInWorld(found[0]).x(), 0.5f, 0.05f);
  EXPECT_NEAR(centreInWorld(found[0]).y(), 0.5f, 0.05f);
  EXPECT_EQ(_detector->summary(), "person 0.81");

  edit([&] { _card->setPosition({-0.5f, -0.25f}); });
  ASSERT_TRUE(stepUntil([&] {
    const auto now = _detector->detections();
    return now.size() == 1 && centreInWorld(now[0]).x() < 0.0f;
  }));
  found = _detector->detections();
  EXPECT_NEAR(centreInWorld(found[0]).x(), -0.5f, 0.05f);
  EXPECT_NEAR(centreInWorld(found[0]).y(), -0.25f, 0.05f);
}

// A scene holding still is not looked at again: only a new picture is.
TEST_F(PhObjectDetectorRender, AStillSceneIsNotLookedAtAgain) {
  ASSERT_TRUE(stepUntil([&] { return _detector->framesDetected() > 0; }));
  // Whatever was on its way settles.
  steps(40);
  const int runs = _backend->runs.load();
  steps(40);
  EXPECT_EQ(_backend->runs.load(), runs);

  edit([&] { _card->setPosition({0.0f, 0.0f}); });
  EXPECT_TRUE(stepUntil([&] { return _backend->runs.load() > runs; }));
}

// The classes asked for are kept, the others not; with nothing to look with,
// it says what it needs.
TEST_F(PhObjectDetectorRender, KeepsOnlyTheClassesAskedFor) {
  edit([&] { _detector->setClasses("car, dog"); });
  // The first answer may be of a look begun before the classes were asked for.
  ASSERT_TRUE(stepUntil([&] {
    return _detector->framesDetected() > 0 && _detector->count() == 0;
  }));

  edit([&] {
    _detector->setClasses(" Person ");
    _card->setPosition({0.25f, 0.0f});
  });
  EXPECT_TRUE(stepUntil([&] { return _detector->count() == 1; }));

  edit([&] { _detector->setModel({}); });
  steps(2);
  EXPECT_EQ(_detector->count(), 0);
  EXPECT_NE(_detector->status().message.find("model"), std::string::npos);
}

// The scene ends the detector's thread while it holds the GPU, which the thread
// may be waiting for to read its picture.
TEST_F(PhObjectDetectorRender, AThreadWaitingForTheGpuCanBeEnded) {
  PhRenderTextureResource target;
  target.setSize(8, 8);
  std::stop_source stop;
  std::future<bool> read;
  {
    std::lock_guard gpu(PhGpuServer::renderMutex());
    read = std::async(std::launch::async, [&] {
      return target.acquireImage(stop.get_token()) != nullptr;
    });
    EXPECT_EQ(read.wait_for(std::chrono::milliseconds(30)),
              std::future_status::timeout);
    stop.request_stop();
    EXPECT_EQ(read.wait_for(std::chrono::seconds(5)),
              std::future_status::ready);
  }
  EXPECT_FALSE(read.get());
}

// Megvii's yolox_s.onnx through the whole path -- the scene's runtime drawing
// a picture through a camera, the read-back, the model -- against the demo's
// steps in Python on the picture itself (yolox_ref.py). The picture fills the
// camera pixel for pixel. Set PHANTOM_YOLOX_MODEL, PHANTOM_YOLOX_IMAGE and
// PHANTOM_YOLOX_REFERENCE.
TEST_F(PhObjectDetectorRender, TheModelFindsInTheCameraWhatTheDemoFound) {
  const char *model = std::getenv("PHANTOM_YOLOX_MODEL");
  const char *picturePath = std::getenv("PHANTOM_YOLOX_IMAGE");
  const char *referencePath = std::getenv("PHANTOM_YOLOX_REFERENCE");
  if (!model || !picturePath || !referencePath)
    GTEST_SKIP() << "PHANTOM_YOLOX_* are not set";
  PhImage picture;
  PhReadImage(picturePath, picture);
  ASSERT_TRUE(picture.isValid());
  auto texture = std::make_shared<PhImageTextureResource>();
  texture->setMinFilter(PhTextureFilter::Nearest);
  texture->setMagFilter(PhTextureFilter::Nearest);
  // Grey or not, as the GPU shows it.
  texture->pushImage(PhImageOps::convert(picture, PhPixelFormat::RGBA8));
  {
    // Uploaded while the detector reads its camera back on its own thread:
    // under the lock every GPU submission takes.
    std::lock_guard lock(PhGpuServer::renderMutex());
    texture->update();
  }
  auto real = std::make_shared<PhModelResource>();
  real->loadSource(model);
  edit([&] {
    _camera->setResolution({picture.width(), picture.height()});
    _card->setPosition({0.0f, 0.0f});
    auto *sprite = _card->getComponent<PhSpriteComponent2d>();
    sprite->setTexture(PhRef<PhTextureResource>(texture));
    // Two units high, as the camera sees.
    sprite->setPixelsPerUnit(picture.height() / 2.0f);
    _detector->setModel(PhRef<PhModelResource>(real));
  });
  ASSERT_TRUE(stepUntil([&] {
    return _detector->count() > 0 &&
           _detector->detections().front().width > 20.0f;
  })) << _detector->status().message;
  // The red stand-in may have answered first; the real one's answer settles.
  steps(40);

  const auto found = _detector->detections();
  const auto reference = PhArchive::fromJson(std::string(
      std::istreambuf_iterator<char>(std::ifstream(referencePath).rdbuf()),
      {}));
  const auto &expected = reference["detections"];
  ASSERT_EQ(found.size(), expected.size()) << _detector->summary();
  for (size_t i = 0; i < found.size(); ++i) {
    const auto &e = expected[i];
    EXPECT_EQ(found[i].label, e["label"].as<int>()) << i;
    EXPECT_NEAR(found[i].score, e["score"].as<float>(), 0.03f) << i;
    EXPECT_NEAR(found[i].x, e["x"].as<float>(), 3.0f) << i;
    EXPECT_NEAR(found[i].y, e["y"].as<float>(), 3.0f) << i;
    EXPECT_NEAR(found[i].width, e["width"].as<float>(), 3.0f) << i;
    EXPECT_NEAR(found[i].height, e["height"].as<float>(), 3.0f) << i;
  }
}

// A sprite's pixels are where it draws them: x right and y down from its
// top-left corner, mirrored with it.
TEST_F(PhObjectDetectorRender, ASpritesPixelsAreWhereItDrawsThem) {
  auto *sprite = _card->getComponent<PhSpriteComponent2d>();
  ASSERT_TRUE(stepUntil([&] { return sprite->pictureSize().x() == 8; }));
  // 8 pixels at 16 a unit about (0.5, 0.5).
  PhVector2f p = sprite->pixelToWorld({0.0f, 0.0f});
  EXPECT_NEAR(p.x(), 0.25f, 1e-5f);
  EXPECT_NEAR(p.y(), 0.75f, 1e-5f);
  p = sprite->pixelToWorld({8.0f, 8.0f});
  EXPECT_NEAR(p.x(), 0.75f, 1e-5f);
  EXPECT_NEAR(p.y(), 0.25f, 1e-5f);
  const PhVector2f back = sprite->worldToPixel({0.3f, 0.6f});
  p = sprite->pixelToWorld(back);
  EXPECT_NEAR(p.x(), 0.3f, 1e-5f);
  EXPECT_NEAR(p.y(), 0.6f, 1e-5f);

  edit([&] { sprite->setFlipX(true); });
  p = sprite->pixelToWorld({0.0f, 0.0f});
  EXPECT_NEAR(p.x(), 0.75f, 1e-5f);
  EXPECT_NEAR(p.y(), 0.75f, 1e-5f);
}

// A detector on a sprite looks at the sprite's own picture, at its pixels --
// not at what a camera draws -- and puts what it finds where the sprite is.
TEST_F(PhObjectDetectorRender, ADetectorOnASpriteLooksAtItsPicture) {
  PhObjectDetectorComponent2d *detector = nullptr;
  edit([&] {
    auto made = std::make_shared<PhObjectDetectorComponent2d>();
    made->setModel(PhRef<PhModelResource>(_model));
    detector = made.get();
    _card->addComponent(std::move(made));
  });
  ASSERT_TRUE(stepUntil([&] { return detector->count() > 0; }))
      << detector->status().message;
  const auto found = detector->detections();
  ASSERT_EQ(found.size(), 1u);
  EXPECT_EQ(detector->pictureSize().x(), 8);
  EXPECT_NEAR(found[0].x, 0.0f, 0.5f);
  EXPECT_NEAR(found[0].y, 0.0f, 0.5f);
  EXPECT_NEAR(found[0].width, 8.0f, 0.5f);
  EXPECT_NEAR(found[0].height, 8.0f, 0.5f);
  const PhVector2f centre =
      detector->pixelToWorld({found[0].x + 0.5f * found[0].width,
                              found[0].y + 0.5f * found[0].height});
  EXPECT_NEAR(centre.x(), 0.5f, 0.02f);
  EXPECT_NEAR(centre.y(), 0.5f, 0.02f);
}

// A gate as a scene: a camera's picture as a sprite, the detector and the
// tracker on it, and a line under it. Something going up the picture across
// the line goes the arrow's way (the line node's +y) and counts once as
// entering; coming back down, once as leaving.
TEST_F(PhObjectDetectorRender, ALineOverASpriteCountsWhatCrossesIt) {
  auto moving = std::make_shared<PhImageTextureResource>();
  PhObjectDetectorComponent2d *detector = nullptr;
  PhDetectionTrackerComponent2d *tracker = nullptr;
  PhCountingLineComponent2d *line = nullptr;
  edit([&] {
    moving->pushImage(squareAt(26, 48));
    // Out of the camera's sight: what it sees stays as it was.
    auto *gate = _scene->createNode("Gate");
    gate->setPosition({3.0f, 0.0f});
    auto sprite = std::make_shared<PhSpriteComponent2d>();
    sprite->setPixelsPerUnit(32.0f);
    sprite->setTexture(PhRef<PhTextureResource>(moving));
    gate->addComponent(std::move(sprite));
    auto found = std::make_shared<PhObjectDetectorComponent2d>();
    found->setModel(PhRef<PhModelResource>(_model));
    found->setMinScore(0.1f);
    detector = found.get();
    gate->addComponent(std::move(found));
    auto follows = std::make_shared<PhDetectionTrackerComponent2d>();
    // The pictures come as fast as the test steps, not at a camera's rate.
    follows->setFixedStep(1.0f / 30.0f);
    tracker = follows.get();
    gate->addComponent(std::move(follows));
    // Across the whole picture, through its middle.
    auto *lineNode = gate->createChild("Line");
    auto counts = std::make_shared<PhCountingLineComponent2d>();
    counts->setLength(2.0f);
    counts->setMargin(2.0f);
    counts->setClasses("person");
    line = counts.get();
    lineNode->addComponent(std::move(counts));
  });

  // What a graph hears of the line: each crossing once, by its event and
  // class -- what goes to the web page as insertAction.
  PhLineCrossingsNode crossings;
  std::vector<std::string> heard;
  uint64_t seenCrossed = crossings.findOutput("crossed")->revision();
  const auto listen = [&] {
    // A few frames: one crossing comes out a frame.
    for (int i = 0; i < 3; ++i) {
      crossings.process();
      if (const uint64_t r = crossings.findOutput("crossed")->revision();
          r != seenCrossed) {
        seenCrossed = r;
        heard.push_back(crossings.findOutput("event")->value().toString() +
                        " " +
                        crossings.findOutput("label")->value().toString());
      }
    }
  };
  const auto show = [&](int y) {
    const int before = tracker->steps();
    edit([&] { moving->pushImage(squareAt(26, y)); });
    const bool stepped = stepUntil([&] { return tracker->steps() > before; });
    listen();
    return stepped;
  };
  ASSERT_TRUE(stepUntil([&] { return tracker->steps() > 0; }))
      << detector->status().message;
  // Named by the line's node: the Counting Line on it.
  crossings.setLine(line->node()->id());
  listen();
  EXPECT_EQ(crossings.findOutput("error")->value().toString(), "");
  const auto [start, end] = line->pixelLine();
  EXPECT_NEAR(start.y(), 32.0f, 0.01f);
  EXPECT_NEAR(end.y(), 32.0f, 0.01f);
  EXPECT_NEAR(std::abs(end.x() - start.x()), 64.0f, 0.01f);

  for (int y = 44; y >= 4; y -= 4)
    ASSERT_TRUE(show(y)) << y << ": " << detector->status().message;
  EXPECT_EQ(tracker->count(), 1) << tracker->summary();
  EXPECT_EQ(line->forwardCount(), 1) << line->summary();
  EXPECT_EQ(line->backwardCount(), 0);
  EXPECT_EQ(line->crossings(), 1);
  EXPECT_EQ(line->lastLabel(), "person");
  EXPECT_EQ(line->lastEvent(), "enter");

  for (int y = 8; y <= 48; y += 4)
    ASSERT_TRUE(show(y)) << y << ": " << detector->status().message;
  EXPECT_EQ(line->forwardCount(), 1);
  EXPECT_EQ(line->backwardCount(), 1) << line->summary();
  EXPECT_EQ(line->crossings(), 2);
  EXPECT_EQ(line->lastEvent(), "exit");
  EXPECT_EQ(line->net(), 0);
  EXPECT_EQ(heard, (std::vector<std::string>{"enter person", "exit person"}));
  EXPECT_DOUBLE_EQ(crossings.findOutput("forwardCount")->value().toReal(), 1.0);

  // The picture for a stream: the detector's, with the line painted across
  // its middle (yellow) and the track's box.
  EXPECT_FALSE(tracker->picture());
  edit([&] { tracker->setDrawPicture(true); });
  std::shared_ptr<PhImage> painted;
  edit([&] { painted = tracker->picture(); });
  ASSERT_TRUE(painted);
  ASSERT_EQ(painted->width(), kSide);
  const PhColor onLine = painted->getPixel(2, 32);
  EXPECT_GT(onLine.r, 0.9f);
  EXPECT_GT(onLine.g, 0.8f);
  EXPECT_LT(onLine.b, 0.2f);
  // Asked again with nothing new: the same picture, not painted again.
  std::shared_ptr<PhImage> again;
  edit([&] { again = tracker->picture(); });
  EXPECT_EQ(again, painted);
}

// A model trained on its own classes: the names written on the model asset
// are what the detector keeps by and says. The stand-in's class 0 is a "kei"
// here, not COCO's person.
TEST_F(PhObjectDetectorRender, SaysTheClassesTheModelAssetNames) {
  edit([&] {
    _model->setClassNames("kei\ntrailer");
    _detector->setClasses("kei");
  });
  ASSERT_TRUE(stepUntil([&] { return _detector->count() > 0; }))
      << _detector->status().message;
  EXPECT_EQ(_detector->summary(), "kei 0.81");
  EXPECT_EQ(_detector->classesInfo(), "kei, trailer");

  // Kept by the model's names: COCO's "person" is not one of them.
  edit([&] {
    _detector->setClasses("person");
    _card->setPosition({0.25f, 0.0f});
  });
  ASSERT_TRUE(stepUntil([&] {
    return _detector->framesDetected() > 1 && _detector->count() == 0;
  }));
}
