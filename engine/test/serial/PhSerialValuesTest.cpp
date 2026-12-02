#include "PhEngine.hpp"
#include "device/sensor/PhValues.hpp"
#include "resource/device/PhSerialValuesResource.hpp"

#include <chrono>
#include <deque>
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

// What the device printed, handed out a piece at a time.
struct Wire {
  std::mutex mutex;
  std::deque<std::string> pieces;
  void print(std::string text) {
    std::lock_guard<std::mutex> lock(mutex);
    pieces.push_back(std::move(text));
  }
};

class FakeLink final : public PhSerialValuesResource::Link {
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

class FakeCell final : public PhSerialValuesResource {
public:
  std::shared_ptr<Wire> wire = std::make_shared<Wire>();

protected:
  std::unique_ptr<Link> openLink(const std::string &, int) override {
    return std::make_unique<FakeLink>(wire);
  }
};

class PhSerialValues : public ::testing::Test {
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

bool PhSerialValues::_ready = false;

std::shared_ptr<const PhValuesFrame> latest(PhSerialValuesResource &device) {
  const auto sensor = device.find<PhValuesSensor>();
  return sensor ? sensor->latest() : nullptr;
}

} // namespace

TEST_F(PhSerialValues, WaitsForAPort) {
  FakeCell cell;
  cell.enable();
  EXPECT_TRUE(waitFor([&] {
    return cell.getStatus().message.find("Choose the port") !=
           std::string::npos;
  })) << cell.getStatus().message;
  cell.disable();
}

// Lines of numbers become named, scaled values; what is not a line of
// numbers -- the tail of a line sent before opening, a greeting -- is not.
TEST_F(PhSerialValues, ALineOfNumbersIsASample) {
  FakeCell cell;
  cell.setNames("force_n");
  cell.setScales("0.5");
  cell.setZeros("10");
  cell.setPort("/dev/fake");
  cell.wire->print("99\r\n");          // the tail of an earlier line
  cell.wire->print("HX711 ready\r\n"); // a greeting
  cell.wire->print("11");              // half a line ...
  cell.wire->print("0\r\n");           // ... and the rest
  cell.enable();
  ASSERT_TRUE(waitFor([&] { return latest(cell) != nullptr; }))
      << cell.getStatus().message;
  auto frame = latest(cell);
  ASSERT_EQ(frame->names, std::vector<std::string>{"force_n"});
  EXPECT_DOUBLE_EQ(frame->values[0], (110 - 10) * 0.5);
  EXPECT_GT(frame->stamp.hostTimeNs, 0) << "stamped as it arrived";
  EXPECT_EQ(cell.getStatus().severity, PhSeverity::Ok);

  cell.wire->print("1.5, -2 3e2\n");
  ASSERT_TRUE(waitFor([&] { return latest(cell)->values.size() == 3; }));
  frame = latest(cell);
  EXPECT_EQ(frame->names,
            (std::vector<std::string>{"force_n", "value1", "value2"}));
  EXPECT_DOUBLE_EQ(frame->values[0], (1.5 - 10) * 0.5);
  EXPECT_DOUBLE_EQ(frame->values[1], -2.0) << "no scale, no zero";
  EXPECT_DOUBLE_EQ(frame->values[2], 300.0);
  cell.disable();
}

TEST_F(PhSerialValues, TareTakesTheLatestAsZero) {
  FakeCell cell;
  cell.setPort("/dev/fake");
  EXPECT_FALSE(cell.tare()) << "nothing read yet";
  cell.wire->print("\n84213\n");
  cell.enable();
  ASSERT_TRUE(waitFor([&] { return latest(cell) != nullptr; }));
  EXPECT_TRUE(cell.tare());
  EXPECT_EQ(cell.getZeros(), "84213");
  cell.wire->print("84313\n");
  ASSERT_TRUE(waitFor([&] {
    const auto frame = latest(cell);
    return frame && frame->values[0] == 100.0;
  }));
  cell.disable();
}
