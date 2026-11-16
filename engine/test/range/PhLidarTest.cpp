#include <reflection/PhTypeInfo.hpp>
#include <reflection/PhTypeRegistry.hpp>
#include <resource/device/PhLidarResource.hpp>

#include <atomic>
#include <chrono>
#include <functional>
#include <mutex>
#include <stdexcept>
#include <thread>

#include <gtest/gtest.h>

namespace {

using Clock = std::chrono::steady_clock;

bool waitFor(const std::function<bool()> &condition,
             std::chrono::milliseconds limit = std::chrono::seconds(15)) {
  const auto end = Clock::now() + limit;
  while (Clock::now() < end) {
    if (condition())
      return true;
    std::this_thread::sleep_for(std::chrono::milliseconds(2));
  }
  return condition();
}

// What the fake SDK remembers, past any one scanner's life.
struct Rig {
  std::mutex mutex;
  std::string refuse;
  bool throwOnOpen = false;
  bool throwOnPump = false;
  bool failPump = false;
  bool silent = false;
  bool finished = false;
  std::string serial;
  PhLidarConfig lastConfig;
  std::atomic<int> opened{0};
  std::atomic<int> closed{0};
  std::atomic<int> pumps{0};
  std::atomic<int> packets{0};
};

// The driver both ways: pumped here, as a stand-in for an SDK with no thread.
class FakeLidar : public PhLidar {
public:
  FakeLidar(std::shared_ptr<Rig> rig, PhLidarSensors sensors)
      : _rig(std::move(rig)), _sensors(std::move(sensors)) {}
  ~FakeLidar() override { ++_rig->closed; }

  const std::string &source() const override { return _source; }

  bool pump(std::chrono::milliseconds timeout) override {
    std::this_thread::sleep_for(
        std::min(timeout, std::chrono::milliseconds(5)));
    ++_rig->pumps;
    std::lock_guard<std::mutex> lock(_rig->mutex);
    if (_rig->throwOnPump)
      throw std::runtime_error("a bad packet");
    if (_rig->failPump)
      return false;
    if (!_rig->silent) {
      _last = Clock::now();
      ++_rig->packets;
    }
    return true;
  }

  Clock::time_point lastData() const override { return _last; }

  std::string serialNumber() const override {
    std::lock_guard<std::mutex> lock(_rig->mutex);
    return _rig->serial;
  }

  bool finished() const override {
    std::lock_guard<std::mutex> lock(_rig->mutex);
    return _rig->finished;
  }

private:
  std::shared_ptr<Rig> _rig;
  PhLidarSensors _sensors;
  std::string _source = "fake:6699";
  Clock::time_point _last{};
};

class FakeLidarResource : public PhLidarResource {
public:
  explicit FakeLidarResource(std::shared_ptr<Rig> rig) : rig(std::move(rig)) {}
  ~FakeLidarResource() override { stopDriver(); }

  std::shared_ptr<Rig> rig;
  std::atomic<bool> restarts{false};
  PhLidarSensors lastSensors;

  void wantImu(bool on) { declareImu(on); }
  void changeOwnSetting() { restartDriver(); }

protected:
  std::unique_ptr<PhLidar> openLidar(const PhLidarConfig &config,
                                     const PhLidarSensors &sensors,
                                     std::string &why) override {
    std::lock_guard<std::mutex> lock(rig->mutex);
    if (rig->throwOnOpen)
      throw std::runtime_error("the SDK threw");
    if (!rig->refuse.empty()) {
      why = rig->refuse;
      return nullptr;
    }
    rig->lastConfig = config;
    lastSensors = sensors;
    ++rig->opened;
    return std::make_unique<FakeLidar>(rig, sensors);
  }

  bool distanceRestarts() const override { return restarts; }
  float maxCaptureRate() const override { return 10.0f; }
};

void set(const std::shared_ptr<Rig> &rig,
         const std::function<void(Rig &)> &fn) {
  std::lock_guard<std::mutex> lock(rig->mutex);
  fn(*rig);
}

} // namespace

TEST(PhLidarResource, IsNoDeviceOfItsOwn) {
  PhTypeInfo *base = PhTypeRegistry::getTypeByName("LidarResource");
  ASSERT_NE(base, nullptr);
  EXPECT_EQ(base->getConstructorCount(), 0u);
}

TEST(PhLidarResource, DeclaresPointsAndAnImuWhenAskedInTheScannersFrame) {
  FakeLidarResource lidar(std::make_shared<Rig>());
  auto points = lidar.find<PhPointCloudSensor>("Points");
  ASSERT_TRUE(points);
  EXPECT_FALSE(lidar.find<PhImuSensor>());
  EXPECT_TRUE(points->toDevice().isApprox(phSensorScannerToOptical()));

  lidar.wantImu(true);
  auto imu = lidar.find<PhImuSensor>("IMU");
  ASSERT_TRUE(imu);
  EXPECT_TRUE(imu->toDevice().isApprox(phSensorScannerToOptical()));
  // A consumer holding one keeps receiving from it.
  EXPECT_EQ(lidar.find<PhPointCloudSensor>("Points"), points);

  lidar.wantImu(false);
  EXPECT_FALSE(lidar.find<PhImuSensor>());
}

TEST(PhLidarResource, StreamsWhileHeardAndClosesAfter) {
  auto rig = std::make_shared<Rig>();
  FakeLidarResource lidar(rig);
  EXPECT_EQ(lidar.getStatus(), PhDiagnostic::notInUse());
  lidar.enable();
  ASSERT_TRUE(waitFor([&] { return lidar.isStreaming(); }));
  EXPECT_NE(lidar.getStatus().message.find("fake:6699"), std::string::npos);
  lidar.disable();
  EXPECT_FALSE(lidar.isStreaming());
  EXPECT_EQ(rig->closed, 1);
  EXPECT_EQ(lidar.getStatus(), PhDiagnostic::notInUse());
}

// Unplugged on the network: the sockets stay open and it streams again by
// itself.
TEST(PhLidarResource, SilenceIsNotAFailure) {
  auto rig = std::make_shared<Rig>();
  FakeLidarResource lidar(rig);
  lidar.enable();
  ASSERT_TRUE(waitFor([&] { return lidar.isStreaming(); }));
  set(rig, [](Rig &r) { r.silent = true; });
  ASSERT_TRUE(waitFor([&] { return !lidar.isStreaming(); }));
  EXPECT_EQ(rig->opened, 1);
  EXPECT_EQ(rig->closed, 0);
  EXPECT_TRUE(waitFor([&] {
    return lidar.getStatus().message.find("gone quiet") != std::string::npos;
  }));
  EXPECT_EQ(lidar.getStatus().severity, PhSeverity::Warning);
  set(rig, [](Rig &r) { r.silent = false; });
  ASSERT_TRUE(waitFor([&] { return lidar.isStreaming(); }));
  EXPECT_EQ(rig->opened, 1);
  lidar.disable();
}

TEST(PhLidarResource, TheSerialNumberComesWhenTheScannerSaysIt) {
  auto rig = std::make_shared<Rig>();
  FakeLidarResource lidar(rig);
  lidar.enable();
  ASSERT_TRUE(waitFor([&] { return lidar.isStreaming(); }));
  EXPECT_EQ(lidar.getSerialNumber(), "");
  set(rig, [](Rig &r) { r.serial = "ABC123"; });
  EXPECT_TRUE(waitFor([&] { return lidar.getSerialNumber() == "ABC123"; }));
  lidar.disable();
  // What it was, for the panel.
  EXPECT_EQ(lidar.getSerialNumber(), "ABC123");
}

TEST(PhLidarResource, AnEditRestartsWithTheNewSettings) {
  auto rig = std::make_shared<Rig>();
  FakeLidarResource lidar(rig);
  lidar.enable();
  ASSERT_TRUE(waitFor([&] { return rig->opened == 1; }));

  lidar.setInput(PhLidarInput::Capture);
  lidar.setCapturePath("take.pcap");
  ASSERT_TRUE(waitFor([&] {
    std::lock_guard<std::mutex> lock(rig->mutex);
    return rig->lastConfig.capturePath == "take.pcap";
  }));
  {
    std::lock_guard<std::mutex> lock(rig->mutex);
    EXPECT_EQ(rig->lastConfig.input, PhLidarInput::Capture);
  }
  const int opened = rig->opened;

  // The same value is no edit.
  lidar.setCapturePath("take.pcap");
  std::this_thread::sleep_for(std::chrono::milliseconds(150));
  EXPECT_EQ(rig->opened, opened);

  // What the derived type adds, through the same door.
  lidar.changeOwnSetting();
  ASSERT_TRUE(waitFor([&] { return rig->opened == opened + 1; }));
  lidar.disable();
}

TEST(PhLidarResource, DistancesRestartOnlyAnSdkThatTakesThemAtStart) {
  auto rig = std::make_shared<Rig>();
  FakeLidarResource lidar(rig);
  lidar.enable();
  ASSERT_TRUE(waitFor([&] { return rig->opened == 1; }));

  lidar.setMinDistance(0.5f);
  lidar.setMaxDistance(40.0f);
  std::this_thread::sleep_for(std::chrono::milliseconds(150));
  EXPECT_EQ(rig->opened, 1); // read as it goes
  EXPECT_FLOAT_EQ(lidar.getMinDistance(), 0.5f);
  EXPECT_FLOAT_EQ(lidar.getMaxDistance(), 40.0f);

  lidar.restarts = true;
  lidar.setMinDistance(1.0f);
  ASSERT_TRUE(waitFor([&] { return rig->opened == 2; }));

  lidar.setMinDistance(-3.0f);
  EXPECT_FLOAT_EQ(lidar.getMinDistance(), 0.0f);
  lidar.disable();
}

TEST(PhLidarResource, CaptureRateStaysInsideTheSdksBound) {
  FakeLidarResource lidar(std::make_shared<Rig>());
  lidar.setCaptureRate(50.0f);
  EXPECT_FLOAT_EQ(lidar.getCaptureRate(), 10.0f);
  lidar.setCaptureRate(0.0f);
  EXPECT_FLOAT_EQ(lidar.getCaptureRate(), 0.01f);
}

TEST(PhLidarResource, KeepsTryingAndSaysWhy) {
  auto rig = std::make_shared<Rig>();
  rig->refuse = "no capture file chosen";
  FakeLidarResource lidar(rig);
  lidar.enable();
  ASSERT_TRUE(waitFor(
      [&] { return lidar.getStatus().message == "no capture file chosen"; }));
  EXPECT_EQ(lidar.getStatus().severity, PhSeverity::Error);
  EXPECT_FALSE(lidar.isStreaming());
  set(rig, [](Rig &r) { r.refuse.clear(); });
  ASSERT_TRUE(waitFor([&] { return lidar.isStreaming(); }));
  lidar.disable();
}

TEST(PhLidarResource, AnEditIsTriedAtOnceEvenWhileWaitingOutAFailure) {
  auto rig = std::make_shared<Rig>();
  rig->refuse = "no such file";
  FakeLidarResource lidar(rig);
  lidar.enable();
  ASSERT_TRUE(
      waitFor([&] { return lidar.getStatus().message == "no such file"; }));
  set(rig, [](Rig &r) { r.refuse.clear(); });
  const auto start = Clock::now();
  lidar.setCapturePath("there.pcap");
  ASSERT_TRUE(waitFor([&] { return rig->opened == 1; }));
  EXPECT_LT(Clock::now() - start, std::chrono::milliseconds(800));
  lidar.disable();
}

TEST(PhLidarResource, ASourceThatFailsIsStartedAgain) {
  auto rig = std::make_shared<Rig>();
  FakeLidarResource lidar(rig);
  lidar.enable();
  ASSERT_TRUE(waitFor([&] { return lidar.isStreaming(); }));
  set(rig, [](Rig &r) { r.failPump = true; });
  ASSERT_TRUE(waitFor([&] { return rig->closed == 1; }));
  EXPECT_FALSE(lidar.isStreaming());
  set(rig, [](Rig &r) { r.failPump = false; });
  ASSERT_TRUE(waitFor([&] { return rig->opened >= 2 && lidar.isStreaming(); }));
  lidar.disable();
}

TEST(PhLidarResource, AnSdkThatThrowsDoesNotTakeTheThreadDown) {
  auto rig = std::make_shared<Rig>();
  rig->throwOnOpen = true;
  FakeLidarResource lidar(rig);
  lidar.enable();
  ASSERT_TRUE(
      waitFor([&] { return lidar.getStatus().message == "the SDK threw"; }));
  set(rig, [](Rig &r) {
    r.throwOnOpen = false;
    r.throwOnPump = true;
  });
  ASSERT_TRUE(waitFor([&] { return rig->closed >= 1; }));
  set(rig, [](Rig &r) { r.throwOnPump = false; });
  ASSERT_TRUE(waitFor([&] { return lidar.isStreaming(); }));
  lidar.disable();
}

TEST(PhLidarResource, ACaptureAtItsEndIsSaidAndNotComplainedAbout) {
  auto rig = std::make_shared<Rig>();
  FakeLidarResource lidar(rig);
  lidar.enable();
  ASSERT_TRUE(waitFor([&] { return lidar.isStreaming(); }));
  set(rig, [](Rig &r) {
    r.silent = true;
    r.finished = true;
  });
  ASSERT_TRUE(waitFor([&] { return !lidar.isStreaming(); }));
  EXPECT_TRUE(waitFor([&] {
    return lidar.getStatus().message.find("played to the end") !=
           std::string::npos;
  }));
  EXPECT_EQ(rig->opened, 1); // and it stays
  lidar.disable();
}

TEST(PhLidarResource, StoppingTheWorkersStopsWhatItPicks) {
  auto rig = std::make_shared<Rig>();
  FakeLidarResource lidar(rig);
  lidar.enable();
  ASSERT_TRUE(waitFor([&] { return lidar.isStreaming(); }));
  PhSensorSourceResource::stopWorkersOf(
      [](const PhTypeInfo *) { return false; });
  EXPECT_TRUE(lidar.isStreaming());
  PhSensorSourceResource::stopWorkersOf(
      [](const PhTypeInfo *) { return true; });
  EXPECT_FALSE(lidar.isStreaming());
  EXPECT_EQ(rig->closed, 1);
}
