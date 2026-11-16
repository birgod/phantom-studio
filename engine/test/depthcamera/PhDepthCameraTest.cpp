#include <core/PhImage.hpp>
#include <reflection/PhTypeInfo.hpp>
#include <reflection/PhTypeRegistry.hpp>
#include <resource/device/PhDepthCameraResource.hpp>

#include <atomic>
#include <chrono>
#include <functional>
#include <mutex>
#include <stdexcept>
#include <thread>

#include <gtest/gtest.h>

namespace {

using Mode = PhDepthCameraMode;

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

// What the fake SDK remembers, past any one camera's life.
struct Rig {
  std::mutex mutex;
  std::vector<PhDepthCameraInfo> connected{{"A1", "Fake D435", {}, {}, {}}};
  std::string refuse;
  bool throwOnOpen = false;
  bool throwOnPump = false;
  bool silent = false;
  bool reachEnd = false;
  std::atomic<int> opened{0};
  std::atomic<int> closed{0};
  std::atomic<int> listed{0};
  std::atomic<int> liveApplied{0};
  PhDepthCameraConfig lastConfig;
  PhDepthCameraInfo modesOnceOpen;
};

class FakeCamera : public PhDepthCamera {
public:
  FakeCamera(std::shared_ptr<Rig> rig, std::string serial,
             PhDepthCameraSensors sensors)
      : _rig(std::move(rig)), _serial(std::move(serial)),
        _sensors(std::move(sensors)) {}
  ~FakeCamera() override {
    phDepthCameraRelease(_serial);
    ++_rig->closed;
  }

  const std::string &serial() const override { return _serial; }
  const std::string &name() const override { return _name; }
  bool ended() const override {
    std::lock_guard<std::mutex> lock(_rig->mutex);
    return _rig->reachEnd;
  }
  PhDepthCameraInfo modes() const override {
    std::lock_guard<std::mutex> lock(_rig->mutex);
    return _rig->modesOnceOpen;
  }

  bool pump(std::chrono::milliseconds timeout) override {
    std::this_thread::sleep_for(
        std::min(timeout, std::chrono::milliseconds(5)));
    std::lock_guard<std::mutex> lock(_rig->mutex);
    if (_rig->throwOnPump)
      throw std::runtime_error("a bad frame");
    if (_rig->silent)
      return false;
    if (_sensors.depth)
      _sensors.depth->publish(PhDepthFrame{});
    return true;
  }

private:
  std::shared_ptr<Rig> _rig;
  std::string _serial;
  std::string _name = "Fake D435";
  PhDepthCameraSensors _sensors;
};

class FakeCameraResource : public PhDepthCameraResource {
public:
  explicit FakeCameraResource(std::shared_ptr<Rig> rig) : rig(std::move(rig)) {}
  ~FakeCameraResource() override { stopDriver(); }

  std::shared_ptr<Rig> rig;
  std::atomic<bool> repeat{true};

  void changeOwnSetting() { restartDriver(); }
  void changeLiveSetting() { applyLiveSettingsSoon(); }

protected:
  std::vector<PhDepthCameraInfo> listCameras() const override {
    ++rig->listed;
    std::lock_guard<std::mutex> lock(rig->mutex);
    return rig->connected;
  }

  std::unique_ptr<PhDepthCamera> openCamera(const PhDepthCameraConfig &config,
                                            const PhDepthCameraSensors &sensors,
                                            std::string &why) override {
    std::lock_guard<std::mutex> lock(rig->mutex);
    if (rig->throwOnOpen)
      throw std::runtime_error("the SDK threw");
    if (!rig->refuse.empty()) {
      why = rig->refuse;
      return nullptr;
    }
    rig->lastConfig = config;
    std::string serial = config.serial;
    if (serial.empty()) {
      for (const auto &camera : rig->connected)
        if (!phDepthCameraIsClaimed(camera.serial)) {
          serial = camera.serial;
          break;
        }
    }
    if (serial.empty()) {
      why = "no camera connected";
      return nullptr;
    }
    if (!phDepthCameraClaim(serial)) {
      why = serial + " is already driven by another asset";
      return nullptr;
    }
    ++rig->opened;
    return std::make_unique<FakeCamera>(rig, serial, sensors);
  }

  void applyLiveCameraSettings(PhDepthCamera &) override { ++rig->liveApplied; }
  bool repeatsWhenEnded() const override { return repeat; }
};

std::vector<std::string> sensorNames(PhSensorSourceResource &device) {
  std::vector<std::string> names;
  for (const auto &sensor : device.getSensors())
    names.push_back(sensor->name());
  return names;
}

} // namespace

TEST(PhDepthCameraMode, ReadsAndWritesTheFormAnAssetStores) {
  const Mode mode = Mode::parse("848x480@30");
  EXPECT_EQ(mode, (Mode{848, 480, 30}));
  EXPECT_EQ(mode.toString(), "848x480@30");
  EXPECT_EQ(mode.label(), "848 x 480  30 fps");
  EXPECT_TRUE(Mode::parse("").isDefault());
  EXPECT_TRUE(Mode::parse("not a mode").isDefault());
  EXPECT_TRUE(Mode::parse("0x480@30").isDefault());
  EXPECT_EQ(Mode{}.toString(), "");
}

TEST(PhDepthCameraMode, BiggestThenFastestComeFirst) {
  EXPECT_LT((Mode{1280, 720, 30}), (Mode{848, 480, 90}));
  EXPECT_LT((Mode{848, 480, 90}), (Mode{848, 480, 30}));
}

TEST(PhDepthCameraImagePool, ReusesABufferNobodyHolds) {
  PhDepthCameraImagePool pool;
  auto first = pool.acquire(4, 4, PhPixelFormat::R32F);
  const PhImage *address = first.get();
  auto held = pool.acquire(4, 4, PhPixelFormat::R32F);
  EXPECT_NE(held.get(), address); // first is still in someone's hands
  first.reset();
  EXPECT_EQ(pool.acquire(4, 4, PhPixelFormat::R32F).get(), address);
  EXPECT_NE(pool.acquire(8, 4, PhPixelFormat::R32F).get(), address);
}

TEST(PhDepthCameraResource, IsNoDeviceOfItsOwn) {
  PhTypeInfo *base = PhTypeRegistry::getTypeByName("DepthCameraResource");
  ASSERT_NE(base, nullptr);
  EXPECT_EQ(base->getConstructorCount(), 0u);
}

TEST(PhDepthCameraResource, DeclaresWhatItsSettingsAskForAndKeepsTheRest) {
  FakeCameraResource camera(std::make_shared<Rig>());
  EXPECT_EQ(sensorNames(camera), (std::vector<std::string>{"Color", "Depth"}));
  auto depth = camera.find<PhDepthSensor>("Depth");

  camera.setInfrared(true);
  camera.setImu(true);
  EXPECT_EQ(sensorNames(camera),
            (std::vector<std::string>{"Color", "Depth", "Infrared 1",
                                      "Infrared 2", "IMU"}));
  // A consumer holding one keeps receiving from it.
  EXPECT_EQ(camera.find<PhDepthSensor>("Depth"), depth);

  camera.setColor(false);
  EXPECT_FALSE(camera.find<PhCameraSensor>("Color"));
}

TEST(PhDepthCameraResource, StreamsWhileInUseAndClosesAfter) {
  auto rig = std::make_shared<Rig>();
  FakeCameraResource camera(rig);
  auto depth = camera.find<PhDepthSensor>("Depth");
  camera.enable();
  ASSERT_TRUE(waitFor([&] { return depth->frameCount() > 2; }));
  EXPECT_TRUE(camera.isStreaming());
  EXPECT_EQ(camera.getDeviceName(), "Fake D435");
  EXPECT_EQ(camera.getStatus().message, "Fake D435 (A1)");
  camera.disable();
  EXPECT_FALSE(camera.isStreaming());
  EXPECT_EQ(rig->closed, 1);
  EXPECT_EQ(camera.getStatus(), PhDiagnostic::notInUse());
}

TEST(PhDepthCameraResource, AnEditRestartsWithTheNewSettings) {
  auto rig = std::make_shared<Rig>();
  FakeCameraResource camera(rig);
  camera.enable();
  ASSERT_TRUE(waitFor([&] { return rig->opened == 1; }));

  camera.setDepthMode("640x480@15");
  ASSERT_TRUE(waitFor([&] { return rig->opened == 2; }));
  {
    std::lock_guard<std::mutex> lock(rig->mutex);
    EXPECT_EQ(rig->lastConfig.depthMode, (Mode{640, 480, 15}));
  }
  EXPECT_EQ(camera.getDepthMode(), "640x480@15");

  // The same value is no edit.
  camera.setDepthMode("640x480@15");
  std::this_thread::sleep_for(std::chrono::milliseconds(150));
  EXPECT_EQ(rig->opened, 2);

  camera.setRegisterColor(false);
  ASSERT_TRUE(waitFor([&] { return rig->opened == 3; }));

  // What the derived type adds, through the same door.
  camera.changeOwnSetting();
  ASSERT_TRUE(waitFor([&] { return rig->opened == 4; }));
  camera.disable();
}

TEST(PhDepthCameraResource, LiveSettingsApplyAtEachStartAndEachChangeOnly) {
  auto rig = std::make_shared<Rig>();
  FakeCameraResource camera(rig);
  camera.enable();
  ASSERT_TRUE(waitFor([&] { return rig->liveApplied == 1; }));
  std::this_thread::sleep_for(std::chrono::milliseconds(100));
  EXPECT_EQ(rig->liveApplied, 1); // not every frame

  camera.changeLiveSetting();
  ASSERT_TRUE(waitFor([&] { return rig->liveApplied == 2; }));
  EXPECT_EQ(rig->opened, 1); // and without restarting

  camera.setColorMode("640x480@30");
  ASSERT_TRUE(waitFor([&] { return rig->opened == 2; }));
  ASSERT_TRUE(waitFor([&] { return rig->liveApplied == 3; })); // a new camera
  camera.disable();
}

TEST(PhDepthCameraResource, KeepsTryingAndSaysWhy) {
  auto rig = std::make_shared<Rig>();
  rig->refuse = "held by another program";
  FakeCameraResource camera(rig);
  camera.enable();
  ASSERT_TRUE(waitFor(
      [&] { return camera.getStatus().message == "held by another program"; }));
  EXPECT_FALSE(camera.isStreaming());
  {
    std::lock_guard<std::mutex> lock(rig->mutex);
    rig->refuse.clear();
  }
  ASSERT_TRUE(waitFor([&] { return camera.isStreaming(); }));
  camera.disable();
}

TEST(PhDepthCameraResource, AnEditIsTriedAtOnceEvenWhileWaitingOutAFailure) {
  auto rig = std::make_shared<Rig>();
  rig->refuse = "no such camera";
  FakeCameraResource camera(rig);
  camera.enable();
  ASSERT_TRUE(
      waitFor([&] { return camera.getStatus().message == "no such camera"; }));
  {
    std::lock_guard<std::mutex> lock(rig->mutex);
    rig->refuse.clear();
  }
  const auto start = std::chrono::steady_clock::now();
  camera.setSerial("A1");
  ASSERT_TRUE(waitFor([&] { return camera.isStreaming(); }));
  EXPECT_LT(std::chrono::steady_clock::now() - start,
            std::chrono::milliseconds(800)); // not the second's retry
  camera.disable();
}

TEST(PhDepthCameraResource, AnSdkThatThrowsDoesNotTakeTheThreadDown) {
  auto rig = std::make_shared<Rig>();
  rig->throwOnOpen = true;
  FakeCameraResource camera(rig);
  auto depth = camera.find<PhDepthSensor>("Depth");
  camera.enable();
  ASSERT_TRUE(
      waitFor([&] { return camera.getStatus().message == "the SDK threw"; }));
  {
    std::lock_guard<std::mutex> lock(rig->mutex);
    rig->throwOnOpen = false;
    rig->throwOnPump = true;
  }
  ASSERT_TRUE(waitFor([&] { return camera.isStreaming(); }));
  std::this_thread::sleep_for(std::chrono::milliseconds(50));
  EXPECT_EQ(depth->frameCount(), 0u);
  {
    std::lock_guard<std::mutex> lock(rig->mutex);
    rig->throwOnPump = false;
  }
  EXPECT_TRUE(waitFor([&] { return depth->frameCount() > 0; }));
  camera.disable();
}

TEST(PhDepthCameraResource, ACameraThatFallsSilentIsStartedAgain) {
  auto rig = std::make_shared<Rig>();
  FakeCameraResource camera(rig);
  camera.enable();
  ASSERT_TRUE(waitFor([&] { return rig->opened == 1; }));
  {
    std::lock_guard<std::mutex> lock(rig->mutex);
    rig->silent = true;
  }
  ASSERT_TRUE(waitFor([&] { return rig->opened == 2; }));
  EXPECT_EQ(rig->closed, 1);
  camera.disable();
}

TEST(PhDepthCameraResource, ARecordingThatEndsPlaysAgainOrWaitsForAnEdit) {
  auto rig = std::make_shared<Rig>();
  FakeCameraResource camera(rig);
  camera.enable();
  ASSERT_TRUE(waitFor([&] { return rig->opened == 1; }));
  {
    std::lock_guard<std::mutex> lock(rig->mutex);
    rig->reachEnd = true;
  }
  ASSERT_TRUE(waitFor([&] { return rig->opened >= 2; }));
  camera.repeat = false;
  ASSERT_TRUE(waitFor([&] {
    return camera.getStatus().message.find("played to the end") !=
           std::string::npos;
  }));
  const int opened = rig->opened;
  std::this_thread::sleep_for(std::chrono::milliseconds(200));
  EXPECT_EQ(rig->opened, opened);
  EXPECT_FALSE(camera.isStreaming());

  {
    std::lock_guard<std::mutex> lock(rig->mutex);
    rig->reachEnd = false;
  }
  camera.changeOwnSetting();
  ASSERT_TRUE(waitFor([&] { return camera.isStreaming(); }));
  camera.disable();
}

TEST(PhDepthCameraResource, TwoAssetsCannotDriveOneCamera) {
  auto rig = std::make_shared<Rig>();
  FakeCameraResource a(rig), b(rig);
  a.setSerial("A1");
  b.setSerial("A1");
  a.enable();
  ASSERT_TRUE(waitFor([&] { return a.isStreaming(); }));
  b.enable();
  ASSERT_TRUE(waitFor([&] {
    return b.getStatus().message.find("another asset") != std::string::npos;
  }));
  EXPECT_FALSE(b.isStreaming());
  a.disable();
  ASSERT_TRUE(waitFor([&] { return b.isStreaming(); }));
  b.disable();
  EXPECT_FALSE(phDepthCameraIsClaimed("A1"));
}

TEST(PhDepthCameraResource, ListsCamerasAndKeepsTheAnswerForAMoment) {
  auto rig = std::make_shared<Rig>();
  FakeCameraResource camera(rig);
  EXPECT_EQ(camera.getDeviceListStr(), "A1\tFake D435 (A1)");
  camera.getDeviceListStr();
  camera.getDepthModeListStr();
  EXPECT_EQ(rig->listed, 1);
}

TEST(PhDepthCameraResource, DepthModesAreThoseInfraredCanRunToo) {
  auto rig = std::make_shared<Rig>();
  auto &info = rig->connected[0];
  info.depthModes = {{848, 480, 90}, {848, 480, 30}};
  info.infraredModes = {{848, 480, 30}};
  info.colorModes = {{640, 480, 30}};
  FakeCameraResource camera(rig);
  const std::string both = "\tCamera default\n848x480@90\t848 x 480  90 fps\n"
                           "848x480@30\t848 x 480  30 fps";
  EXPECT_EQ(camera.getDepthModeListStr(), both);
  camera.setInfrared(true);
  EXPECT_EQ(camera.getDepthModeListStr(),
            "\tCamera default\n848x480@30\t848 x 480  30 fps");
  EXPECT_NE(camera.getColorModeListStr().find("640x480@30"), std::string::npos);

  // What this camera cannot run stays listed, so the panel shows what is set.
  camera.setColorMode("7x7@1");
  EXPECT_NE(
      camera.getColorModeListStr().find("7x7@1\t7 x 7  1 fps (not available)"),
      std::string::npos);
}

TEST(PhDepthCameraResource, AnSdkThatOnlySaysOnceOpenListsThemAfter) {
  auto rig = std::make_shared<Rig>();
  rig->modesOnceOpen.depthModes = {{640, 576, 30}};
  FakeCameraResource camera(rig);
  EXPECT_EQ(camera.getDepthModeListStr(), "\tCamera default");
  camera.enable();
  ASSERT_TRUE(waitFor([&] { return camera.isStreaming(); }));
  EXPECT_NE(camera.getDepthModeListStr().find("640x576@30"), std::string::npos);
  camera.disable();
}

TEST(PhDepthCameraResource, StopAllStopsWhatItPicks) {
  auto rig = std::make_shared<Rig>();
  FakeCameraResource camera(rig);
  camera.enable();
  ASSERT_TRUE(waitFor([&] { return camera.isStreaming(); }));
  PhSensorSourceResource::stopWorkersOf(
      [](const PhTypeInfo *) { return false; });
  EXPECT_TRUE(camera.isStreaming());
  PhSensorSourceResource::stopWorkersOf(
      [](const PhTypeInfo *) { return true; });
  EXPECT_FALSE(camera.isStreaming());
  EXPECT_EQ(rig->closed, 1);
}
