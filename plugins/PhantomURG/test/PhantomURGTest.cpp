#include <device/range/PhRange.hpp>
#include <network/PhEndpoint.hpp>
#include <network/PhTcpListener.hpp>
#include <network/PhTcpSocket.hpp>
#include <serialization/PhReflectionArchive.hpp>
#include "PhUrgResource.hpp"

#include <atomic>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <functional>
#include <mutex>
#include <numbers>
#include <string>
#include <thread>
#include <vector>

#include <gtest/gtest.h>

#if defined(__linux__)
#include <fcntl.h>
#include <poll.h>
#include <termios.h>
#include <unistd.h>
#define PH_URG_TEST_HAS_PTY 1
#endif

// A scanner is SCIP 2.0 at the far end of a socket or a serial line, so this
// plays one, written from the protocol: the real urg_library opens it, reads
// its parameters, starts it, and takes its scans, over TCP and over a pty.
namespace {

constexpr float kPi = std::numbers::pi_v<float>;
// As a UST-10LX reports itself: 270 degrees in quarter-degree steps.
constexpr int kAres = 1440;
constexpr int kAmin = 0;
constexpr int kAmax = 1080;
constexpr int kAfrt = 540;
constexpr int kDmin = 20;
constexpr int kDmax = 30000;

char checksum(const std::string &text) {
  int sum = 0;
  for (const char c : text)
    sum += static_cast<unsigned char>(c);
  return static_cast<char>((sum & 0x3f) + 0x30);
}

std::string line(const std::string &text) {
  return text + checksum(text) + "\n";
}

std::string encoded(int value, int digits) {
  std::string out(static_cast<size_t>(digits), '0');
  for (int i = digits - 1; i >= 0; --i) {
    out[static_cast<size_t>(i)] = static_cast<char>((value & 0x3f) + 0x30);
    value >>= 6;
  }
  return out;
}

// What a scanner says, whatever carries it.
class Scip {
public:
  // Millimetres for a step (0 at AMIN), which may be an error code.
  std::function<int(int)> distanceAt = [](int) { return 1000; };
  std::atomic<int> stops{0};
  std::atomic<int> scansSent{0};
  std::atomic<bool> scanning{false};
  std::string asked;

  // Bytes in; what comes back goes out.
  void take(const std::string &bytes,
            const std::function<void(std::string)> &out) {
    _pending += bytes;
    size_t end;
    while ((end = _pending.find_first_of("\n\r")) != std::string::npos) {
      const std::string command = _pending.substr(0, end);
      _pending.erase(0, end + 1);
      if (!command.empty())
        answer(command, out);
    }
  }

  // One scan, when scanning.
  void scan(const std::function<void(std::string)> &out) {
    if (!scanning)
      return;
    std::string response = _echo + "\n" + line("99");
    response += line(encoded(_time++ & 0xffffff, 4));
    std::string data;
    const bool strength = _echo[1] == 'E';
    for (int step = _first; step <= _last; ++step) {
      data += encoded(std::min(distanceAt(step), (1 << 18) - 1), 3);
      if (strength)
        data += encoded(1000 + step, 3);
    }
    for (size_t at = 0; at < data.size(); at += 64)
      response += line(data.substr(at, 64));
    out(response + "\n");
    ++scansSent;
  }

private:
  void answer(const std::string &command,
              const std::function<void(std::string)> &out) {
    asked = command;
    if (command == "QT") {
      if (scanning)
        ++stops;
      scanning = false;
      out("QT\n00P\n\n");
    } else if (command == "BM") {
      out("BM\n00P\n\n");
    } else if (command == "PP") {
      std::string text = "PP\n00P\n";
      const auto parameter = [&](const std::string &name,
                                 const std::string &v) {
        const std::string body = name + ":" + v + ";";
        text += body + checksum(body.substr(0, body.size() - 1)) + "\n";
      };
      parameter("MODL", "UST-10LX");
      parameter("DMIN", std::to_string(kDmin));
      parameter("DMAX", std::to_string(kDmax));
      parameter("ARES", std::to_string(kAres));
      parameter("AMIN", std::to_string(kAmin));
      parameter("AMAX", std::to_string(kAmax));
      parameter("AFRT", std::to_string(kAfrt));
      parameter("SCAN", "2400");
      out(text + "\n");
    } else if (command == "VV") {
      std::string text = "VV\n00P\n";
      const auto parameter = [&](const std::string &name,
                                 const std::string &v) {
        const std::string body = name + ":" + v + ";";
        text += body + checksum(body.substr(0, body.size() - 1)) + "\n";
      };
      parameter("VEND", "Hokuyo Automatic Co., Ltd.");
      parameter("PROD", "UST-10LX");
      parameter("FIRM", "1.0.0");
      parameter("PROT", "SCIP 2.0");
      parameter("SERI", "H1234567");
      out(text + "\n");
    } else if (command.size() == 15 && command[0] == 'M' &&
               (command[1] == 'D' || command[1] == 'E')) {
      _first = std::stoi(command.substr(2, 4));
      _last = std::stoi(command.substr(6, 4));
      _echo = command;
      out(command + "\n00P\n\n");
      scanning = true;
    } else {
      out(command + "\n0E?\n\n");
    }
  }

  std::string _pending;
  std::string _echo;
  int _first = kAmin;
  int _last = kAmax;
  int _time = 0;
};

// Over TCP, as a UST or a UTM-30LX-EW is.
class TcpUrg {
public:
  TcpUrg() { start(0); }
  ~TcpUrg() { stop(); }

  void start(int port) {
    _listener = std::make_unique<PhTcpListener>();
    _listener->setReuseAddress(true);
    EXPECT_TRUE(_listener->listen(
        PhEndpoint(PhIpAddress::loopback(), static_cast<uint16_t>(port))));
    _listener->setBlocking(false);
    port_ = _listener->localEndpoint().port();
    _thread = std::jthread([this](std::stop_token stop) { run(stop); });
  }

  void stop() {
    if (_thread.joinable()) {
      _thread.request_stop();
      _thread.join();
    }
    _listener.reset();
  }

  int port() const { return port_; }
  Scip scip;

private:
  void run(const std::stop_token &stop) {
    std::unique_ptr<PhTcpSocket> client;
    while (!stop.stop_requested()) {
      if (!client) {
        client = _listener->accept();
        if (client)
          client->setBlocking(false);
        else
          std::this_thread::sleep_for(std::chrono::milliseconds(2));
        continue;
      }
      char buffer[256];
      const auto got = client->receive(buffer, sizeof(buffer));
      const auto send = [&](std::string text) {
        size_t at = 0;
        while (at < text.size() && !stop.stop_requested()) {
          const auto put = client->send(text.data() + at, text.size() - at);
          if (put > 0)
            at += static_cast<size_t>(put);
          else
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
      };
      if (got > 0)
        scip.take(std::string(buffer, static_cast<size_t>(got)), send);
      else if (got == 0) {
        client.reset();
        scip.scanning = false;
        continue;
      }
      if (std::chrono::steady_clock::now() >= _next) {
        scip.scan(send);
        _next =
            std::chrono::steady_clock::now() + std::chrono::milliseconds(25);
      }
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
  }

  std::unique_ptr<PhTcpListener> _listener;
  std::jthread _thread;
  std::chrono::steady_clock::time_point _next;
  int port_ = 0;
};

bool waitFor(const std::function<bool()> &condition, double seconds = 8.0) {
  const auto start = std::chrono::steady_clock::now();
  while (std::chrono::duration<double>(std::chrono::steady_clock::now() - start)
             .count() < seconds) {
    if (condition())
      return true;
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  }
  return condition();
}

std::shared_ptr<PhLaserScanSensor> scanOf(PhUrgResource &urg) {
  return urg.find<PhLaserScanSensor>("Scan");
}

void useNetwork(PhUrgResource &urg, const TcpUrg &device) {
  urg.setConnection(PhUrgConnection::Ethernet);
  urg.setAddress("127.0.0.1");
  urg.setNetworkPort(device.port());
}

} // namespace

TEST(PhantomURG, AScanArrivesWithItsAnglesAndDistances) {
  TcpUrg device;
  device.scip.distanceAt = [](int step) { return 500 + step; };
  PhUrgResource urg;
  useNetwork(urg, device);
  urg.enable();
  ASSERT_TRUE(waitFor([&] { return scanOf(urg)->frameCount() >= 3; }))
      << urg.getStatus().message;
  EXPECT_TRUE(urg.isStreaming());
  EXPECT_EQ(urg.getProduct(), "UST-10LX");
  EXPECT_EQ(urg.getSerialNumber(), "H1234567");

  const auto frame = scanOf(urg)->latest();
  ASSERT_EQ(frame->ranges.size(), 1081u);
  // Straight ahead is AFRT, and a step is a 1440th of a turn, positive to the
  // left, which is the way round PhLaserScanFrame has it.
  EXPECT_NEAR(frame->angleMin, -kAfrt * 2.0f * kPi / kAres, 1e-4f);
  EXPECT_NEAR(frame->angleIncrement, 2.0f * kPi / kAres, 1e-5f);
  EXPECT_FLOAT_EQ(frame->minRange, 0.02f);
  EXPECT_FLOAT_EQ(frame->maxRange, 30.0f);
  for (const int step : {0, 1, 63, 64, 540, 1080})
    EXPECT_NEAR(frame->ranges[step], (500 + step) / 1000.0f, 1e-4f) << step;
  EXPECT_TRUE(frame->intensities.empty());
  EXPECT_GT(frame->stamp.hostTimeNs, 0);
  urg.disable();
}

TEST(PhantomURG, ItGoesOnScanningAtTheScannersRate) {
  // A command sent while it is scanning breaks what comes back, after which a
  // scan a second still arrives, each from a new connection.
  TcpUrg device;
  PhUrgResource urg;
  useNetwork(urg, device);
  urg.enable();
  ASSERT_TRUE(waitFor([&] { return scanOf(urg)->frameCount() >= 1; }))
      << urg.getStatus().message;
  const uint64_t from = scanOf(urg)->frameCount();
  bool stayed = true;
  for (int i = 0; i < 100; ++i) {
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
    stayed = stayed && urg.isStreaming();
  }
  EXPECT_TRUE(stayed) << urg.getStatus().message;
  // 25 ms a scan, over a second, allowing for the fake's own timing.
  EXPECT_GT(scanOf(urg)->frameCount() - from, 25u) << urg.getStatus().message;
  EXPECT_EQ(urg.getStatus().message.find("Lost"), std::string::npos)
      << urg.getStatus().message;
  EXPECT_NE(urg.getStatus().message.find("UST-10LX"), std::string::npos)
      << urg.getStatus().message;
  urg.disable();
}

TEST(PhantomURG, ErrorCodesAreNoReturn) {
  TcpUrg device;
  // Below DMIN the protocol's codes for a return it could not measure.
  device.scip.distanceAt = [](int step) {
    return step == 10 ? 1 : step == 20 ? 19 : step == 30 ? kDmax + 1 : 2000;
  };
  PhUrgResource urg;
  useNetwork(urg, device);
  urg.enable();
  ASSERT_TRUE(waitFor([&] { return scanOf(urg)->frameCount() >= 1; }))
      << urg.getStatus().message;
  const auto frame = scanOf(urg)->latest();
  EXPECT_EQ(frame->ranges[10], 0.0f);
  EXPECT_EQ(frame->ranges[20], 0.0f);
  EXPECT_EQ(frame->ranges[30], 0.0f);
  EXPECT_NEAR(frame->ranges[40], 2.0f, 1e-4f);
  urg.disable();
}

TEST(PhantomURG, StrengthsComeWhenAskedFor) {
  TcpUrg device;
  PhUrgResource urg;
  useNetwork(urg, device);
  urg.setIntensity(true);
  urg.enable();
  ASSERT_TRUE(waitFor([&] { return scanOf(urg)->frameCount() >= 1; }))
      << urg.getStatus().message;
  const auto frame = scanOf(urg)->latest();
  ASSERT_EQ(frame->intensities.size(), frame->ranges.size());
  EXPECT_FLOAT_EQ(frame->intensities[7], 1007.0f);
  EXPECT_NEAR(frame->ranges[7], 1.0f, 1e-4f);
  urg.disable();
}

TEST(PhantomURG, PartOfTheScanCanBeKept) {
  TcpUrg device;
  device.scip.distanceAt = [](int step) { return 500 + step; };
  PhUrgResource urg;
  useNetwork(urg, device);
  urg.setMinAngle(-45.0f);
  urg.setMaxAngle(90.0f);
  urg.enable();
  ASSERT_TRUE(waitFor([&] { return scanOf(urg)->frameCount() >= 1; }))
      << urg.getStatus().message;
  const auto frame = scanOf(urg)->latest();
  ASSERT_EQ(frame->ranges.size(), 541u); // 135 degrees, 4 steps a degree
  EXPECT_NEAR(frame->angleMin, -kPi / 4.0f, 1e-4f);
  // The first of them is the step for -45 degrees.
  EXPECT_NEAR(frame->ranges[0], (500 + kAfrt - 180) / 1000.0f, 1e-4f);
  urg.disable();
}

TEST(PhantomURG, StoppingTellsTheScannerSo) {
  TcpUrg device;
  PhUrgResource urg;
  useNetwork(urg, device);
  urg.enable();
  ASSERT_TRUE(waitFor([&] { return device.scip.scanning.load(); }))
      << urg.getStatus().message;
  urg.disable();
  EXPECT_FALSE(urg.isStreaming());
  // Its laser is off, which a scanner left running would not be.
  EXPECT_TRUE(waitFor([&] { return device.scip.stops.load() >= 1; }));
  EXPECT_FALSE(device.scip.scanning.load());
}

TEST(PhantomURG, NobodyThereIsSaidAndTriedAgain) {
  int port = 0;
  {
    TcpUrg gone;
    port = gone.port();
  }
  PhUrgResource urg;
  urg.setConnection(PhUrgConnection::Ethernet);
  urg.setAddress("127.0.0.1");
  urg.setNetworkPort(port);
  urg.enable();
  ASSERT_TRUE(waitFor([&] {
    return urg.getStatus().message.find("Could not open") != std::string::npos;
  })) << urg.getStatus().message;
  EXPECT_FALSE(urg.isStreaming());

  // It is plugged in.
  TcpUrg device;
  device.stop();
  device.start(port);
  EXPECT_TRUE(waitFor([&] { return scanOf(urg)->frameCount() >= 1; }))
      << urg.getStatus().message;
  urg.disable();
}

TEST(PhantomURG, AScannerThatGoesAwayIsPickedUpAgain) {
  auto device = std::make_unique<TcpUrg>();
  const int port = device->port();
  PhUrgResource urg;
  useNetwork(urg, *device);
  urg.enable();
  ASSERT_TRUE(waitFor([&] { return scanOf(urg)->frameCount() >= 1; }))
      << urg.getStatus().message;

  device.reset();
  EXPECT_TRUE(waitFor([&] { return !urg.isStreaming(); }))
      << urg.getStatus().message;
  EXPECT_FALSE(urg.getStatus().message.empty());

  device = std::make_unique<TcpUrg>();
  device->stop();
  device->start(port);
  const uint64_t before = scanOf(urg)->frameCount();
  EXPECT_TRUE(waitFor([&] { return scanOf(urg)->frameCount() > before + 2; }))
      << urg.getStatus().message;
  EXPECT_TRUE(urg.isStreaming());
  urg.disable();
}

TEST(PhantomURG, ChangingASettingTakesEffect) {
  TcpUrg device;
  PhUrgResource urg;
  useNetwork(urg, device);
  urg.enable();
  ASSERT_TRUE(waitFor([&] { return scanOf(urg)->frameCount() >= 1; }));
  EXPECT_TRUE(scanOf(urg)->latest()->intensities.empty());
  urg.setIntensity(true);
  EXPECT_TRUE(waitFor([&] {
    const auto frame = scanOf(urg)->latest();
    return frame && !frame->intensities.empty();
  })) << urg.getStatus().message;
  urg.disable();
}

TEST(PhantomURG, WithNoPortChosenOnlyAHokuyoIsOpened) {
  std::error_code error;
  for (const auto &entry :
       std::filesystem::directory_iterator("/dev/serial/by-id", error))
    if (entry.path().filename().string().find("Hokuyo") != std::string::npos)
      GTEST_SKIP() << "A real one is plugged in.";
  PhUrgResource urg;
  urg.setConnection(PhUrgConnection::Serial);
  urg.enable();
  EXPECT_TRUE(waitFor([&] {
    return urg.getStatus().message.find("says it is a Hokuyo") !=
           std::string::npos;
  })) << urg.getStatus().message;
  urg.disable();
}

TEST(PhantomURG, ItsSettingsSurviveAnAsset) {
  PhUrgResource urg;
  urg.setConnection(PhUrgConnection::Ethernet);
  urg.setSerialPort("/dev/ttyACM3");
  urg.setBaudRate(57600);
  urg.setAddress("10.0.0.7");
  urg.setNetworkPort(10941);
  urg.setIntensity(true);
  urg.setMinAngle(-30.0f);
  urg.setMaxAngle(60.0f);

  PhUrgResource loaded;
  ASSERT_TRUE(PhReflectionArchive::load(
      &loaded, loaded.getTypeInfo(),
      PhReflectionArchive::save(&urg, urg.getTypeInfo())));
  EXPECT_EQ(loaded.getConnection(), PhUrgConnection::Ethernet);
  EXPECT_EQ(loaded.getSerialPort(), "/dev/ttyACM3");
  EXPECT_EQ(loaded.getBaudRate(), 57600);
  EXPECT_EQ(loaded.getAddress(), "10.0.0.7");
  EXPECT_EQ(loaded.getNetworkPort(), 10941);
  EXPECT_TRUE(loaded.getIntensity());
  EXPECT_FLOAT_EQ(loaded.getMinAngle(), -30.0f);
  EXPECT_FLOAT_EQ(loaded.getMaxAngle(), 60.0f);
}

#if defined(PH_URG_TEST_HAS_PTY)
TEST(PhantomURG, OverASerialLine) {
  // USB scanners are a serial port, which a pty stands in for.
  const int master = posix_openpt(O_RDWR | O_NOCTTY);
  ASSERT_GE(master, 0);
  ASSERT_EQ(grantpt(master), 0);
  ASSERT_EQ(unlockpt(master), 0);
  termios raw{};
  ASSERT_EQ(tcgetattr(master, &raw), 0);
  cfmakeraw(&raw);
  ASSERT_EQ(tcsetattr(master, TCSANOW, &raw), 0);
  const std::string path = ptsname(master);

  Scip scip;
  scip.distanceAt = [](int step) { return 800 + step; };
  std::jthread device([&](std::stop_token stop) {
    auto next = std::chrono::steady_clock::now();
    const auto send = [&](std::string text) {
      size_t at = 0;
      while (at < text.size() && !stop.stop_requested()) {
        const auto put = write(master, text.data() + at, text.size() - at);
        if (put > 0)
          at += static_cast<size_t>(put);
        else
          std::this_thread::sleep_for(std::chrono::milliseconds(1));
      }
    };
    while (!stop.stop_requested()) {
      pollfd fd{master, POLLIN, 0};
      if (poll(&fd, 1, 2) > 0 && (fd.revents & POLLIN)) {
        char buffer[256];
        const auto got = read(master, buffer, sizeof(buffer));
        if (got > 0)
          scip.take(std::string(buffer, static_cast<size_t>(got)), send);
      }
      if (std::chrono::steady_clock::now() >= next) {
        scip.scan(send);
        next = std::chrono::steady_clock::now() + std::chrono::milliseconds(25);
      }
    }
  });

  PhUrgResource urg;
  urg.setConnection(PhUrgConnection::Serial);
  urg.setSerialPort(path);
  urg.enable();
  EXPECT_TRUE(waitFor([&] { return scanOf(urg)->frameCount() >= 2; }, 15.0))
      << urg.getStatus().message;
  if (const auto frame = scanOf(urg)->latest()) {
    ASSERT_EQ(frame->ranges.size(), 1081u);
    EXPECT_NEAR(frame->ranges[100], 0.9f, 1e-4f);
  }
  urg.disable();
  EXPECT_TRUE(waitFor([&] { return scip.stops.load() >= 1; }));
  device.request_stop();
  device.join();
  close(master);
}
#endif
