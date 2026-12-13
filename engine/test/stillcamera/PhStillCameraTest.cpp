#include <core/PhByteArray.hpp>
#include <core/PhColor.hpp>
#include <core/PhImage.hpp>
#include <core/PhImageOps.hpp>
#include <device/sensor/PhSensors.hpp>
#include <device/stillcamera/PhStillCamera.hpp>
#include <reflection/PhTypeInfo.hpp>
#include <reflection/PhTypeRegistry.hpp>
#include <resource/device/PhStillCameraResource.hpp>
#include <scene/graph/PhAsyncGraphNode.hpp>
#include <scene/graph/PhGraphPort.hpp>
#include <scene/graph/nodes/device/PhStillCaptureNode.hpp>

#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <mutex>
#include <thread>

#include <gtest/gtest.h>

namespace {

namespace fs = std::filesystem;

bool waitFor(const std::function<bool()> &condition,
             std::chrono::milliseconds limit = std::chrono::seconds(15)) {
  const auto end = std::chrono::steady_clock::now() + limit;
  while (std::chrono::steady_clock::now() < end) {
    if (condition())
      return true;
    std::this_thread::sleep_for(std::chrono::milliseconds(2));
  }
  return condition();
}

std::vector<uint8_t> makeJpeg(int width, int height) {
  auto image =
      PhImage::createSolid(width, height, PhColor(0.8f, 0.4f, 0.2f, 1.f));
  auto rgb = PhImageOps::convert(*image, PhPixelFormat::RGB8);
  PhByteArray bytes;
  EXPECT_TRUE(rgb->encode("jpg", bytes));
  return {bytes.data(), bytes.data() + bytes.size()};
}

// What the fake body remembers, kept by the test past the handle's life.
struct Body {
  std::mutex mutex;
  bool connected = true;
  bool openRefused = false;
  bool hasLiveView = true;
  bool liveView = false;
  int liveViewOns = 0;
  int opened = 0;
  int closed = 0;
  bool notReady = false;
  bool grabFails = false;
  bool captureFails = false;
  bool lost = false;
  bool lastKeep = false;
  int captures = 0;
  int focuses = 0;
  int controlReads = 0;
  std::vector<std::pair<std::string, std::string>> sets;
  std::map<std::string, std::string> values{{"iso", "100"},
                                            {"aperture", "auto"}};
  std::map<std::string, std::vector<std::string>> choices{
      {"iso", {"100", "200", "400"}}, {"aperture", {"auto"}}};
  bool changed = false;
  bool setRaisesChange = false;
  std::vector<PhStillPhoto> nextPhotos;
  std::vector<uint8_t> frame = makeJpeg(64, 48);
};

class FakeCamera : public PhStillCamera {
public:
  explicit FakeCamera(std::shared_ptr<Body> body) : _body(std::move(body)) {}
  ~FakeCamera() override {
    std::lock_guard<std::mutex> lock(_body->mutex);
    ++_body->closed;
    _body->liveView = false;
  }

  bool poll(bool &controlsChanged, std::string &error) override {
    std::lock_guard<std::mutex> lock(_body->mutex);
    if (_body->lost) {
      error = "unplugged";
      return false;
    }
    controlsChanged = _body->changed;
    _body->changed = false;
    return true;
  }

  bool setLiveView(bool on, std::string &error) override {
    std::lock_guard<std::mutex> lock(_body->mutex);
    if (on && !_body->hasLiveView) {
      error = "no live view on this body";
      return false;
    }
    _body->liveView = on;
    if (on)
      ++_body->liveViewOns;
    return true;
  }

  PhStillGrab grabLiveView(std::vector<uint8_t> &jpeg,
                           std::string &error) override {
    std::lock_guard<std::mutex> lock(_body->mutex);
    if (_body->grabFails) {
      error = "stopped";
      return PhStillGrab::Failed;
    }
    if (_body->notReady)
      return PhStillGrab::NotReady;
    jpeg = _body->frame;
    return PhStillGrab::Frame;
  }

  bool capture(bool keepOnCamera, std::vector<PhStillPhoto> &photos,
               std::string &error) override {
    std::lock_guard<std::mutex> lock(_body->mutex);
    _body->lastKeep = keepOnCamera;
    if (_body->captureFails) {
      error = "no focus";
      return false;
    }
    ++_body->captures;
    photos = _body->nextPhotos;
    return true;
  }

  bool autofocus(std::string &error) override {
    (void)error;
    std::lock_guard<std::mutex> lock(_body->mutex);
    ++_body->focuses;
    return true;
  }

  std::vector<PhStillCameraControl> controls() override {
    std::lock_guard<std::mutex> lock(_body->mutex);
    ++_body->controlReads;
    std::vector<PhStillCameraControl> list;
    for (const auto &[name, value] : _body->values) {
      PhStillCameraControl control;
      control.name = name;
      control.label = name;
      control.value = value;
      control.choices = _body->choices[name];
      list.push_back(control);
    }
    return list;
  }

  bool setControl(const std::string &name, const std::string &value,
                  std::string &error) override {
    std::lock_guard<std::mutex> lock(_body->mutex);
    _body->sets.emplace_back(name, value);
    const auto &offered = _body->choices[name];
    if (std::ranges::find(offered, value) == offered.end()) {
      error = "not offered";
      return false;
    }
    _body->values[name] = value;
    _body->changed = _body->setRaisesChange;
    return true;
  }

private:
  std::shared_ptr<Body> _body;
};

class FakeCameraResource : public PhStillCameraResource {
public:
  explicit FakeCameraResource(std::shared_ptr<Body> body,
                              std::string id = "Canon EOS 100D@3-7",
                              std::string name = "Canon EOS 100D")
      : body(std::move(body)), id(std::move(id)), model(std::move(name)) {}
  ~FakeCameraResource() override { stopDriver(); }

  std::shared_ptr<Body> body;
  std::string id;
  std::string model;

protected:
  std::vector<PhStillCameraInfo> listCameras() const override {
    std::lock_guard<std::mutex> lock(body->mutex);
    if (!body->connected)
      return {};
    return {{id, model}};
  }

  std::unique_ptr<PhStillCamera> openCamera(const PhStillCameraInfo &,
                                            std::string &error) override {
    std::lock_guard<std::mutex> lock(body->mutex);
    if (body->openRefused) {
      error = "held by another program";
      return nullptr;
    }
    ++body->opened;
    return std::make_unique<FakeCamera>(body);
  }
};

fs::path freshDirectory(const char *name) {
  fs::path dir = fs::temp_directory_path() / "PhStillCameraTest" / name;
  fs::remove_all(dir);
  return dir;
}

} // namespace

TEST(PhStillCameraResource, OffersItsSensorsAndServiceAndIsNoDeviceOfItsOwn) {
  auto body = std::make_shared<Body>();
  FakeCameraResource camera(body);
  EXPECT_TRUE(camera.find<PhCameraSensor>("Live View"));
  EXPECT_TRUE(camera.find<PhCameraSensor>("Photo"));
  EXPECT_TRUE(camera.findService<PhStillCameraAccess>());
  PhTypeInfo *base = PhTypeRegistry::getTypeByName("StillCameraResource");
  ASSERT_NE(base, nullptr);
  EXPECT_EQ(base->getConstructorCount(), 0u);
}

TEST(PhStillCameraResource, PublishesLiveViewWhileInUseAndClosesAfter) {
  auto body = std::make_shared<Body>();
  FakeCameraResource camera(body);
  auto sensor = camera.find<PhCameraSensor>("Live View");
  camera.enable();
  ASSERT_TRUE(waitFor([&] { return sensor->frameCount() > 2; }));
  EXPECT_TRUE(camera.isStreaming());
  EXPECT_EQ(sensor->latest()->image->width(), 64);
  EXPECT_EQ(sensor->latest()->intrinsics.height, 48);
  camera.disable();
  EXPECT_FALSE(camera.isStreaming());
  EXPECT_EQ(body->closed, 1);
}

TEST(PhStillCameraResource,
     LiveViewCanBeTurnedOffAndABodyWithoutOneStillShoots) {
  auto body = std::make_shared<Body>();
  body->hasLiveView = false;
  body->nextPhotos = {{"IMG_0001.JPG", makeJpeg(32, 32)}};
  FakeCameraResource camera(body);
  camera.setSaveDirectory("");
  camera.enable();
  ASSERT_TRUE(waitFor([&] { return camera.isStreaming(); }));
  auto access = camera.findService<PhStillCameraAccess>();
  const auto result = access->capture();
  EXPECT_TRUE(result.ok) << result.error;
  EXPECT_EQ(camera.find<PhCameraSensor>("Live View")->frameCount(), 0u);
  EXPECT_EQ(camera.find<PhCameraSensor>("Photo")->frameCount(), 1u);
  camera.disable();

  body->hasLiveView = true;
  camera.setLiveView(false);
  camera.enable();
  ASSERT_TRUE(waitFor([&] { return camera.isStreaming(); }));
  std::this_thread::sleep_for(std::chrono::milliseconds(50));
  EXPECT_EQ(body->liveViewOns, 0);
  camera.setLiveView(true);
  ASSERT_TRUE(waitFor([&] {
    return camera.find<PhCameraSensor>("Live View")->frameCount() > 0;
  }));
  camera.disable();
}

TEST(PhStillCameraResource, LiveViewThatStopsIsTurnedOnAgain) {
  auto body = std::make_shared<Body>();
  FakeCameraResource camera(body);
  auto sensor = camera.find<PhCameraSensor>("Live View");
  camera.enable();
  ASSERT_TRUE(waitFor([&] { return sensor->frameCount() > 0; }));
  {
    std::lock_guard<std::mutex> lock(body->mutex);
    body->grabFails = true;
  }
  // Off first: the failures are counted, then it is switched off.
  ASSERT_TRUE(waitFor([&] {
    std::lock_guard<std::mutex> lock(body->mutex);
    return !body->liveView;
  }));
  {
    std::lock_guard<std::mutex> lock(body->mutex);
    body->grabFails = false;
  }
  const uint64_t before = sensor->frameCount();
  ASSERT_TRUE(waitFor([&] { return sensor->frameCount() > before; },
                      std::chrono::seconds(8)));
  EXPECT_EQ(body->liveViewOns, 2);
  camera.disable();
}

TEST(PhStillCameraResource, CaptureSavesEveryFileAndDecodesWhatItCan) {
  auto body = std::make_shared<Body>();
  // RAW first, as a body writes RAW + JPEG: the path is the RAW, the picture is
  // the JPEG.
  body->nextPhotos = {{"IMG_0001.CR2", {1, 2, 3, 4}},
                      {"IMG_0001.JPG", makeJpeg(100, 60)}};
  const fs::path directory = freshDirectory("Saves");
  FakeCameraResource camera(body);
  camera.setSaveDirectory(directory.string());
  camera.setLiveView(false);
  camera.enable();
  ASSERT_TRUE(waitFor([&] { return camera.isStreaming(); }));

  auto result = camera.findService<PhStillCameraAccess>()->capture();
  ASSERT_TRUE(result.ok) << result.error;
  ASSERT_EQ(result.paths.size(), 2u);
  EXPECT_EQ(fs::path(result.paths[0]).extension(), ".CR2");
  EXPECT_EQ(fs::file_size(result.paths[0]), 4u);
  EXPECT_TRUE(
      fs::path(result.paths[0]).filename().string().ends_with("IMG_0001.CR2"));
  ASSERT_TRUE(result.image);
  EXPECT_EQ(result.image->width(), 100);
  auto photo = camera.find<PhCameraSensor>("Photo");
  EXPECT_EQ(photo->frameCount(), 1u);
  EXPECT_EQ(photo->latest()->image->height(), 60);

  // The camera counts to 9999 and back: a second one in the same second is a
  // second file.
  auto again = camera.findService<PhStillCameraAccess>()->capture();
  ASSERT_TRUE(again.ok);
  EXPECT_NE(again.paths[0], result.paths[0]);
  EXPECT_TRUE(fs::exists(result.paths[0]));
  EXPECT_EQ(body->lastKeep, false);
  camera.setKeepOnCamera(true);
  EXPECT_TRUE(camera.findService<PhStillCameraAccess>()->capture().ok);
  EXPECT_EQ(body->lastKeep, true);
  camera.disable();
}

TEST(PhStillCameraResource, ARawAloneIsSavedAndLeavesThePhotoSensorAlone) {
  auto body = std::make_shared<Body>();
  body->nextPhotos = {{"IMG_0001.CR2", {1, 2, 3, 4}}};
  const fs::path directory = freshDirectory("Raw");
  FakeCameraResource camera(body);
  camera.setSaveDirectory(directory.string());
  camera.setLiveView(false);
  camera.enable();
  ASSERT_TRUE(waitFor([&] { return camera.isStreaming(); }));
  const auto result = camera.findService<PhStillCameraAccess>()->capture();
  ASSERT_TRUE(result.ok);
  EXPECT_EQ(result.paths.size(), 1u);
  EXPECT_FALSE(result.image);
  EXPECT_EQ(camera.find<PhCameraSensor>("Photo")->frameCount(), 0u);
  camera.disable();
}

TEST(PhStillCameraResource, AFailureSaysWhy) {
  auto body = std::make_shared<Body>();
  FakeCameraResource camera(body);
  camera.setLiveView(false);
  auto access = camera.findService<PhStillCameraAccess>();

  // Not in use: there is nothing to ask, and the answer says so.
  auto closed = access->capture();
  EXPECT_FALSE(closed.ok);
  EXPECT_FALSE(closed.error.empty());

  camera.enable();
  ASSERT_TRUE(waitFor([&] { return camera.isStreaming(); }));
  body->captureFails = true;
  auto refused = access->capture();
  EXPECT_FALSE(refused.ok);
  EXPECT_EQ(refused.error, "no focus");
  camera.disable();
}

TEST(PhStillCameraResource, RetriesUntilTheCameraOpensAndSaysWhyItCannot) {
  auto body = std::make_shared<Body>();
  body->openRefused = true;
  FakeCameraResource camera(body);
  camera.setLiveView(false);
  camera.enable();
  ASSERT_TRUE(waitFor(
      [&] { return camera.getStatus().message == "held by another program"; }));
  EXPECT_FALSE(camera.isStreaming());
  {
    std::lock_guard<std::mutex> lock(body->mutex);
    body->openRefused = false;
  }
  ASSERT_TRUE(waitFor([&] { return camera.isStreaming(); }));
  EXPECT_EQ(camera.getStatus().message, "Canon EOS 100D");
  camera.disable();
}

TEST(PhStillCameraResource, AnUnpluggedCameraComesBack) {
  auto body = std::make_shared<Body>();
  FakeCameraResource camera(body);
  camera.setLiveView(false);
  camera.enable();
  ASSERT_TRUE(waitFor([&] { return camera.isStreaming(); }));
  {
    std::lock_guard<std::mutex> lock(body->mutex);
    body->lost = true;
    body->connected = false;
  }
  ASSERT_TRUE(waitFor([&] { return !camera.isStreaming(); }));
  EXPECT_FALSE(camera.findService<PhStillCameraAccess>()->capture().ok);
  {
    std::lock_guard<std::mutex> lock(body->mutex);
    body->lost = false;
    body->connected = true;
  }
  ASSERT_TRUE(waitFor([&] { return camera.isStreaming(); }));
  EXPECT_EQ(body->opened, 2);
  camera.disable();
}

TEST(PhStillCameraResource, ACameraIsFoundOnAnotherPortByItsModel) {
  auto body = std::make_shared<Body>();
  FakeCameraResource camera(body, "Canon EOS 100D@1-2");
  camera.setCamera("Canon EOS 100D@3-7");
  camera.setLiveView(false);
  camera.enable();
  ASSERT_TRUE(waitFor([&] { return camera.isStreaming(); }));
  camera.disable();

  // Not a different model.
  FakeCameraResource other(body, "Nikon D750@1-2", "Nikon D750");
  other.setCamera("Canon EOS 100D@3-7");
  other.setLiveView(false);
  other.enable();
  ASSERT_TRUE(
      waitFor([&] { return other.getStatus() != PhDiagnostic::notInUse(); }));
  EXPECT_FALSE(other.isStreaming());
  other.disable();
}

TEST(PhStillCameraResource, TwoAssetsCannotDriveOneCamera) {
  auto body = std::make_shared<Body>();
  FakeCameraResource a(body), b(body);
  a.setCamera("Canon EOS 100D@3-7");
  b.setCamera("Canon EOS 100D@3-7");
  a.setLiveView(false);
  b.setLiveView(false);
  a.enable();
  ASSERT_TRUE(waitFor([&] { return a.isStreaming(); }));
  b.enable();
  ASSERT_TRUE(waitFor([&] {
    return b.getStatus().message.find("another asset") != std::string::npos;
  }));
  EXPECT_FALSE(b.isStreaming());
  // Let go of it, and the other takes it.
  a.disable();
  ASSERT_TRUE(waitFor([&] { return b.isStreaming(); }));
  b.disable();
}

TEST(PhStillCameraResource,
     SendsItsSettingsOnOpenAndOnChangeAndLeavesEmptyOnesAlone) {
  auto body = std::make_shared<Body>();
  FakeCameraResource camera(body);
  camera.setLiveView(false);
  camera.setIso("400");
  camera.enable();
  ASSERT_TRUE(waitFor([&] {
    std::lock_guard<std::mutex> lock(body->mutex);
    return body->values["iso"] == "400";
  }));
  EXPECT_EQ(body->values["aperture"], "auto");

  camera.setIso("200");
  ASSERT_TRUE(waitFor([&] {
    std::lock_guard<std::mutex> lock(body->mutex);
    return body->values["iso"] == "200";
  }));
  // The dropdown comes from the body once it is open.
  ASSERT_TRUE(waitFor([&] {
    return camera.getIsoListStr().find("\n400\t400") != std::string::npos;
  }));
  EXPECT_NE(camera.getIsoListStr().find("(200)"), std::string::npos);
  camera.disable();
}

// ⚠️ Setting a control makes a real body report a change, which reads the list
// and would send the values again, forever, once a second.
TEST(PhStillCameraResource, ASettingAlreadyThereIsNotSentAgain) {
  auto body = std::make_shared<Body>();
  body->setRaisesChange = true;
  FakeCameraResource camera(body);
  camera.setLiveView(false);
  camera.setIso("400");
  camera.enable();
  ASSERT_TRUE(waitFor([&] {
    std::lock_guard<std::mutex> lock(body->mutex);
    return body->values["iso"] == "400";
  }));
  std::this_thread::sleep_for(std::chrono::milliseconds(2300));
  {
    std::lock_guard<std::mutex> lock(body->mutex);
    EXPECT_EQ(body->sets.size(), 1u);
  }
  camera.disable();
}

TEST(PhStillCameraResource, AValueTheDialRefusesWaitsForTheDial) {
  auto body = std::make_shared<Body>();
  FakeCameraResource camera(body);
  camera.setLiveView(false);
  camera.setAperture("5.6"); // the body is in P: only "auto"
  camera.enable();
  ASSERT_TRUE(waitFor([&] { return camera.isStreaming(); }));
  ASSERT_TRUE(waitFor([&] {
    return camera.getApertureListStr().find("not available now") !=
           std::string::npos;
  }));
  std::this_thread::sleep_for(std::chrono::milliseconds(100));
  EXPECT_EQ(body->values["aperture"], "auto");

  // Turned to Av.
  {
    std::lock_guard<std::mutex> lock(body->mutex);
    body->choices["aperture"] = {"4", "5.6", "8"};
    body->changed = true;
  }
  ASSERT_TRUE(waitFor(
      [&] {
        std::lock_guard<std::mutex> lock(body->mutex);
        return body->values["aperture"] == "5.6";
      },
      std::chrono::seconds(4)));
  camera.disable();
}

TEST(PhStillCameraResource, AnyControlCanBeSetOnceAndIsListed) {
  auto body = std::make_shared<Body>();
  body->values["imageformat"] = "L";
  body->choices["imageformat"] = {"L", "S1"};
  FakeCameraResource camera(body);
  camera.setLiveView(false);
  EXPECT_FALSE(camera.setControl("imageformat", "S1")); // not open
  camera.enable();
  ASSERT_TRUE(waitFor([&] { return camera.isStreaming(); }));
  EXPECT_FALSE(camera.setControl("imageformat", "nonsense"));
  EXPECT_TRUE(camera.setControl("imageformat", "S1"));
  const auto controls = camera.getControls();
  auto it =
      std::ranges::find(controls, "imageformat", &PhStillCameraControl::name);
  ASSERT_NE(it, controls.end());
  EXPECT_EQ(it->value, "S1");
  camera.disable();
}

TEST(PhStillCameraResource, AListedCameraIsNamedAndAMissingOneStaysListed) {
  auto body = std::make_shared<Body>();
  FakeCameraResource camera(body);
  EXPECT_NE(
      camera.getCameraListStr().find("Canon EOS 100D@3-7\tCanon EOS 100D"),
      std::string::npos);
  camera.setCamera("Nikon D750@1-1");
  EXPECT_NE(camera.getCameraListStr().find("(not connected)"),
            std::string::npos);
}

TEST(PhStillCameraResource, StopAllStopsWhatItPicks) {
  auto body = std::make_shared<Body>();
  FakeCameraResource camera(body);
  camera.setLiveView(false);
  camera.enable();
  ASSERT_TRUE(waitFor([&] { return camera.isStreaming(); }));
  PhSensorSourceResource::stopWorkersOf(
      [](const PhTypeInfo *) { return false; });
  EXPECT_TRUE(camera.isStreaming());
  PhSensorSourceResource::stopWorkersOf(
      [](const PhTypeInfo *) { return true; });
  EXPECT_FALSE(camera.isStreaming());
  EXPECT_EQ(body->closed, 1);
}

namespace {

void runAsync(PhAsyncGraphNode &node) {
  ASSERT_TRUE(waitFor([&] {
    node.process();
    return !node.running();
  }));
  node.process();
}

} // namespace

TEST(PhStillCaptureNode, AnUnwiredNodeSaysSo) {
  PhStillCaptureNode node;
  node.sceneLoad();
  node.sceneStart();
  auto ins = node.getInputs();
  auto outs = node.getOutputs();
  const uint64_t failed = outs[4]->revision();
  ins[0]->receivePulse(PhVariant(1));
  node.process();
  EXPECT_FALSE(node.running());
  EXPECT_FALSE(outs[2]->value().toString().empty());
  EXPECT_EQ(outs[4]->revision(), failed + 1);
  node.sceneUnload();
}

TEST(PhStillCaptureNode, ShootsOnThePulseAndFiresDone) {
  auto body = std::make_shared<Body>();
  body->nextPhotos = {{"IMG_0001.JPG", makeJpeg(80, 40)}};
  const fs::path directory = freshDirectory("Node");
  auto camera = std::make_shared<FakeCameraResource>(body);
  camera->setSaveDirectory(directory.string());
  camera->setLiveView(false);

  PhStillCaptureNode node;
  node.setDevice(std::static_pointer_cast<PhSensorSourceResource>(camera));
  node.sceneLoad();
  node.sceneStart();
  ASSERT_TRUE(waitFor([&] { return camera->isStreaming(); }));

  auto ins = node.getInputs();
  auto outs = node.getOutputs();
  node.process();
  EXPECT_EQ(body->captures, 0); // no pulse, no picture
  const uint64_t done = outs[3]->revision();

  // The value of a pulse means nothing: a source that starts over counts from 1
  // again, and that is still a pulse.
  ins[0]->receivePulse(PhVariant(1));
  runAsync(node);
  EXPECT_EQ(body->captures, 1);
  EXPECT_EQ(outs[3]->revision(), done + 1);
  auto image = outs[0]->value().getAs<PhImage>();
  ASSERT_TRUE(image);
  EXPECT_EQ(image->width(), 80);
  EXPECT_TRUE(fs::exists(outs[1]->value().toString()));
  EXPECT_TRUE(outs[2]->value().toString().empty());

  ins[0]->receivePulse(PhVariant(1));
  runAsync(node);
  EXPECT_EQ(body->captures, 2);
  EXPECT_EQ(outs[3]->revision(), done + 2);

  body->captureFails = true;
  const uint64_t failed = outs[4]->revision();
  ins[0]->receivePulse(PhVariant(1));
  runAsync(node);
  EXPECT_EQ(outs[4]->revision(), failed + 1);
  EXPECT_EQ(outs[2]->value().toString(), "no focus");

  node.sceneUnload();
  EXPECT_FALSE(camera->isStreaming());
}

TEST(PhStillCaptureNode, FocusesFirstWhenBothArriveTogether) {
  auto body = std::make_shared<Body>();
  body->nextPhotos = {{"IMG_0001.JPG", makeJpeg(8, 8)}};
  auto camera = std::make_shared<FakeCameraResource>(body);
  camera->setSaveDirectory("");
  camera->setLiveView(false);
  PhStillCaptureNode node;
  node.setDevice(std::static_pointer_cast<PhSensorSourceResource>(camera));
  node.sceneLoad();
  node.sceneStart();
  ASSERT_TRUE(waitFor([&] { return camera->isStreaming(); }));
  auto ins = node.getInputs();
  node.process();

  ins[0]->receivePulse(PhVariant(1));
  ins[1]->receivePulse(PhVariant(1));
  runAsync(node);
  EXPECT_EQ(body->focuses, 1);
  EXPECT_EQ(body->captures, 0);
  EXPECT_TRUE(node.needsGraphTick()); // the shutter is still waiting
  runAsync(node);
  EXPECT_EQ(body->captures, 1);
  node.sceneUnload();
}
