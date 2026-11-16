#include <device/range/PhRange.hpp>
#include <network/PhEndpoint.hpp>
#include <network/PhTcpListener.hpp>
#include <network/PhTcpSocket.hpp>
#include <serialization/PhReflectionArchive.hpp>
#include "PhRPLidarResource.hpp"

#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <functional>
#include <mutex>
#include <numbers>
#include <string>
#include <thread>
#include <vector>

#include <gtest/gtest.h>

// An RPLIDAR is its binary protocol at the far end of a serial line or a
// socket, so this plays one over TCP, written from the protocol: the real SDK
// connects to it, asks what it is and how it is, reads its scan modes, starts
// it and takes its turns.
namespace {

constexpr float kPi = std::numbers::pi_v<float>;
using Bytes = std::vector<uint8_t>;

void put16(Bytes &out, uint32_t value) {
  out.push_back(static_cast<uint8_t>(value));
  out.push_back(static_cast<uint8_t>(value >> 8));
}

void put32(Bytes &out, uint32_t value) {
  put16(out, value & 0xffff);
  put16(out, value >> 16);
}

// What a scanner says, whatever carries it. An A1M8 on firmware 1.29: new
// enough to have scan modes, old enough to have no motor control of its own.
class Protocol {
public:
  struct Mode {
    std::string name;
    float microseconds;
    float metres;
  };
  std::vector<Mode> modes = {{"Standard", 476.0f, 12.0f},
                             {"Boost", 125.0f, 12.0f}};
  int typical = 0;
  // Millimetres at a clockwise angle, 0 for no return.
  std::function<int(double)> distanceAt = [](double) { return 1000; };
  std::atomic<int> perTurn{360};
  std::atomic<int> healthStatus{0};
  std::atomic<int> stops{0};
  std::atomic<int> resets{0};
  std::atomic<int> turnsSent{0};
  std::atomic<bool> scanning{false};

  // Bytes in; what comes back goes out.
  void take(const Bytes &bytes, const std::function<void(Bytes)> &out) {
    _pending.insert(_pending.end(), bytes.begin(), bytes.end());
    for (;;) {
      while (!_pending.empty() && _pending.front() != 0xA5)
        _pending.erase(_pending.begin());
      if (_pending.size() < 2)
        return;
      const uint8_t command = _pending[1];
      Bytes payload;
      size_t length = 2;
      if (command & 0x80) {
        if (_pending.size() < 3)
          return;
        const size_t size = _pending[2];
        if (_pending.size() < 4 + size)
          return;
        payload.assign(_pending.begin() + 3, _pending.begin() + 3 + size);
        length = 4 + size;
      }
      _pending.erase(_pending.begin(), _pending.begin() + length);
      answer(command, payload, out);
    }
  }

  // One turn, when scanning.
  void turn(const std::function<void(Bytes)> &out) {
    if (!scanning)
      return;
    Bytes data;
    const int count = perTurn;
    for (int i = 0; i < count; ++i) {
      const double degrees = 360.0 * i / count;
      const uint8_t quality = 47;
      data.push_back(static_cast<uint8_t>((i == 0 ? 0x1 : 0x2) | quality << 2));
      put16(data, static_cast<uint32_t>(std::lround(degrees * 64.0)) << 1 | 1);
      put16(data, static_cast<uint32_t>(distanceAt(degrees)) * 4);
    }
    out(std::move(data));
    ++turnsSent;
  }

private:
  static Bytes header(uint8_t type, size_t size, bool loop) {
    Bytes out = {0xA5, 0x5A};
    put32(out, static_cast<uint32_t>(size) | (loop ? 1u << 30 : 0u));
    out.push_back(type);
    return out;
  }

  static Bytes response(uint8_t type, const Bytes &payload) {
    Bytes out = header(type, payload.size(), false);
    out.insert(out.end(), payload.begin(), payload.end());
    return out;
  }

  void answer(uint8_t command, const Bytes &payload,
              const std::function<void(Bytes)> &out) {
    switch (command) {
    case 0x25: // stop
      if (scanning)
        ++stops;
      scanning = false;
      break;
    case 0x40: // reset, which brings it out of its self-protection
      ++resets;
      scanning = false;
      healthStatus = 0;
      break;
    case 0x50: { // device info
      Bytes info = {0x18};
      put16(info, 0x011D);
      info.push_back(7);
      for (uint8_t i = 0; i < 16; ++i)
        info.push_back(static_cast<uint8_t>(0xA0 + i));
      out(response(0x04, info));
      break;
    }
    case 0x52: { // health
      Bytes health = {static_cast<uint8_t>(healthStatus.load())};
      put16(health, healthStatus ? 0x8001 : 0);
      out(response(0x06, health));
      break;
    }
    case 0x84: { // configuration
      if (payload.size() < 4)
        break;
      const uint32_t type = payload[0] | payload[1] << 8 | payload[2] << 16 |
                            static_cast<uint32_t>(payload[3]) << 24;
      const size_t mode =
          payload.size() >= 6 ? (payload[4] | payload[5] << 8) : 0;
      Bytes reply;
      put32(reply, type);
      if (type == 0x70) { // how many modes
        put16(reply, static_cast<uint32_t>(modes.size()));
      } else if (type == 0x7C) { // the typical one
        put16(reply, static_cast<uint32_t>(typical));
      } else if (type == 0x01) { // desired speed: rpm, pwm
        put16(reply, 360);
        put16(reply, 600);
      } else if (mode < modes.size() && type == 0x71) {
        put32(reply, static_cast<uint32_t>(modes[mode].microseconds * 256));
      } else if (mode < modes.size() && type == 0x74) {
        put32(reply, static_cast<uint32_t>(modes[mode].metres * 256));
      } else if (mode < modes.size() && type == 0x75) {
        reply.push_back(0x81); // every mode answers in plain nodes here
      } else if (mode < modes.size() && type == 0x7F) {
        reply.insert(reply.end(), modes[mode].name.begin(),
                     modes[mode].name.end());
        reply.push_back(0);
      }
      // Anything else (its alias among them) it has nothing to say about.
      out(response(0x20, reply));
      break;
    }
    case 0x20: // scan
    case 0x21: // force scan
      // A header with no body: 5-byte nodes follow it, over and over.
      out(header(0x81, 5, true));
      scanning = true;
      break;
    default:
      break;
    }
  }

  Bytes _pending;
};

// Over TCP, as a serial-to-Ethernet bridge has one.
class FakeLidar {
public:
  FakeLidar() { start(0); }
  ~FakeLidar() { stop(); }

  void start(int port) {
    _listener = std::make_unique<PhTcpListener>();
    _listener->setReuseAddress(true);
    EXPECT_TRUE(_listener->listen(
        PhEndpoint(PhIpAddress::loopback(), static_cast<uint16_t>(port))));
    _listener->setBlocking(false);
    _port = _listener->localEndpoint().port();
    _thread = std::jthread([this](std::stop_token stop) { run(stop); });
  }

  void stop() {
    if (_thread.joinable()) {
      _thread.request_stop();
      _thread.join();
    }
    _listener.reset();
  }

  int port() const { return _port; }
  Protocol protocol;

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
      const auto send = [&](Bytes bytes) {
        size_t at = 0;
        while (at < bytes.size() && !stop.stop_requested()) {
          const auto put = client->send(bytes.data() + at, bytes.size() - at);
          if (put > 0)
            at += static_cast<size_t>(put);
          else
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
      };
      uint8_t buffer[256];
      const auto got = client->receive(buffer, sizeof(buffer));
      if (got > 0) {
        protocol.take(Bytes(buffer, buffer + got), send);
      } else if (got == 0) {
        client.reset();
        protocol.scanning = false;
        continue;
      }
      if (std::chrono::steady_clock::now() >= _next) {
        protocol.turn(send);
        _next =
            std::chrono::steady_clock::now() + std::chrono::milliseconds(40);
      }
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
  }

  std::unique_ptr<PhTcpListener> _listener;
  std::jthread _thread;
  std::chrono::steady_clock::time_point _next;
  int _port = 0;
};

bool waitFor(const std::function<bool()> &condition, double seconds = 10.0) {
  const auto start = std::chrono::steady_clock::now();
  while (std::chrono::duration<double>(std::chrono::steady_clock::now() - start)
             .count() < seconds) {
    if (condition())
      return true;
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  }
  return condition();
}

std::shared_ptr<PhLaserScanSensor> scanOf(PhRPLidarResource &lidar) {
  return lidar.find<PhLaserScanSensor>("Scan");
}

void useNetwork(PhRPLidarResource &lidar, const FakeLidar &device) {
  lidar.setConnection(PhRPLidarConnection::Tcp);
  lidar.setAddress("127.0.0.1");
  lidar.setNetworkPort(device.port());
}

bool contains(const std::string &text, const std::string &part) {
  return text.find(part) != std::string::npos;
}

} // namespace

TEST(PhantomRPLidar, ATurnArrivesWithItsAnglesAndDistances) {
  FakeLidar device;
  device.protocol.distanceAt = [](double degrees) {
    return 500 + static_cast<int>(std::lround(degrees));
  };
  PhRPLidarResource lidar;
  useNetwork(lidar, device);
  lidar.enable();
  ASSERT_TRUE(waitFor([&] { return scanOf(lidar)->frameCount() >= 3; }))
      << lidar.getStatus().message;
  EXPECT_TRUE(lidar.isStreaming());
  EXPECT_EQ(lidar.getProduct(), "A1M8");
  EXPECT_EQ(lidar.getSerialNumber(), "A0A1A2A3A4A5A6A7A8A9AAABACADAEAF");
  EXPECT_EQ(lidar.getFirmware(), "1.29 (hardware 7)");

  const auto frame = scanOf(lidar)->latest();
  // A ray a degree, as a turn brings 360 returns.
  ASSERT_EQ(frame->ranges.size(), 360u);
  EXPECT_FLOAT_EQ(frame->angleMin, 0.0f);
  EXPECT_NEAR(frame->angleIncrement, 2.0f * kPi / 360.0f, 1e-6f);
  EXPECT_FLOAT_EQ(frame->maxRange, 12.0f);
  // It counts clockwise; a scan goes round to the left.
  EXPECT_NEAR(frame->ranges[0], 0.500f, 1e-4f);
  EXPECT_NEAR(frame->ranges[90], 0.770f, 1e-4f);  // its 270 degrees
  EXPECT_NEAR(frame->ranges[270], 0.590f, 1e-4f); // its 90 degrees
  EXPECT_NEAR(frame->ranges[1], 0.859f, 1e-4f);   // its 359 degrees
  ASSERT_EQ(frame->intensities.size(), frame->ranges.size());
  EXPECT_FLOAT_EQ(frame->intensities[0], 188.0f); // quality 47 of 63
  EXPECT_GT(frame->stamp.hostTimeNs, 0);
  EXPECT_GT(frame->stamp.deviceTimeNs, 0);
  lidar.disable();
}

TEST(PhantomRPLidar, ItGoesOnAtTheScannersRate) {
  FakeLidar device;
  PhRPLidarResource lidar;
  useNetwork(lidar, device);
  lidar.enable();
  ASSERT_TRUE(waitFor([&] { return scanOf(lidar)->frameCount() >= 2; }))
      << lidar.getStatus().message;
  const uint64_t from = scanOf(lidar)->frameCount();
  bool stayed = true;
  for (int i = 0; i < 100; ++i) {
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
    stayed = stayed && lidar.isStreaming();
  }
  EXPECT_TRUE(stayed) << lidar.getStatus().message;
  // 40 ms a turn, over a second, allowing for the fake's own timing.
  EXPECT_GT(scanOf(lidar)->frameCount() - from, 15u)
      << lidar.getStatus().message;
  EXPECT_GT(lidar.getFrequency(), 15.0f);
  EXPECT_LT(lidar.getFrequency(), 30.0f);
  EXPECT_TRUE(contains(lidar.getStatus().message, "A1M8"))
      << lidar.getStatus().message;
  EXPECT_TRUE(contains(lidar.getStatus().message, "Standard"))
      << lidar.getStatus().message;
  lidar.disable();
}

TEST(PhantomRPLidar, NoReturnIsZero) {
  FakeLidar device;
  device.protocol.distanceAt = [](double degrees) {
    return std::lround(degrees) == 10 ? 0 : 2000;
  };
  PhRPLidarResource lidar;
  useNetwork(lidar, device);
  lidar.enable();
  ASSERT_TRUE(waitFor([&] { return scanOf(lidar)->frameCount() >= 1; }))
      << lidar.getStatus().message;
  const auto frame = scanOf(lidar)->latest();
  EXPECT_EQ(frame->ranges[350], 0.0f);
  EXPECT_NEAR(frame->ranges[349], 2.0f, 1e-4f);
  EXPECT_NEAR(frame->ranges[351], 2.0f, 1e-4f);
  lidar.disable();
}

TEST(PhantomRPLidar, MoreReturnsATurnAreMoreRays) {
  FakeLidar device;
  device.protocol.perTurn = 720;
  device.protocol.distanceAt = [](double degrees) {
    return 1000 + static_cast<int>(std::lround(degrees * 2.0));
  };
  PhRPLidarResource lidar;
  useNetwork(lidar, device);
  lidar.enable();
  ASSERT_TRUE(waitFor([&] { return scanOf(lidar)->frameCount() >= 1; }))
      << lidar.getStatus().message;
  const auto frame = scanOf(lidar)->latest();
  ASSERT_EQ(frame->ranges.size(), 720u);
  EXPECT_NEAR(frame->angleIncrement, 2.0f * kPi / 720.0f, 1e-6f);
  // Its 359.5 degrees is half a degree to the left.
  EXPECT_NEAR(frame->ranges[1], 1.719f, 1e-4f);
  lidar.disable();
}

TEST(PhantomRPLidar, ItsScanModesAreOfferedAndOneCanBeChosen) {
  FakeLidar device;
  device.protocol.typical = 1;
  PhRPLidarResource lidar;
  useNetwork(lidar, device);
  lidar.enable();
  ASSERT_TRUE(waitFor([&] { return scanOf(lidar)->frameCount() >= 1; }))
      << lidar.getStatus().message;
  EXPECT_EQ(lidar.getScanModeList(),
            "\tIts own choice (Boost)\nStandard\nBoost");
  EXPECT_TRUE(waitFor([&] {
    return contains(lidar.getStatus().message, "Boost");
  })) << lidar.getStatus().message;

  // Changed while it runs, which starts it again in that mode.
  lidar.setScanMode("Standard");
  EXPECT_TRUE(waitFor([&] {
    return contains(lidar.getStatus().message, "Standard") &&
           lidar.isStreaming();
  })) << lidar.getStatus().message;

  lidar.setScanMode("Ultra");
  EXPECT_TRUE(waitFor([&] {
    return contains(lidar.getStatus().message, "no mode called Ultra") &&
           lidar.isStreaming();
  })) << lidar.getStatus().message;
  lidar.disable();
}

TEST(PhantomRPLidar, StoppingTellsTheScannerSo) {
  FakeLidar device;
  PhRPLidarResource lidar;
  useNetwork(lidar, device);
  lidar.enable();
  ASSERT_TRUE(waitFor([&] { return scanOf(lidar)->frameCount() >= 1; }))
      << lidar.getStatus().message;
  lidar.disable();
  EXPECT_FALSE(lidar.isStreaming());
  EXPECT_EQ(lidar.getStatus(), PhDiagnostic::notInUse());
  // Its laser is off, which a scanner left running would not be.
  EXPECT_TRUE(waitFor([&] { return device.protocol.stops.load() >= 1; }));
  EXPECT_FALSE(device.protocol.scanning.load());
}

TEST(PhantomRPLidar, AnErrorIsResetAndTriedAgain) {
  FakeLidar device;
  device.protocol.healthStatus = 2;
  PhRPLidarResource lidar;
  useNetwork(lidar, device);
  lidar.enable();
  EXPECT_TRUE(waitFor([&] { return device.protocol.resets.load() >= 1; }))
      << lidar.getStatus().message;
  EXPECT_TRUE(waitFor([&] { return scanOf(lidar)->frameCount() >= 1; }))
      << lidar.getStatus().message;
  lidar.disable();
}

TEST(PhantomRPLidar, NobodyThereIsSaidAndTriedAgain) {
  int port = 0;
  {
    FakeLidar gone;
    port = gone.port();
  }
  PhRPLidarResource lidar;
  lidar.setConnection(PhRPLidarConnection::Tcp);
  lidar.setAddress("127.0.0.1");
  lidar.setNetworkPort(port);
  lidar.enable();
  ASSERT_TRUE(waitFor([&] {
    return contains(lidar.getStatus().message, "Could not open");
  })) << lidar.getStatus().message;
  EXPECT_FALSE(lidar.isStreaming());

  // It is plugged in.
  FakeLidar device;
  device.stop();
  device.start(port);
  EXPECT_TRUE(waitFor([&] { return scanOf(lidar)->frameCount() >= 1; }))
      << lidar.getStatus().message;
  lidar.disable();
}

TEST(PhantomRPLidar, AScannerThatGoesAwayIsPickedUpAgain) {
  auto device = std::make_unique<FakeLidar>();
  const int port = device->port();
  PhRPLidarResource lidar;
  useNetwork(lidar, *device);
  lidar.enable();
  ASSERT_TRUE(waitFor([&] { return scanOf(lidar)->frameCount() >= 1; }))
      << lidar.getStatus().message;

  device.reset();
  EXPECT_TRUE(waitFor([&] { return !lidar.isStreaming(); }))
      << lidar.getStatus().message;
  EXPECT_TRUE(contains(lidar.getStatus().message, "Lost") ||
              contains(lidar.getStatus().message, "Could not open"))
      << lidar.getStatus().message;

  device = std::make_unique<FakeLidar>();
  device->stop();
  device->start(port);
  const uint64_t before = scanOf(lidar)->frameCount();
  EXPECT_TRUE(waitFor([&] { return scanOf(lidar)->frameCount() > before + 2; }))
      << lidar.getStatus().message;
  EXPECT_TRUE(lidar.isStreaming());
  lidar.disable();
}

TEST(PhantomRPLidar, WithNoPortChosenItSaysSo) {
  PhRPLidarResource lidar;
  lidar.enable();
  EXPECT_TRUE(waitFor([&] {
    return contains(lidar.getStatus().message, "Choose the serial port");
  })) << lidar.getStatus().message;
  lidar.disable();
}

TEST(PhantomRPLidar, APortThatIsNotThereIsSaid) {
  PhRPLidarResource lidar;
#if defined(_WIN32)
  lidar.setSerialPort("COM251");
#else
  lidar.setSerialPort("/dev/ttyPhantomRPLidarTest");
#endif
  lidar.setBaudRate(115200);
  lidar.enable();
  EXPECT_TRUE(waitFor([&] {
    return contains(lidar.getStatus().message, "Could not open");
  })) << lidar.getStatus().message;
  EXPECT_FALSE(lidar.isStreaming());
  lidar.disable();
}

TEST(PhantomRPLidar, ItsSettingsSurviveAnAsset) {
  PhRPLidarResource lidar;
  lidar.setConnection(PhRPLidarConnection::Udp);
  lidar.setSerialPort("/dev/ttyUSB3");
  lidar.setBaudRate(460800);
  lidar.setAddress("10.0.0.7");
  lidar.setNetworkPort(8090);
  lidar.setScanMode("DenseBoost");
  EXPECT_TRUE(lidar.isNetworked());

  PhRPLidarResource loaded;
  ASSERT_TRUE(PhReflectionArchive::load(
      &loaded, loaded.getTypeInfo(),
      PhReflectionArchive::save(&lidar, lidar.getTypeInfo())));
  EXPECT_EQ(loaded.getConnection(), PhRPLidarConnection::Udp);
  EXPECT_EQ(loaded.getSerialPort(), "/dev/ttyUSB3");
  EXPECT_EQ(loaded.getBaudRate(), 460800);
  EXPECT_EQ(loaded.getAddress(), "10.0.0.7");
  EXPECT_EQ(loaded.getNetworkPort(), 8090);
  EXPECT_EQ(loaded.getScanMode(), "DenseBoost");
}
