#include "PhEngine.hpp"
#include "device/sensor/PhSensors.hpp"
#include "resource/device/PhSerialImuResource.hpp"

#include <chrono>
#include <deque>
#include <format>
#include <functional>
#include <mutex>
#include <thread>

#include <gtest/gtest.h>

namespace {

bool waitFor(const std::function<bool()> &done, double seconds = 5.0) {
  const auto until =
      std::chrono::steady_clock::now() + std::chrono::duration<double>(seconds);
  while (std::chrono::steady_clock::now() < until) {
    if (done())
      return true;
    std::this_thread::sleep_for(std::chrono::milliseconds(3));
  }
  return done();
}

// What the board printed, handed out a piece at a time.
struct Wire {
  std::mutex mutex;
  std::deque<std::string> pieces;
  void print(std::string text) {
    std::lock_guard<std::mutex> lock(mutex);
    pieces.push_back(std::move(text));
  }
};

class FakeLink final : public PhSerialImuResource::Link {
public:
  explicit FakeLink(std::shared_ptr<Wire> wire) : _wire(std::move(wire)) {}
  long readFor(std::string &out, std::chrono::milliseconds timeout) override {
    {
      std::lock_guard<std::mutex> lock(_wire->mutex);
      if (!_wire->pieces.empty()) {
        out = std::move(_wire->pieces.front());
        _wire->pieces.pop_front();
        return static_cast<long>(out.size());
      }
    }
    std::this_thread::sleep_for(
        std::min(timeout, std::chrono::milliseconds(2)));
    out.clear();
    return 0;
  }

private:
  std::shared_ptr<Wire> _wire;
};

class FakeImu final : public PhSerialImuResource {
public:
  std::shared_ptr<Wire> wire = std::make_shared<Wire>();

protected:
  std::unique_ptr<Link> openLink(const std::string &, int) override {
    return std::make_unique<FakeLink>(wire);
  }
};

class PhSerialImu : public ::testing::Test {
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
  }
};

bool PhSerialImu::_ready = false;

std::shared_ptr<const PhImuFrame> latest(PhSerialImuResource &device) {
  const auto sensor = device.find<PhImuSensor>();
  return sensor ? sensor->latest() : nullptr;
}

} // namespace

TEST_F(PhSerialImu, WaitsForAPort) {
  FakeImu imu;
  imu.enable();
  EXPECT_TRUE(waitFor([&] {
    return imu.getStatus().message.find("Choose the port") != std::string::npos;
  })) << imu.getStatus().message;
  imu.disable();
}

// Six numbers are gyro and accel; seven have the board's microseconds first.
// What is neither -- the tail of a line sent before opening, a greeting, the
// wrong count -- is not a sample.
TEST_F(PhSerialImu, ALineIsASample) {
  FakeImu imu;
  imu.setPort("/dev/fake");
  imu.wire->print("0.1 0.2\r\n");              // the tail of an earlier line
  imu.wire->print("ICM-42688 ready\r\n");      // a greeting
  imu.wire->print("1 2 3 4 5\r\n");            // five numbers
  imu.wire->print("0.01, -0.02, 0.03, 0.1, "); // half a line ...
  imu.wire->print("0.2, 9.8\r\n");             // ... and the rest
  imu.enable();
  ASSERT_TRUE(waitFor([&] { return latest(imu) != nullptr; }))
      << imu.getStatus().message;
  auto frame = latest(imu);
  EXPECT_TRUE(frame->hasGyro && frame->hasAccel);
  EXPECT_FLOAT_EQ(frame->gyro.x(), 0.01f);
  EXPECT_FLOAT_EQ(frame->gyro.y(), -0.02f);
  EXPECT_FLOAT_EQ(frame->accel.z(), 9.8f);
  EXPECT_EQ(frame->stamp.deviceTimeNs, 0) << "no board time on the line";
  EXPECT_EQ(frame->stamp.sequence, 1u);
  EXPECT_GT(frame->stamp.hostTimeNs, 0);
  EXPECT_EQ(imu.getStatus().severity, PhSeverity::Ok);

  imu.wire->print("4294967000 0 0 0 0 0 9.8\n");
  imu.wire->print("704 0 0 0 0 0 9.8\n"); // the board's counter wrapped
  ASSERT_TRUE(waitFor([&] { return latest(imu)->stamp.sequence == 3u; }));
  EXPECT_EQ(latest(imu)->stamp.deviceTimeNs,
            static_cast<int64_t>(((1ull << 32) + 704) * 1000ull));
  imu.disable();
}

// The samples come out in the body's axes; a mirror is refused.
TEST_F(PhSerialImu, AxesTurnTheSamplesIntoTheBody) {
  FakeImu imu;
  imu.setAxes("-y x z"); // the body's x is the IMU's -y, its y the IMU's x
  EXPECT_EQ(imu.getAxes(), "-y x z");
  imu.setAxes("y x z"); // a mirror: kept as it was
  EXPECT_EQ(imu.getAxes(), "-y x z");
  imu.setAxes("x x z");
  EXPECT_EQ(imu.getAxes(), "-y x z");
  imu.setPort("/dev/fake");
  imu.wire->print("\n1 2 3 4 5 6\n");
  imu.enable();
  ASSERT_TRUE(waitFor([&] { return latest(imu) != nullptr; }));
  const auto frame = latest(imu);
  EXPECT_FLOAT_EQ(frame->gyro.x(), -2.0f);
  EXPECT_FLOAT_EQ(frame->gyro.y(), 1.0f);
  EXPECT_FLOAT_EQ(frame->gyro.z(), 3.0f);
  EXPECT_FLOAT_EQ(frame->accel.x(), -5.0f);
  EXPECT_FLOAT_EQ(frame->accel.y(), 4.0f);
  EXPECT_FLOAT_EQ(frame->accel.z(), 6.0f);
  imu.disable();
}

// Held still, the mean gyro becomes the bias and later samples read zero.
TEST_F(PhSerialImu, CaptureGyroBiasTakesTheMeanAtRest) {
  FakeImu imu;
  imu.setPort("/dev/fake");
  EXPECT_FALSE(imu.captureGyroBias()) << "nothing read yet";
  imu.wire->print("\n");
  imu.enable();
  const auto start = std::chrono::steady_clock::now();
  int lines = 0;
  while (std::chrono::steady_clock::now() - start <
         std::chrono::milliseconds(700)) {
    imu.wire->print(
        std::format("0.0{} -0.02 0.005 0 0 9.8\n", lines % 2 ? 3 : 1));
    ++lines;
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  }
  ASSERT_TRUE(waitFor([&] {
    const auto frame = latest(imu);
    return frame && frame->stamp.sequence == static_cast<uint64_t>(lines);
  }));
  ASSERT_TRUE(imu.captureGyroBias());
  imu.wire->print("0.02 -0.02 0.005 0 0 9.8\n");
  ASSERT_TRUE(waitFor([&] {
    return latest(imu)->stamp.sequence == static_cast<uint64_t>(lines + 1);
  }));
  const auto frame = latest(imu);
  EXPECT_NEAR(frame->gyro.x(), 0.0f, 1e-3f);
  EXPECT_NEAR(frame->gyro.y(), 0.0f, 1e-6f);
  EXPECT_NEAR(frame->gyro.z(), 0.0f, 1e-6f);
  imu.disable();
}
