#include <PhEngine.hpp>
#include <core/PhPrimitiveMesh3d.hpp>
#include <device/sensor/PhSensors.hpp>
#include <gpu/PhGpuServer.hpp>
#include <os/PhEnvironment.hpp>
#include <resource/3d/PhMesh3dResource.hpp>
#include <resource/3d/PhUnlitMaterial3dResource.hpp>
#include <resource/device/PhGamepadResource.hpp>
#include <scene/3d/PhNode3d.hpp>
#include <scene/3d/PhScene3d.hpp>
#include <scene/3d/components/PhMeshComponent3d.hpp>
#include <scene/3d/components/PhMeshRendererComponent3d.hpp>
#include <scene/3d/components/PhTrackedPoseComponent3d.hpp>
#include <scene/PhSceneRuntime.hpp>
#include <scene/PhSceneServer.hpp>
#include "PhFakeXrRuntime.hpp"
#include "PhOpenXrDeviceResource.hpp"
#include "PhOpenXrMath.hpp"
#include "PhOpenXrViewComponent3d.hpp"

#include <chrono>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <numbers>
#include <string>
#include <thread>
#include <vector>

#include <gtest/gtest.h>
#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#else
#include <dlfcn.h>
#endif

namespace {

void *openLibrary(const char *path) {
#if defined(_WIN32)
  return LoadLibraryW(std::filesystem::path(path).make_preferred().c_str());
#else
  return dlopen(path, RTLD_NOW | RTLD_LOCAL);
#endif
}

void *librarySymbol(void *library, const char *name) {
#if defined(_WIN32)
  return reinterpret_cast<void *>(
      GetProcAddress(static_cast<HMODULE>(library), name));
#else
  return dlsym(library, name);
#endif
}

std::string libraryError() {
#if defined(_WIN32)
  return "error " + std::to_string(GetLastError());
#else
  const char *error = dlerror();
  return error ? error : "";
#endif
}

// ⚠️ Elevated, the Windows loader ignores XR_RUNTIME_JSON (a medium-integrity
// process could otherwise choose the DLL an administrator's process loads) and
// takes only the registry's active runtime. Hosted Windows runners run every
// step elevated. The same test as the loader's: the token's integrity level.
bool loaderIgnoresRuntimeJson() {
#if defined(_WIN32)
  HANDLE token = nullptr;
  if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token))
    return false;
  DWORD size = 0;
  GetTokenInformation(token, TokenIntegrityLevel, nullptr, 0, &size);
  std::vector<unsigned char> buffer(size);
  bool high = false;
  if (size && GetTokenInformation(token, TokenIntegrityLevel, buffer.data(),
                                  size, &size)) {
    const auto *label =
        reinterpret_cast<const TOKEN_MANDATORY_LABEL *>(buffer.data());
    const DWORD rid = *GetSidSubAuthority(
        label->Label.Sid, *GetSidSubAuthorityCount(label->Label.Sid) - 1);
    high = rid >= SECURITY_MANDATORY_HIGH_RID;
  }
  CloseHandle(token);
  return high;
#else
  return false;
#endif
}

constexpr const char *kElevated =
    "elevated: the OpenXR loader ignores XR_RUNTIME_JSON, so no runtime of "
    "the test's choosing can be reached";

// Time for what is asynchronous to happen, without sleeping a fixed time.
bool within(double seconds, const std::function<bool()> &condition) {
  const auto until =
      std::chrono::steady_clock::now() + std::chrono::duration<double>(seconds);
  while (std::chrono::steady_clock::now() < until) {
    if (condition())
      return true;
    std::this_thread::sleep_for(std::chrono::milliseconds(2));
  }
  return condition();
}

// The fake runtime, as the loader will find it. The same file, so opening it
// gives the copy the loader has.
PhFakeXrControl *useFakeRuntime() {
  static const std::string manifest = [] {
    const auto path = std::filesystem::temp_directory_path() /
                      "phantom_fake_openxr_runtime.json";
    std::ofstream(path) << "{\"file_format_version\":\"1.0.0\",\"runtime\":{"
                           "\"name\":\"fake\",\"library_path\":\""
                        << PH_FAKE_XR_RUNTIME << "\"}}";
    return path.string();
  }();
  PhEnvironment::set("XR_RUNTIME_JSON", manifest.c_str());
  void *library = openLibrary(PH_FAKE_XR_RUNTIME);
  if (!library)
    return nullptr;
  auto function = reinterpret_cast<PhFakeXrControlFunction>(
      librarySymbol(library, "phFakeXr"));
  PhFakeXrControl *control = function ? function() : nullptr;
  if (control) {
    std::lock_guard lock(control->mutex);
    const auto clearMisuses = std::move(control->misuses);
    control->misuses.clear();
    control->frames.clear();
    control->framesEnded = 0;
    control->framesWithoutLayers = 0;
    control->instancesMade = 0;
    control->periodNs = 16'666'667;
    control->clockScale = 1;
    control->keepPictures = true;
    control->offersSrgb = true;
    control->hasHeadset = true;
    control->loseSessionNow = false;
    control->width = 640;
    control->height = 480;
    control->trigger[0] = control->trigger[1] = 0;
    control->stick[0] = control->stick[1] = 0;
    control->primaryRight = false;
    control->haptic[0] = control->haptic[1] = 0;
    control->hapticsSent = 0;
  }
  return control;
}

// The middle of what is lit in a picture, and how much is. Bytes as they are:
// the card is white, and everything else black.
struct Spot {
  float x = 0.0f;
  float y = 0.0f;
  int pixels = 0;
};
Spot spotIn(const PhFakeXrPicture &picture) {
  Spot spot;
  double sumX = 0.0;
  double sumY = 0.0;
  for (int y = 0; y < picture.height; ++y)
    for (int x = 0; x < picture.width; ++x)
      if (picture.rgba[(static_cast<size_t>(y) * picture.width + x) * 4] >
          127) {
        sumX += x;
        sumY += y;
        ++spot.pixels;
      }
  if (spot.pixels) {
    spot.x = static_cast<float>(sumX / spot.pixels);
    spot.y = static_cast<float>(sumY / spot.pixels);
  }
  return spot;
}

// Where a place in OpenXR's space falls in a picture, from where it says it was
// drawn. Straight from the specification's definition of the angles: nothing
// here goes through the code under test.
void expectedSpot(const float place[3], const float eyeAt[3],
                  const float orientation[4], const PhFakeXrPicture &picture,
                  float &x, float &y) {
  const Eigen::Quaternionf turn(orientation[3], orientation[0], orientation[1],
                                orientation[2]);
  const Eigen::Vector3f inEye =
      turn.inverse() * (Eigen::Vector3f(place[0], place[1], place[2]) -
                        Eigen::Vector3f(eyeAt[0], eyeAt[1], eyeAt[2]));
  const float tanX = inEye.x() / -inEye.z();
  const float tanY = inEye.y() / -inEye.z();
  const float left = std::tan(picture.angleLeft);
  const float right = std::tan(picture.angleRight);
  const float up = std::tan(picture.angleUp);
  const float down = std::tan(picture.angleDown);
  x = (tanX - left) / (right - left) * static_cast<float>(picture.width) - 0.5f;
  y = (up - tanY) / (up - down) * static_cast<float>(picture.height) - 0.5f;
}

class PhOpenXr : public ::testing::Test {
protected:
  static void SetUpTestSuite() { PhEngine::getInstance().initialize(); }
  static void TearDownTestSuite() { PhEngine::getInstance().finalize(); }

  void SetUp() override {
    // Even "no runtime" is the registry's to say then, not the test's.
    if (loaderIgnoresRuntimeJson())
      GTEST_SKIP() << kElevated;
    control = useFakeRuntime();
    ASSERT_NE(control, nullptr) << libraryError();
  }

  void expectNoMisuse() {
    std::lock_guard lock(control->mutex);
    for (const std::string &misuse : control->misuses)
      ADD_FAILURE() << misuse;
  }

  PhFakeXrControl *control = nullptr;
};

} // namespace

TEST(PhOpenXrMath, MirrorsAlongDepthOnly) {
  // Ahead, up and right are the same three directions in both.
  EXPECT_EQ(phXrToScene(XrVector3f{1, 2, -3}), PhVector3f(1, 2, 3));
  // A quarter turn to the wearer's left in OpenXR (about +y, counter-clockwise
  // seen from above) looks along -x, there as here.
  const float half = std::numbers::pi_v<float> / 4.0f;
  const PhQuaternionf turned =
      phXrToScene(XrQuaternionf{0.0f, std::sin(half), 0.0f, std::cos(half)});
  const PhVector3f ahead = turned * PhVector3f(0, 0, 1);
  EXPECT_NEAR(ahead.x(), -1.0f, 1e-5f);
  EXPECT_NEAR(ahead.z(), 0.0f, 1e-5f);
}

TEST(PhOpenXrMath, ALensTakesInExactlyTheAngles) {
  const XrFovf fov{-0.9f, 0.7f, 0.75f, -0.85f};
  const PhCameraIntrinsics lens = phXrLensOf(fov, 800, 600);
  // Each outermost edge of the picture is half a pixel out from the pixels.
  const PhVector2f topLeft = lens.project(
      PhVector3f(std::tan(fov.angleLeft), -std::tan(fov.angleUp), 1));
  EXPECT_NEAR(topLeft.x(), -0.5f, 1e-3f);
  EXPECT_NEAR(topLeft.y(), -0.5f, 1e-3f);
  const PhVector2f bottomRight = lens.project(
      PhVector3f(std::tan(fov.angleRight), -std::tan(fov.angleDown), 1));
  EXPECT_NEAR(bottomRight.x(), 799.5f, 1e-2f);
  EXPECT_NEAR(bottomRight.y(), 599.5f, 1e-2f);
}

namespace {

// A scene in a registered runtime: a tracking origin somewhere, turned, a white
// card in front of where the wearer's head is, and a hand following the
// headset.
struct XrStage {
  static constexpr const char *kPath = "/phantom_openxr_test.scene";
  PhSceneServer *scenes = nullptr;
  std::shared_ptr<PhScene3d> scene;
  std::shared_ptr<PhSceneRuntime> runtime;
  std::shared_ptr<PhOpenXrDeviceResource> headset;
  std::shared_ptr<PhOpenXrViewComponent3d> view;
  PhNode3d *hand = nullptr;
  PhVector3f cardInRig{0.05f, 1.55f, 1.2f};

  bool open() {
    scenes = PhEngine::getInstance().findSubsystem<PhSceneServer>();
    if (!scenes)
      return false;
    scene = std::make_shared<PhScene3d>();
    auto *rig =
        scene->getRootNode()->addChild(std::make_unique<PhNode3d>("Rig"));
    rig->transform().setPosition(PhVector3f(4.0f, 0.5f, -1.0f));
    rig->transform().setRotation(
        PhQuaternionf(PhVector3f(0.0f, 1.0f, 0.0f), 0.6f));
    auto *card = rig->addChild(std::make_unique<PhNode3d>("Card"));
    card->transform().setPosition(cardInRig);
    card->transform().setRotation(PhQuaternionf(
        PhVector3f(1.0f, 0.0f, 0.0f), std::numbers::pi_v<float> / 2.0f));
    auto mesh = std::make_shared<PhMesh3dResource>(
        PhPrimitiveMesh3d::makePlaneGeometry(0.1f, 0.1f));
    auto material = std::make_shared<PhUnlitMaterial3dResource>();
    material->setBaseColor(PhColor(1.0f, 1.0f, 1.0f, 1.0f));
    material->setDoubleSided(true);
    auto meshComponent = std::make_shared<PhMeshComponent3d>();
    meshComponent->setMesh(PhRef<PhMesh3dResource>(mesh));
    card->addComponent(std::move(meshComponent));
    auto renderer = std::make_shared<PhMeshRendererComponent3d>();
    renderer->setMaterialAt(0, material);
    card->addComponent(std::move(renderer));

    headset = std::make_shared<PhOpenXrDeviceResource>();
    view = std::make_shared<PhOpenXrViewComponent3d>();
    view->setDevice(PhRef<PhOpenXrDeviceResource>(headset));
    rig->addComponent(view);

    hand = rig->addChild(std::make_unique<PhNode3d>("Hand"));
    auto tracked = std::make_shared<PhTrackedPoseComponent3d>();
    tracked->setDevice(PhRef<PhSensorSourceResource>(headset));
    tracked->setSensor("Left Hand");
    hand->addComponent(tracked);

    if (!scenes->registerScene(kPath, scene))
      return false;
    const std::string id = scenes->getSceneId(kPath);
    if (!scenes->loadScene(id))
      return false;
    runtime = scenes->getRuntimeForSceneId(id);
    if (!runtime)
      return false;
    runtime->setThreaded(true);
    return true;
  }

  ~XrStage() {
    if (scenes)
      scenes->unregisterScene(kPath);
    // The runtime's last reference is here, and with it the view's request.
    runtime.reset();
    scene.reset();
    view.reset();
    headset.reset();
  }
};

struct PictureCheck {
  int checked = 0;
  int late = 0;
  double worst = 0.0;
  double worstOtherEye = 0.0;
  double worstAsLatest = 0.0;
};

PictureCheck checkPictures(const std::vector<PhFakeXrFrame> &frames,
                           const PhVector3f &cardInRig) {
  PictureCheck check;
  const float place[3] = {cardInRig.x(), cardInRig.y(), -cardInRig.z()};
  for (const PhFakeXrFrame &frame : frames)
    for (int e = 0; e < 2; ++e) {
      const PhFakeXrPicture &picture = frame.eyes[e];
      const Spot spot = spotIn(picture);
      if (spot.pixels == 0)
        continue; // the card out of the picture at this moment
      float x, y;
      expectedSpot(place, picture.position, picture.orientation, picture, x, y);
      check.worst =
          std::max<double>(check.worst, std::hypot(spot.x - x, spot.y - y));
      // What it would be were this the other eye's picture.
      expectedSpot(place, frame.eyes[1 - e].position, picture.orientation,
                   picture, x, y);
      check.worstOtherEye = std::max<double>(
          check.worstOtherEye, std::hypot(spot.x - x, spot.y - y));
      // What it would be had we handed in where the eye is by now: what is
      // wrong with doing so, in the frames that came late.
      const bool late =
          std::hypot(picture.position[0] - picture.latest[0],
                     picture.position[2] - picture.latest[2]) > 1e-5f;
      if (late) {
        ++check.late;
        expectedSpot(place, picture.latest, picture.latestOrientation, picture,
                     x, y);
        check.worstAsLatest = std::max<double>(
            check.worstAsLatest, std::hypot(spot.x - x, spot.y - y));
      }
      ++check.checked;
    }
  return check;
}

} // namespace

// The test that matters. The head keeps moving, the scene is drawn for both
// eyes, and each picture handed in must show the world from the place handed in
// with it.
TEST_F(PhOpenXr, EachPictureShowsTheWorldFromThePlaceHandedInWithIt) {
  XrStage stage;
  ASSERT_TRUE(stage.open());
  stage.headset->setRenderScale(1.0f);

  ASSERT_TRUE(within(30.0, [&] {
    std::lock_guard lock(control->mutex);
    return control->frames.size() >= 150;
  })) << stage.headset->getStatus().message;
  std::vector<PhFakeXrFrame> frames;
  {
    std::lock_guard lock(control->mutex);
    frames = control->frames;
  }
  const PictureCheck check = checkPictures(frames, stage.cardInRig);
  std::cout << check.checked << " pictures, " << check.late << " late; worst "
            << check.worst << " px; as the other eye's " << check.worstOtherEye
            << " px\n";
  ASSERT_GE(check.checked, 100);
  EXPECT_LT(check.worst, 1.5) << "a picture does not show what its place says";
  EXPECT_GT(check.worstOtherEye, 8.0) << "the check cannot tell the eyes apart";
  EXPECT_GT(stage.headset->getFramesShown(), 100u);
  EXPECT_EQ(stage.headset->getFramesRefused(), 0u);
  EXPECT_EQ(stage.headset->getBindingsRefused(), 0u);
  EXPECT_TRUE(stage.headset->isStreaming());

  // A tracked node follows the same device. -0.3 in OpenXR's axes is +0.3 here.
  EXPECT_TRUE(within(3.0, [&] {
    PhVector3f at;
    stage.runtime->runTaskSync(
        [&](PhScene &) { at = stage.hand->transform().position(); });
    return std::abs(at.y() - 1.1f) < 1e-3f && std::abs(at.z() - 0.3f) < 1e-3f;
  }));
  expectNoMisuse();
}

// A headset asking faster than the scene draws. Every picture is then older
// than the frame it goes out in, which is what the place handed in with it is
// for.
TEST_F(PhOpenXr, APictureThatComesLateIsHandedInWithThePlaceItWasDrawnFrom) {
  {
    std::lock_guard lock(control->mutex);
    // Faster than any GPU draws even this scene: a picture is taken until
    // three quarters of a period after the frame wakes, and a fast one draws
    // it inside a 2 ms period's.
    control->periodNs = 500'000;
    // A picture a frame or two late is then 10-20 ms behind a head turning
    // fast.
    control->clockScale = 20;
  }
  XrStage stage;
  ASSERT_TRUE(stage.open());
  ASSERT_TRUE(within(30.0, [&] {
    std::lock_guard lock(control->mutex);
    return control->frames.size() >= 200;
  })) << stage.headset->getStatus().message;
  std::vector<PhFakeXrFrame> frames;
  {
    std::lock_guard lock(control->mutex);
    frames = control->frames;
  }
  const PictureCheck check = checkPictures(frames, stage.cardInRig);
  std::cout << check.checked << " pictures, " << check.late << " late; worst "
            << check.worst << " px; handed in as where the eye is by then: "
            << check.worstAsLatest << " px\n";
  ASSERT_GT(check.late, 20) << "nothing came late: this tests nothing";
  EXPECT_LT(check.worst, 1.5);
  EXPECT_GT(check.worstAsLatest, 4.0)
      << "the check cannot tell a late picture from a current one";
  expectNoMisuse();
}

TEST_F(PhOpenXr, WithNoRuntimeItSaysSoAndTheSceneGoesOn) {
  PhEnvironment::set("XR_RUNTIME_JSON", "/nonexistent/phantom_openxr.json");
  XrStage stage;
  ASSERT_TRUE(stage.open());
  EXPECT_TRUE(within(5.0, [&] {
    return stage.headset->getStatus().message.find("No OpenXR runtime") !=
           std::string::npos;
  })) << stage.headset->getStatus().message;
  EXPECT_FALSE(stage.headset->isStreaming());
  // On its own clock, with nothing asking for its steps.
  EXPECT_TRUE(
      within(3.0, [&] { return stage.runtime->getCurrentFPS() > 30.0f; }));
}

TEST_F(PhOpenXr, AHeadsetSwitchedOnLaterIsPickedUp) {
  {
    std::lock_guard lock(control->mutex);
    control->hasHeadset = false;
  }
  XrStage stage;
  ASSERT_TRUE(stage.open());
  EXPECT_TRUE(within(5.0, [&] {
    return stage.headset->getStatus().message.find("No headset") !=
           std::string::npos;
  })) << stage.headset->getStatus().message;
  {
    std::lock_guard lock(control->mutex);
    control->hasHeadset = true;
  }
  EXPECT_TRUE(within(10.0, [&] { return stage.headset->getFramesShown() > 5; }))
      << stage.headset->getStatus().message;
  expectNoMisuse();
}

TEST_F(PhOpenXr, ALostSessionComesBack) {
  XrStage stage;
  ASSERT_TRUE(stage.open());
  ASSERT_TRUE(within(10.0, [&] { return stage.headset->getFramesShown() > 5; }))
      << stage.headset->getStatus().message;
  {
    std::lock_guard lock(control->mutex);
    control->frames.clear();
    control->loseSessionNow = true;
  }
  EXPECT_TRUE(within(10.0, [&] {
    std::lock_guard lock(control->mutex);
    return control->instancesMade >= 2 && control->frames.size() > 5;
  })) << stage.headset->getStatus().message;
  // On the new session's images, and the same place as ever.
  std::vector<PhFakeXrFrame> frames;
  {
    std::lock_guard lock(control->mutex);
    frames = control->frames;
  }
  EXPECT_LT(checkPictures(frames, stage.cardInRig).worst, 1.5);
  expectNoMisuse();
}

TEST_F(PhOpenXr, TheControllersAreAPadAndRumble) {
  auto headset = std::make_shared<PhOpenXrDeviceResource>();
  headset->enable();
  {
    std::lock_guard lock(control->mutex);
    control->trigger[0] = 0.75f;
    control->stick[0] = -0.5f;
    control->stick[1] = 0.25f;
    control->primaryRight = true;
  }
  auto pad = headset->find<PhGamepadSensor>("Gamepad");
  ASSERT_NE(pad, nullptr);
  EXPECT_TRUE(within(10.0, [&] {
    const auto frame = pad->latest();
    return frame && frame->isDown(PhGamepadButton::South);
  })) << headset->getStatus().message;
  const auto frame = pad->latest();
  ASSERT_TRUE(frame);
  EXPECT_FLOAT_EQ(frame->axis(PhGamepadAxis::LeftTrigger), 0.75f);
  EXPECT_FLOAT_EQ(frame->axis(PhGamepadAxis::LeftX), -0.5f);
  EXPECT_FLOAT_EQ(frame->axis(PhGamepadAxis::LeftY), 0.25f);
  EXPECT_FALSE(frame->isDown(PhGamepadButton::West));

  auto rumble = headset->findActuator("Rumble Right");
  ASSERT_NE(rumble, nullptr);
  rumble->command(0.6f);
  EXPECT_TRUE(within(5.0, [&] {
    std::lock_guard lock(control->mutex);
    return control->haptic[1] == 0.6f;
  }));
  rumble->command(0.0f);
  EXPECT_TRUE(within(5.0, [&] {
    std::lock_guard lock(control->mutex);
    return control->haptic[1] == 0.0f;
  }));

  // No view: frames still go by, with nothing in them, as a runtime requires.
  EXPECT_EQ(headset->getFramesShown(), 0u);
  EXPECT_GT(headset->getFramesBlank(), 0u);
  headset->disable();
  expectNoMisuse();
}

// A linear image shows display-encoded bytes washed out, and nothing fails: not
// taken at all.
TEST_F(PhOpenXr, ARuntimeWithoutSrgbIsRefusedAndSaysWhy) {
  {
    std::lock_guard lock(control->mutex);
    control->offersSrgb = false;
  }
  auto headset = std::make_shared<PhOpenXrDeviceResource>();
  headset->enable();
  EXPECT_TRUE(within(5.0, [&] {
    return headset->getStatus().message.find("sRGB") != std::string::npos;
  })) << headset->getStatus().message;
  headset->disable();
}

TEST_F(PhOpenXr, TakingTheViewOffLeavesTheSceneAsItWas) {
  XrStage stage;
  ASSERT_TRUE(stage.open());
  ASSERT_TRUE(within(10.0, [&] { return stage.headset->getFramesShown() > 5; }))
      << stage.headset->getStatus().message;
  EXPECT_EQ(stage.runtime->renderRequests().size(), 2u);

  stage.runtime->runTaskSync([&](PhScene &) { stage.view->setEnabled(false); });
  EXPECT_TRUE(
      within(3.0, [&] { return stage.runtime->renderRequests().empty(); }));
  const uint64_t shown = stage.headset->getFramesShown();
  std::this_thread::sleep_for(std::chrono::milliseconds(100));
  EXPECT_EQ(stage.headset->getFramesShown(), shown);
  // Back on its own clock.
  std::this_thread::sleep_for(std::chrono::milliseconds(500));
  EXPECT_GT(stage.runtime->getCurrentFPS(), 30.0f);
  expectNoMisuse();
}

// Against a real runtime, when one is named:
//   PHANTOM_OPENXR_REAL=/usr/share/openxr/1/openxr_monado.json
//   PhantomOpenXRTest
//       --gtest_filter='PhOpenXrRealRuntime.*'
// A real runtime has its own idea of everything the fake only reads the
// specification for. What it shows cannot be read back from here: this says
// that it takes what it is given, for as long as it is asked.
TEST(PhOpenXrRealRuntime, TakesWhatItIsGiven) {
  const char *manifest = std::getenv("PHANTOM_OPENXR_REAL");
  if (!manifest || !*manifest)
    GTEST_SKIP() << "set PHANTOM_OPENXR_REAL to a runtime's manifest";
  if (loaderIgnoresRuntimeJson())
    GTEST_SKIP() << kElevated;
  PhEnvironment::set("XR_RUNTIME_JSON", manifest);
  ASSERT_TRUE(PhEngine::getInstance().initialize());
  // However this test ends: left to the engine's static destruction, it
  // finalizes after the plugins' statics have gone.
  struct Finalize {
    ~Finalize() { PhEngine::getInstance().finalize(); }
  } finalize;
  {
    XrStage stage;
    ASSERT_TRUE(stage.open());
    const bool shown =
        within(20.0, [&] { return stage.headset->getFramesShown() >= 300; });
    const uint64_t blank = stage.headset->getFramesBlank();
    std::cout << stage.headset->getRuntimeName() << ": "
              << stage.headset->getEyeWidth() << "x"
              << stage.headset->getEyeHeight() << " per eye, "
              << stage.headset->getFramesShown() << " frames shown, " << blank
              << " blank; scene at " << stage.runtime->getCurrentFPS()
              << " fps; " << stage.headset->getStatus().message << "\n";
    EXPECT_TRUE(shown) << stage.headset->getStatus().message;
    EXPECT_EQ(stage.headset->getFramesRefused(), 0u);
    EXPECT_EQ(stage.headset->getBindingsRefused(), 0u);
    EXPECT_TRUE(stage.headset->isStreaming());
    // The session's first frames, before the first picture.
    EXPECT_LT(blank, 30u);

    // A tracked node follows what the runtime says, whatever that is.
    const auto head = stage.headset->find<PhPoseSensor>("Head");
    ASSERT_NE(head, nullptr);
    const auto pose = head->latest();
    ASSERT_TRUE(pose);
    std::cout << "head at " << pose->position.x() << " " << pose->position.y()
              << " " << pose->position.z() << "\n";

    // Asked to go again: a new session on the same runtime.
    stage.headset->setRenderScale(0.5f);
    const uint64_t before = stage.headset->getFramesShown();
    EXPECT_TRUE(within(20.0, [&] {
      return stage.headset->getFramesShown() > before + 60;
    })) << stage.headset->getStatus().message;
    std::cout << "at half size: " << stage.headset->getEyeWidth() << "x"
              << stage.headset->getEyeHeight() << "\n";
  }
}
