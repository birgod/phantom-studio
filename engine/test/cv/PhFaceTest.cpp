#include "PhEngine.hpp"
#include "core/PhFrameStamp.hpp"
#include "core/PhImage.hpp"
#include "core/PhProviderServer.hpp"
#include "core/PhTensor.hpp"
#include "cv/PhFaceAnalysis.hpp"
#include "cv/PhFaceProvider.hpp"
#include "cv/PhFaceTracking.hpp"
#include "resource/cv/PhFaceTrackerResource.hpp"
#include "scene/graph/PhGraphPort.hpp"
#include "scene/graph/nodes/cv/PhDetectFacesNode.hpp"
#include "scene/graph/nodes/device/PhFaceSensorNode.hpp"
#include "serialization/PhReflectionArchive.hpp"

#include <atomic>
#include <chrono>
#include <cmath>
#include <functional>
#include <numbers>
#include <thread>

#include <gtest/gtest.h>

namespace {

constexpr float kDegrees = std::numbers::pi_v<float> / 180.0f;

// A face's 68 points as far as the measures read them, drawn by hand: the
// eyes 64 apart, `open` the eyes' height over their width, `mouth` the lips
// apart, `smile` the corners above the lips, `brows` their inner ends above
// the eyes -- each in eye spans -- turned `roll` degrees, `scale` pixels to a
// unit, about `centre`.
PhFace face68(float open = 0.30f, float mouth = 0.01f, float smile = 0.0f,
              float brows = 0.24f, float roll = 0.0f, float scale = 1.0f,
              PhVector2f centre = PhVector2f(320.0f, 240.0f)) {
  std::vector<PhVector2f> p(68, PhVector2f(0.0f, 40.0f));
  const float h = open * 14.0f;
  for (const float side : {-1.0f, 1.0f}) {
    const int base = side < 0 ? 36 : 42;
    const float cx = 32.0f * side;
    // Left to right in the picture, as iBUG has them: the right eye's outer
    // corner first, the left eye's inner.
    p[base + 0] = PhVector2f(cx - 14.0f, 0.0f);
    p[base + 1] = PhVector2f(cx - 5.0f, -h);
    p[base + 2] = PhVector2f(cx + 5.0f, -h);
    p[base + 3] = PhVector2f(cx + 14.0f, 0.0f);
    p[base + 4] = PhVector2f(cx + 5.0f, h);
    p[base + 5] = PhVector2f(cx - 5.0f, h);
  }
  p[48] = PhVector2f(-27.0f, 70.0f - smile * 64.0f);
  p[54] = PhVector2f(27.0f, 70.0f - smile * 64.0f);
  p[62] = PhVector2f(0.0f, 70.0f - mouth * 32.0f);
  p[66] = PhVector2f(0.0f, 70.0f + mouth * 32.0f);
  p[21] = PhVector2f(-18.0f, -brows * 64.0f);
  p[22] = PhVector2f(18.0f, -brows * 64.0f);
  p[17] = PhVector2f(-46.0f, -0.13f * 64.0f);
  p[26] = PhVector2f(46.0f, -0.13f * 64.0f);
  p[30] = PhVector2f(0.0f, 40.0f);
  p[8] = PhVector2f(0.0f, 120.0f);
  const float c = std::cos(roll * kDegrees), s = std::sin(roll * kDegrees);
  PhFace face;
  face.layout = PhFaceLandmarks::Ibug68;
  for (PhVector2f &point : p)
    point = centre + PhVector2f(c * point.x() - s * point.y(),
                                s * point.x() + c * point.y()) *
                         scale;
  face.landmarks = p;
  face.x = centre.x() - 70.0f * scale;
  face.y = centre.y() - 60.0f * scale;
  face.width = face.height = 140.0f * scale;
  return face;
}

PhCameraIntrinsics lens() {
  PhCameraIntrinsics k;
  k.width = 1280;
  k.height = 720;
  k.fx = k.fy = 900.0f;
  k.cx = 639.5f;
  k.cy = 359.5f;
  return k;
}

PhQuaternionf turn(float yaw, float pitch, float roll) {
  return PhQuaternionf(PhVector3f(0, 1, 0), yaw * kDegrees) *
         PhQuaternionf(PhVector3f(1, 0, 0), pitch * kDegrees) *
         PhQuaternionf(PhVector3f(0, 0, 1), roll * kDegrees);
}

// The average face at a pose, seen through a lens.
PhFace seenAt(const PhQuaternionf &rotation, const PhVector3f &position) {
  PhFace face;
  face.layout = PhFaceLandmarks::Points5;
  for (const PhVector3f &point : phAverageFace5())
    face.landmarks.push_back(lens().project(rotation * point + position));
  face.x = face.landmarks[0].x() - 40.0f;
  face.y = face.landmarks[0].y() - 40.0f;
  face.width = face.height = 120.0f;
  return face;
}

float angleBetween(const PhQuaternionf &a, const PhQuaternionf &b) {
  const float dot =
      std::abs(a.w() * b.w() + a.x() * b.x() + a.y() * b.y() + a.z() * b.z());
  return 2.0f * std::acos(std::min(1.0f, dot)) / kDegrees;
}

PhFace box(float x, float y, float size = 100.0f) {
  PhFace face;
  face.x = x;
  face.y = y;
  face.width = face.height = size;
  return face;
}

constexpr int64_t kSecond = 1'000'000'000;

} // namespace

// ── What the points say ─────────────────────────────────────────────────────

TEST(PhFaceAnalysis, AFaceAtRestHasNoExpression) {
  const auto measures = phFaceMeasures(face68());
  ASSERT_TRUE(measures);
  for (const auto &[name, weight] : phFaceExpressions(*measures))
    EXPECT_LT(weight, 0.05f) << name;
}

TEST(PhFaceAnalysis, ExpressionsFollowThePoints) {
  const auto shut = phFaceExpressions(*phFaceMeasures(face68(0.08f)));
  EXPECT_GT(shut.at("eyeBlinkLeft"), 0.9f);
  EXPECT_GT(shut.at("eyeBlinkRight"), 0.9f);
  const auto open = phFaceExpressions(*phFaceMeasures(face68(0.30f, 0.4f)));
  EXPECT_NEAR(open.at("jawOpen"), 0.78f, 0.02f);
  EXPECT_LT(open.at("eyeBlinkLeft"), 0.05f);
  const auto smiling =
      phFaceExpressions(*phFaceMeasures(face68(0.30f, 0.01f, 0.1f)));
  EXPECT_GE(smiling.at("mouthSmileLeft"), 0.55f);
  EXPECT_GE(smiling.at("mouthSmileRight"), 0.55f);
  const auto raised =
      phFaceExpressions(*phFaceMeasures(face68(0.30f, 0.01f, 0.0f, 0.36f)));
  EXPECT_GT(raised.at("browInnerUp"), 0.95f);
}

TEST(PhFaceAnalysis, AHeadTiltedOrFurtherReadsTheSame) {
  const auto upright = *phFaceMeasures(face68(0.2f, 0.3f, 0.05f, 0.4f));
  const auto tilted =
      *phFaceMeasures(face68(0.2f, 0.3f, 0.05f, 0.4f, 25.0f, 0.5f));
  EXPECT_NEAR(tilted.eyeOpenLeft, upright.eyeOpenLeft, 1e-3f);
  EXPECT_NEAR(tilted.mouthOpen, upright.mouthOpen, 1e-3f);
  EXPECT_NEAR(tilted.smileRight, upright.smileRight, 1e-3f);
  EXPECT_NEAR(tilted.browInnerLeft, upright.browInnerLeft, 1e-3f);
}

TEST(PhFaceAnalysis, ThisPersonsFaceAtRestIsTheirZero) {
  // Someone whose eyes are narrow at rest is not half blinking.
  const PhFaceMeasures narrow = *phFaceMeasures(face68(0.18f));
  EXPECT_GT(phFaceExpressions(narrow).at("eyeBlinkLeft"), 0.3f);
  EXPECT_LT(phFaceExpressions(narrow, narrow).at("eyeBlinkLeft"), 0.01f);
}

TEST(PhFaceAnalysis, AMirrorSwapsTheSides) {
  const auto mirrored = phMirrorFaceExpressions(
      {{"eyeBlinkLeft", 1.0f}, {"eyeBlinkRight", 0.0f}, {"jawOpen", 0.5f}});
  EXPECT_EQ(mirrored.at("eyeBlinkRight"), 1.0f);
  EXPECT_EQ(mirrored.at("eyeBlinkLeft"), 0.0f);
  EXPECT_EQ(mirrored.at("jawOpen"), 0.5f);
}

TEST(PhFaceAnalysis, FivePointsFromSixtyEight) {
  const PhFace face = face68();
  const auto five = phFacePoints5(face);
  ASSERT_TRUE(five);
  // The face's right eye is on the left of the picture.
  EXPECT_NEAR((*five)[0].x(), 320.0f - 32.0f, 1e-3f);
  EXPECT_NEAR((*five)[1].x(), 320.0f + 32.0f, 1e-3f);
  EXPECT_EQ((*five)[3], face.landmarks[48]);
  PhFace dlibFive;
  dlibFive.layout = PhFaceLandmarks::EyeCorners5;
  dlibFive.landmarks.assign(5, PhVector2f::Zero());
  EXPECT_FALSE(phFacePoints5(dlibFive));
  EXPECT_TRUE(phFaceEyes(dlibFive));
}

TEST(PhFaceAnalysis, TheHeadIsWhereItsPointsSayAtAnyTurn) {
  const PhVector3f at(0.12f, -0.05f, 0.85f);
  for (const auto &angles :
       {PhVector3f(0, 0, 0), PhVector3f(25, -10, 5), PhVector3f(-40, 15, -12),
        PhVector3f(10, 25, 20)}) {
    const PhQuaternionf truth = turn(angles.x(), angles.y(), angles.z());
    const auto pose = phSolveHeadPose(seenAt(truth, at), lens());
    ASSERT_TRUE(pose);
    EXPECT_LT(angleBetween(pose->rotation, truth), 0.5f)
        << angles.x() << " " << angles.y() << " " << angles.z();
    EXPECT_LT((pose->position - at).norm(), 0.003f);
    EXPECT_LT(pose->error, 0.05f);
  }
}

TEST(PhFaceAnalysis, AHeadFacingTheCameraLooksBackDownTheScene) {
  // As a Pose sensor reports it: in front of the camera, up, looking back at
  // it -- down the scene's -z.
  const PhQuaternionf facing = phHeadRotationInScene(PhQuaternionf::Identity());
  EXPECT_LT((facing * PhVector3f(0, 0, 1) - PhVector3f(0, 0, -1)).norm(),
            1e-5f);
  EXPECT_LT((facing * PhVector3f(0, 1, 0) - PhVector3f(0, 1, 0)).norm(), 1e-5f);
  const PhVector3f place = phHeadPositionInScene(PhVector3f(0.1f, 0.2f, 1.0f));
  EXPECT_EQ(place, PhVector3f(0.1f, -0.2f, 1.0f));
  // Turned to the picture's right: in the scene, its forward swings to +x.
  const PhQuaternionf turned = phHeadRotationInScene(turn(-30.0f, 0.0f, 0.0f));
  EXPECT_GT((turned * PhVector3f(0, 0, 1)).x(), 0.4f);
  const PhVector3f angles = phHeadAngles(turn(-30.0f, 0.0f, 0.0f));
  EXPECT_NEAR(angles.x(), 30.0f, 1e-3f);
  EXPECT_NEAR(angles.y(), 0.0f, 1e-3f);
}

// ── People ─────────────────────────────────────────────────────────────────

TEST(PhFaceTracking, TheNearestPersonUnderTheThresholdIsWhoItIs) {
  const std::vector<PhFacePerson> people = {
      {"Ann", "a", {0.0f, 0.0f}},
      {"Bob", "a", {1.0f, 0.0f}},
      {"Cy", "b", {0.1f, 0.0f}}, // another recogniser's: not comparable
  };
  auto match =
      phIdentifyFace({0.2f, 0.0f}, "a", PhFaceMetric::Euclidean, 0.6f, people);
  ASSERT_TRUE(match);
  EXPECT_EQ(match->person, "Ann");
  EXPECT_NEAR(match->distance, 0.2f, 1e-6f);
  EXPECT_FALSE(
      phIdentifyFace({0.5f, 2.0f}, "a", PhFaceMetric::Euclidean, 0.6f, people));
  EXPECT_NEAR(phFaceDistance({1, 0}, {0, 1}, PhFaceMetric::Cosine), 1.0f,
              1e-6f);
  EXPECT_NEAR(phFaceDistance({2, 0}, {1, 0}, PhFaceMetric::Cosine), 0.0f,
              1e-6f);
}

// ── From picture to picture ─────────────────────────────────────────────────

TEST(PhFaceTracking, AFaceKeepsItsIdAsItMovesAndForAMomentUnseen) {
  PhFaceTracker tracker;
  PhFaceTrackerOptions options;
  options.smoothing = 0.0f;
  options.lostAfter = 0.5f;
  tracker.setOptions(options);
  auto faces = tracker.follow({box(100, 100), box(400, 100)}, 0);
  ASSERT_EQ(faces.size(), 2u);
  const int first = faces[0].id, second = faces[1].id;
  EXPECT_NE(first, second);
  // Given the other way round, moved a little.
  faces = tracker.follow({box(410, 105), box(110, 102)}, kSecond / 30);
  EXPECT_EQ(faces[0].id, second);
  EXPECT_EQ(faces[1].id, first);
  // Gone for a fifth of a second: the same face when it comes back.
  tracker.follow({box(415, 105)}, kSecond / 30 * 2);
  faces = tracker.follow({box(415, 105), box(120, 104)}, kSecond / 4);
  EXPECT_EQ(faces[1].id, first);
  // Gone for longer: somebody new.
  tracker.follow({box(415, 105)}, kSecond / 4 + 1);
  faces = tracker.follow({box(415, 105), box(120, 104)}, 2 * kSecond);
  EXPECT_NE(faces[1].id, first);
}

TEST(PhFaceTracking, WhoItIsIsLookedAtWhenNewAndNowAndThen) {
  PhFaceTracker tracker;
  PhFaceTrackerOptions options;
  options.recheckEvery = 1.0f;
  tracker.setOptions(options);
  const std::vector<PhFacePerson> people = {{"Ann", "s", {0.0f}},
                                            {"Bob", "s", {1.0f}}};
  auto faces = tracker.follow({box(100, 100)}, 0);
  auto which = tracker.wantLooking(0);
  ASSERT_EQ(which, std::vector<size_t>{0});
  auto looked = [&](float descriptor, int64_t at) {
    PhFace described = faces[0];
    described.descriptor = {descriptor};
    described.descriptorSpace = "s";
    tracker.looked(faces, {0}, {described}, PhFaceMetric::Euclidean, 0.3f,
                   people, at);
  };
  looked(0.1f, 0);
  EXPECT_EQ(faces[0].person, "Ann");
  faces = tracker.follow({box(101, 100)}, kSecond / 2);
  EXPECT_EQ(faces[0].person, "Ann"); // carried, not looked at again
  EXPECT_TRUE(tracker.wantLooking(kSecond / 2).empty());
  EXPECT_EQ(tracker.wantLooking(kSecond).size(), 1u);
  // One look that says otherwise is not enough to change who it is.
  looked(0.9f, kSecond);
  EXPECT_EQ(faces[0].person, "Ann");
  looked(0.95f, 2 * kSecond);
  EXPECT_EQ(faces[0].person, "Bob");
}

// ── Through the server ──────────────────────────────────────────────────────

namespace {

// A provider that finds what the test says is there: a face where `place`
// puts it, 68 points on it, and a descriptor read from the picture's first
// pixel (its green standing for who is in it).
struct FakeWorld {
  std::atomic<float> x{100.0f};
  std::atomic<float> y{60.0f};
  std::atomic<bool> present{true};
};

class FakeProvider final : public PhFaceProvider {
public:
  explicit FakeProvider(std::shared_ptr<FakeWorld> world)
      : world(std::move(world)) {}
  std::shared_ptr<FakeWorld> world;

  std::string name() const override { return "fake"; }
  std::vector<PhFaceMethod> methods() const override {
    PhFaceMethod detect{"Fake Detect", PhFaceStage::Detect};
    PhFaceMethod modelled{"Fake Detect With Model", PhFaceStage::Detect,
                          "DlibModelResource", true};
    PhFaceMethod landmarks{"Fake Landmarks", PhFaceStage::Landmarks};
    PhFaceMethod describe{"Fake Describe", PhFaceStage::Describe};
    describe.metric = PhFaceMetric::Euclidean;
    describe.threshold = 0.2f;
    return {modelled, detect, landmarks, describe};
  }

  class Step final : public PhFaceStep {
  public:
    Step(std::string method, std::shared_ptr<FakeWorld> world)
        : method(std::move(method)), world(std::move(world)) {}
    std::string method;
    std::shared_ptr<FakeWorld> world;
    bool run(const PhImage &image, std::vector<PhFace> &faces,
             std::string &) override {
      if (method == "Fake Detect") {
        faces.clear();
        if (world->present) {
          faces.push_back(box(world->x, world->y, 140.0f));
          faces.back().score = 1.0f;
          PhFace small = box(10, 10, 20);
          small.score = 0.1f;
          faces.push_back(small);
        }
      } else if (method == "Fake Landmarks") {
        for (PhFace &face : faces) {
          const PhFace drawn =
              face68(0.30f, 0.01f, 0.0f, 0.24f, 0.0f, 1.0f,
                     PhVector2f(face.x + 70.0f, face.y + 60.0f));
          face.layout = drawn.layout;
          face.landmarks = drawn.landmarks;
        }
      } else if (method == "Fake Describe") {
        for (PhFace &face : faces)
          face.descriptor = {image.data()[1] / 255.0f};
      }
      return true;
    }
  };

  std::unique_ptr<PhFaceStep> createStep(const std::string &method,
                                         const std::string &,
                                         const PhFaceStepOptions &,
                                         std::string &) override {
    return std::make_unique<Step>(method, world);
  }
};

class FakeCamera final : public PhSensorSourceResource {
public:
  FakeCamera() { setSensors({color}); }
  std::shared_ptr<PhCameraSensor> color =
      std::make_shared<PhCameraSensor>("Color");
  std::atomic<int> who{50};

  void show() {
    auto image = std::make_shared<PhImage>(320, 240, PhPixelFormat::RGB8);
    image->fill(20, static_cast<uint8_t>(who.load()), 20);
    PhCameraFrame frame;
    frame.image = image;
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

class PhFaceFixture : public ::testing::Test {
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
         server->getNames(std::string(PhFaceProvider::kKind)))
      server->remove(PhFaceProvider::kKind, name);
    world = std::make_shared<FakeWorld>();
    server->add(std::make_shared<FakeProvider>(world));
  }
  void TearDown() override {
    if (_ready)
      server->remove(PhFaceProvider::kKind, "fake");
  }

  PhProviderServer *server = nullptr;
  std::shared_ptr<FakeWorld> world;
};

bool PhFaceFixture::_ready = false;

} // namespace

TEST_F(PhFaceFixture, AStepOutlivesItsProviderAndSaysSo) {
  std::string error;
  auto step = phCreateFaceStep("Fake Detect", "", {}, error);
  ASSERT_TRUE(step) << error;
  PhImage picture(8, 8, PhPixelFormat::RGB8);
  std::vector<PhFace> faces;
  EXPECT_TRUE(step->run(picture, faces, error));
  EXPECT_EQ(faces.size(), 2u);
  server->remove(PhFaceProvider::kKind, "fake");
  EXPECT_FALSE(step->run(picture, faces, error));
  EXPECT_NE(error.find("gone"), std::string::npos) << error;
  EXPECT_FALSE(phCreateFaceStep("Fake Detect", "", {}, error));
  EXPECT_NE(error.find("enable the plugin"), std::string::npos) << error;
}

TEST_F(PhFaceFixture, AWayThatNeedsAModelSaysSo) {
  std::string error;
  EXPECT_FALSE(phCreateFaceStep("Fake Detect With Model", "", {}, error));
  EXPECT_NE(error.find("needs a model"), std::string::npos);
  EXPECT_EQ(
      phFaceMethodNames(PhFaceStage::Detect),
      (std::vector<std::string>{"Fake Detect With Model", "Fake Detect"}));
}

TEST_F(PhFaceFixture, ThePipelineTakesTheFirstDetectorWithNoModel) {
  PhFacePipeline pipeline;
  PhFaceSettings settings;
  settings.landmarker = "Fake Landmarks";
  settings.minScore = 0.5f;
  std::string error;
  ASSERT_TRUE(pipeline.configure(settings, error)) << error;
  EXPECT_EQ(pipeline.detectorName(), "Fake Detect");
  PhImage picture(320, 240, PhPixelFormat::RGBA8);
  std::vector<PhFace> faces;
  ASSERT_TRUE(pipeline.detect(picture, faces, error)) << error;
  ASSERT_EQ(faces.size(), 1u); // the unsure one left out
  EXPECT_EQ(faces[0].landmarks.size(), 68u);
  EXPECT_FALSE(pipeline.canDescribe());

  settings.minScore = 0.0f;
  settings.maxFaces = 1;
  ASSERT_TRUE(pipeline.configure(settings, error));
  ASSERT_TRUE(pipeline.detect(picture, faces, error));
  ASSERT_EQ(faces.size(), 1u);
  EXPECT_EQ(faces[0].width, 140.0f); // the largest

  settings.recogniser = "No Such Way";
  EXPECT_FALSE(pipeline.configure(settings, error));
  EXPECT_FALSE(error.empty());
}

TEST_F(PhFaceFixture, ATrackerFollowsKnowsAndPublishes) {
  auto camera = std::make_shared<FakeCamera>();
  std::atomic<bool> showing{true};
  std::jthread shower([&](std::stop_token stop) {
    while (!stop.stop_requested() && showing) {
      camera->show();
      std::this_thread::sleep_for(std::chrono::milliseconds(15));
    }
  });

  PhFaceTrackerResource tracker;
  tracker.setCamera(PhRef<PhSensorSourceResource>(camera));
  tracker.setLandmarks("Fake Landmarks");
  tracker.setRecogniser("Fake Describe");
  tracker.setMinScore(0.5f);
  tracker.enable();
  auto faces = tracker.find<PhFaceSensor>("Faces");
  ASSERT_TRUE(waitFor([&] {
    const auto frame = faces->latest();
    return frame && frame->faces.size() == 1;
  })) << tracker.getStatus().message;
  const auto frame = faces->latest();
  EXPECT_EQ(frame->width, 320);
  const PhFace &face = frame->faces[0];
  EXPECT_GT(face.id, 0);
  EXPECT_TRUE(face.person.empty());
  EXPECT_TRUE(face.hasHead);
  EXPECT_GT(face.headPosition.z(), 0.1f);
  EXPECT_LT(face.expressions.at("jawOpen"), 0.05f);

  auto expressions = tracker.find<PhExpressionSensor>("Expressions");
  ASSERT_TRUE(waitFor([&] { return expressions->latest() != nullptr; }));
  EXPECT_TRUE(expressions->latest()->weights.contains("eyeBlinkLeft"));
  auto head = tracker.find<PhPoseSensor>("Head");
  ASSERT_TRUE(waitFor([&] { return head->latest() != nullptr; }));
  EXPECT_GT(head->latest()->position.z(), 0.1f);
  auto drawn = tracker.find<PhCameraSensor>("Annotated");
  ASSERT_TRUE(waitFor([&] { return drawn->latest() != nullptr; }));
  EXPECT_EQ(drawn->latest()->image->format(), PhPixelFormat::RGBA8);

  // Shown who it is, it knows them from then on.
  ASSERT_TRUE(tracker.enrollAs("Ann")) << tracker.getStatus().message;
  EXPECT_EQ(tracker.getPeople().size(), 1u);
  EXPECT_EQ(tracker.getKnown(), "Ann (1)");
  ASSERT_TRUE(waitFor([&] {
    const auto now = faces->latest();
    return now && now->faces.size() == 1 && now->faces[0].person == "Ann";
  })) << tracker.getStatus().message;
  EXPECT_TRUE(waitFor([&] {
    return tracker.getStatus().message.find("(Ann)") != std::string::npos;
  })) << tracker.getStatus().message;

  // Somebody else, somewhere else: a new face, and nobody it knows.
  camera->who = 200;
  world->x = 160.0f;
  world->y = 90.0f;
  world->present = false;
  std::this_thread::sleep_for(std::chrono::milliseconds(700));
  world->present = true;
  ASSERT_TRUE(waitFor([&] {
    const auto now = faces->latest();
    return now && now->faces.size() == 1 && now->faces[0].id != face.id;
  }));
  EXPECT_TRUE(faces->latest()->faces[0].person.empty());

  // The people it knows are kept in the asset.
  const PhArchive saved =
      PhReflectionArchive::save(&tracker, tracker.getTypeInfo());
  PhFaceTrackerResource reopened;
  ASSERT_TRUE(
      PhReflectionArchive::load(&reopened, reopened.getTypeInfo(), saved));
  ASSERT_EQ(reopened.getPeople().size(), 1u);
  EXPECT_EQ(reopened.getPeople()[0], tracker.getPeople()[0]);
  EXPECT_EQ(reopened.getLandmarks(), "Fake Landmarks");

  tracker.setPersonName("Ann");
  tracker.forget();
  EXPECT_TRUE(tracker.getPeople().empty());
  showing = false;
  shower.join();
  tracker.disable();
}

TEST_F(PhFaceFixture, AFaceSensorNodeTellsWhoCameAndWent) {
  auto camera = std::make_shared<FakeCamera>();
  auto tracker = std::make_shared<PhFaceTrackerResource>();
  tracker->setCamera(PhRef<PhSensorSourceResource>(camera));
  tracker->setLandmarks("Fake Landmarks");
  tracker->setMinScore(0.5f);
  tracker->enable();
  PhFaceSensorNode node;
  node.setDevice(PhRef<PhSensorSourceResource>(
      std::static_pointer_cast<PhSensorSourceResource>(tracker)));
  const auto faces = tracker->find<PhFaceSensor>("Faces");
  const auto showUntilSeen = [&](size_t count) {
    return waitFor([&] {
      camera->show();
      const auto frame = faces->latest();
      return frame && frame->faces.size() == count;
    });
  };
  ASSERT_TRUE(showUntilSeen(1)) << tracker->getStatus().message;
  node.process();
  EXPECT_EQ(node.findOutput("count")->value().toDouble(), 1.0);
  const auto rows = node.findOutput("faces")->value().getAs<PhTensor>();
  ASSERT_TRUE(rows);
  EXPECT_EQ(rows->shape(), (std::vector<int64_t>{1, 13}));
  EXPECT_EQ(node.findOutput("id")->value().toDouble(),
            static_cast<double>(faces->latest()->faces[0].id));
  const auto landmarks =
      node.findOutput("landmarks")->value().getAs<PhTensor>();
  ASSERT_TRUE(landmarks);
  EXPECT_EQ(landmarks->shape(), (std::vector<int64_t>{68, 2}));

  world->present = false;
  ASSERT_TRUE(showUntilSeen(0));
  node.process();
  EXPECT_EQ(node.findOutput("count")->value().toDouble(), 0.0);
  tracker->disable();
}

TEST_F(PhFaceFixture, DetectFacesFindsThemInAPicture) {
  PhDetectFacesNode node;
  node.setLandmarks("Fake Landmarks");
  node.setRecogniser("Fake Describe");
  node.setMinScore(0.5f);
  auto picture = std::make_shared<PhImage>(320, 240, PhPixelFormat::RGB8);
  picture->fill(10, 128, 10);
  node.findInput("image")->setValue(PhVariant(picture));
  ASSERT_TRUE(node.prepareJob());
  node.runJob();
  node.publishResult();
  EXPECT_EQ(node.findOutput("error")->value().toString(), "");
  EXPECT_EQ(node.findOutput("count")->value().toDouble(), 1.0);
  const auto rows = node.findOutput("faces")->value().getAs<PhTensor>();
  ASSERT_TRUE(rows);
  EXPECT_EQ(rows->shape(), (std::vector<int64_t>{1, 8}));
  const auto descriptor =
      node.findOutput("descriptor")->value().getAs<PhTensor>();
  ASSERT_TRUE(descriptor);
  EXPECT_EQ(descriptor->shape(), (std::vector<int64_t>{1}));
  EXPECT_TRUE(node.findOutput("image")->value().getAs<PhImage>());
  // The same picture again is not looked at again.
  EXPECT_FALSE(node.prepareJob());
}
