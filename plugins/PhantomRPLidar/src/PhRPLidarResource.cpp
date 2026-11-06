#include "PhRPLidarResource.hpp"
#include <PhFrameStamp.hpp>
#include <PhRange.hpp>
#include <PhReflection.hpp>
#include <PhSensors.hpp>
#include <PhThread.hpp>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <format>
#include <mutex>
#include <numbers>
#include <set>
#include <thread>
#include <vector>

// Last: it defines DEPRECATED and, outside GCC, __attribute__.
#include <sl_lidar_driver.h>

namespace {

constexpr auto kBetweenAttempts = std::chrono::seconds(1);
// A motor starting from rest takes a couple of seconds to come up to speed
// before the first turn is whole; after that the slowest of them still turns
// twice a second.
constexpr auto kFirstScanWithin = std::chrono::seconds(6);
constexpr auto kScanWithin = std::chrono::seconds(2);
constexpr uint32_t kAskMs = 1000;
// What RPLIDARs talk at: the A1 and early A2 115200, later A2, A3 and S1
// 256000, the C1 460800, S2 and S3 1000000.
constexpr int kBaudRates[] = {115200, 256000, 460800, 1000000};
// A turn's rays are this many a degree, worked out from how many returns a
// turn brings; it changes only once that has said so for this many turns
// running, so a motor coming up to speed does not change it back and forth.
constexpr int kTurnsToChangeResolution = 10;

std::mutex &liveMutex() {
  static std::mutex mutex;
  return mutex;
}

std::set<PhRPLidarResource::Impl *> &live() {
  static std::set<PhRPLidarResource::Impl *> set;
  return set;
}

std::string devicePath(const std::string &port) {
#if defined(_WIN32)
  // COM10 and up only open by their device path, which the lower ones also
  // have.
  if (port.size() > 3 && port.rfind("\\\\.\\", 0) != 0 &&
      (port.rfind("COM", 0) == 0 || port.rfind("com", 0) == 0))
    return "\\\\.\\" + port;
#endif
  return port;
}

// Its name, which fills a fixed array (padded with NULs) rather than ending at
// one.
std::string nameOf(const sl::LidarScanMode &mode) {
  return std::string(mode.scan_mode,
                     strnlen(mode.scan_mode, sizeof(mode.scan_mode)));
}

std::string hex(const uint8_t *bytes, size_t size) {
  std::string out;
  for (size_t i = 0; i < size; ++i)
    out += std::format("{:02X}", bytes[i]);
  return out;
}

// One open channel and the driver on it, closed in the order the SDK wants:
// the driver closes a channel it was bound to, and nothing else does; a
// socket it never got is closed here, and closing one twice crashes.
struct Link {
  std::unique_ptr<sl::IChannel> channel;
  std::unique_ptr<sl::ILidarDriver> driver;
  bool socket = false;
  bool bound = false;

  ~Link() {
    if (bound)
      driver->disconnect();
    else if (socket && channel)
      channel->close();
    driver.reset();
    channel.reset();
  }
};

} // namespace

struct PhRPLidarResource::Impl {
  PhRPLidarResource *owner = nullptr;
  std::shared_ptr<PhLaserScanSensor> scan =
      std::make_shared<PhLaserScanSensor>("Scan");

  mutable std::mutex mutex;
  PhRPLidarConnection connection = PhRPLidarConnection::Serial;
  std::string serialPort;
  int baudRate = 0;
  std::string address = "192.168.11.2";
  int networkPort = 8089;
  std::string scanMode;
  std::string product;
  std::string serialNumber;
  std::string firmware;
  std::string scanModeList;
  float frequency = 0.0f;
  std::string status = "Not in use.";
  uint64_t settings = 0;
  // The rate a scanner answered at when asked to find it, until the settings
  // change.
  int foundBaudRate = 0;

  std::jthread driver;

  void say(const std::string &text) {
    {
      std::lock_guard lock(mutex);
      if (status == text)
        return;
      status = text;
    }
    owner->notifyPropertyChanged("status");
  }

  template <typename T>
  void report(T Impl::*member, T value, const char *property) {
    {
      std::lock_guard lock(mutex);
      if (this->*member == value)
        return;
      this->*member = std::move(value);
    }
    owner->notifyPropertyChanged(property);
  }

  void changed(const char *property) {
    {
      std::lock_guard lock(mutex);
      ++settings;
      foundBaudRate = 0;
    }
    owner->notifyPropertyChanged(property);
  }

  void stop() {
    if (driver.joinable()) {
      driver.request_stop();
      driver.join();
    }
  }

  // A channel to the scanner and a driver bound to it. Null when the channel
  // would not open (no such port, nobody listening on that address).
  static std::unique_ptr<Link> open(PhRPLidarConnection how,
                                    const std::string &where, int rateOrPort) {
    auto link = std::make_unique<Link>();
    sl::Result<sl::IChannel *> channel =
        how == PhRPLidarConnection::Serial
            ? sl::createSerialPortChannel(devicePath(where), rateOrPort)
        : how == PhRPLidarConnection::Udp
            ? sl::createUdpChannel(where, rateOrPort)
            : sl::createTcpChannel(where, rateOrPort);
    if (!channel)
      return nullptr;
    link->channel.reset(*channel);
    link->socket = how != PhRPLidarConnection::Serial;
    sl::Result<sl::ILidarDriver *> driver = sl::createLidarDriver();
    if (!driver)
      return nullptr;
    link->driver.reset(*driver);
    if (SL_IS_FAIL(link->driver->connect(link->channel.get())))
      return nullptr;
    link->bound = true;
    return link;
  }

  // One connection, until it fails or is told to stop. True to go round again
  // at once, which is what a change of settings wants.
  bool runOnce(const std::stop_token &stop) {
    PhRPLidarConnection how;
    std::string port, host, wantedMode;
    int baud, tcpPort, found;
    uint64_t version;
    {
      std::lock_guard lock(mutex);
      how = connection;
      port = serialPort;
      host = address;
      baud = baudRate;
      tcpPort = networkPort;
      wantedMode = scanMode;
      found = foundBaudRate;
      version = settings;
    }

    const bool serial = how == PhRPLidarConnection::Serial;
    if (serial && port.empty()) {
      say("Choose the serial port it is on.");
      return false;
    }
    const std::string where =
        serial ? port : std::format("{}:{}", host, tcpPort);
    say(std::format("Opening {}.", where));

    // A scanner that answers at a rate says what it is.
    std::unique_ptr<Link> link;
    sl_lidar_response_device_info_t info{};
    std::vector<int> rates;
    if (!serial)
      rates = {tcpPort};
    else if (baud > 0)
      rates = {baud};
    else if (found > 0)
      rates = {found};
    else
      rates.assign(std::begin(kBaudRates), std::end(kBaudRates));
    for (const int rate : rates) {
      if (stop.stop_requested())
        return false;
      link = open(how, serial ? port : host, rate);
      if (!link) {
        say(std::format("Could not open {}.", where));
        return false;
      }
      if (SL_IS_OK(link->driver->getDeviceInfo(info, kAskMs))) {
        if (serial && baud <= 0) {
          std::lock_guard lock(mutex);
          if (settings == version)
            foundBaudRate = rate;
        }
        break;
      }
      link.reset();
    }
    if (!link) {
      say(serial && rates.size() > 1
              ? std::format("Nothing answered on {} at 115200, 256000, 460800 "
                            "or 1000000 baud.",
                            where)
          : serial ? std::format("Nothing answered on {} at {} baud.", where,
                                 rates.front())
                   : std::format("Nothing answered on {}.", where));
      return false;
    }

    // Asked before it scans: each of these is a command, and the driver stops
    // the scan to send one.
    std::string name;
    if (SL_IS_FAIL(link->driver->getModelNameDescriptionString(name, true,
                                                               &info, kAskMs)))
      name.clear();
    name = name.c_str(); // the alias comes with its terminator
    if (name.empty())
      name = "RPLIDAR";
    report(&Impl::product, name, "product");
    report(&Impl::serialNumber, hex(info.serialnum, sizeof(info.serialnum)),
           "serialNumber");
    report(&Impl::firmware,
           std::format("{}.{:02} (hardware {})", info.firmware_version >> 8,
                       info.firmware_version & 0xff, info.hardware_version),
           "firmware");

    sl_lidar_response_device_health_t health{};
    if (SL_IS_OK(link->driver->getHealth(health, kAskMs)) &&
        health.status == SL_LIDAR_STATUS_ERROR) {
      // Its self-protection: a reset is what brings it out.
      say(std::format("{} on {} reports error {:#x}; it is reset and tried "
                      "again.",
                      name, where, health.error_code));
      link->driver->reset();
      return false;
    }

    std::vector<sl::LidarScanMode> modes;
    if (SL_IS_FAIL(link->driver->getAllSupportedScanModes(modes, kAskMs)))
      modes.clear();
    sl_u16 typical = 0;
    const bool knowsTypical =
        SL_IS_OK(link->driver->getTypicalScanMode(typical, kAskMs));
    std::string choices = "\tIts own choice";
    for (const auto &mode : modes)
      if (knowsTypical && mode.id == typical)
        choices += " (" + nameOf(mode) + ")";
    for (const auto &mode : modes)
      choices += "\n" + nameOf(mode);
    report(&Impl::scanModeList, choices, "scanModeList");

    sl::LidarScanMode used{};
    std::string note;
    sl_result started;
    const auto chosen =
        std::find_if(modes.begin(), modes.end(), [&](const auto &mode) {
          return !wantedMode.empty() && wantedMode == nameOf(mode);
        });
    if (chosen != modes.end()) {
      started =
          link->driver->startScanExpress(false, chosen->id, 0, &used, kAskMs);
    } else {
      if (!wantedMode.empty())
        note = std::format(" (it has no mode called {})", wantedMode);
      started = link->driver->startScan(false, true, 0, &used);
    }
    if (SL_IS_FAIL(started)) {
      say(std::format("{} on {} would not start scanning.", name, where));
      return false;
    }
    const std::string modeName =
        used.scan_mode[0] ? nameOf(used) : std::string("its own mode");

    std::vector<sl_lidar_response_measurement_node_hq_t> nodes(8192);
    uint64_t sequence = 0;
    int perDegree = 0, proposed = 0, proposals = 0;
    sl_u64 previous = 0;
    double turns = 0.0;
    bool any = false;
    auto lastScan = std::chrono::steady_clock::now();
    bool again = false, lost = false;
    while (!stop.stop_requested()) {
      {
        std::lock_guard lock(mutex);
        if (settings != version) {
          again = true;
          break;
        }
      }
      size_t count = nodes.size();
      sl_u64 began = 0;
      const sl_result got = link->driver->grabScanDataHqWithTimeStamp(
          nodes.data(), count, began, 200);
      if (SL_IS_FAIL(got) || count == 0) {
        if (std::chrono::steady_clock::now() - lastScan >
            (any ? kScanWithin : kFirstScanWithin)) {
          lost = true;
          break;
        }
        continue;
      }
      lastScan = std::chrono::steady_clock::now();

      // As many rays as it has returns, in whole rays a degree, so they are
      // evenly spaced and seldom empty.
      const int fits = std::max(1, static_cast<int>(count / 360));
      if (perDegree == 0) {
        perDegree = fits;
      } else if (fits != perDegree) {
        proposals = fits == proposed ? proposals + 1 : 1;
        proposed = fits;
        if (proposals >= kTurnsToChangeResolution) {
          perDegree = fits;
          proposals = 0;
        }
      } else {
        proposals = 0;
      }
      const int rays = 360 * perDegree;

      PhLaserScanFrame frame;
      frame.stamp.sequence = sequence++;
      // The SDK's estimate of when the turn began, on the host's monotonic
      // clock: none of these scanners stamps its own.
      frame.stamp.deviceTimeNs = static_cast<int64_t>(began) * 1000;
      frame.stamp.hostTimeNs = PhFrameStamp::now();
      frame.angleMin = 0.0f;
      frame.angleIncrement = 2.0f * std::numbers::pi_v<float> / rays;
      frame.maxRange = used.max_distance;
      frame.ranges.assign(static_cast<size_t>(rays), 0.0f);
      frame.intensities.assign(static_cast<size_t>(rays), 0.0f);
      for (size_t i = 0; i < count; ++i) {
        const auto &node = nodes[i];
        if (node.dist_mm_q2 == 0)
          continue; // no return
        // Clockwise degrees in, anticlockwise out.
        const double clockwise = node.angle_z_q14 * 90.0 / 16384.0;
        double left = std::fmod(360.0 - clockwise, 360.0);
        if (left < 0.0)
          left += 360.0;
        const size_t ray =
            static_cast<size_t>(std::lround(left * perDegree)) % rays;
        const float range = static_cast<float>(node.dist_mm_q2) / 4000.0f;
        // Two returns on one ray: the nearer, which is the one in the way.
        if (frame.ranges[ray] == 0.0f || range < frame.ranges[ray]) {
          frame.ranges[ray] = range;
          frame.intensities[ray] = static_cast<float>(node.quality);
        }
      }
      scan->publish(std::move(frame));
      owner->setStreaming(true);

      if (previous != 0 && began > previous) {
        const double now = 1e6 / static_cast<double>(began - previous);
        turns = turns > 0.0 ? turns * 0.8 + now * 0.2 : now;
        report(&Impl::frequency,
               static_cast<float>(std::round(turns * 10.0) / 10.0),
               "frequency");
      }
      previous = began;
      any = true;
      say(turns > 0.0 ? std::format("{} on {}: {}{} at {:.1f} Hz.", name,
                                    where, modeName, note, turns)
                      : std::format("{} on {}: {}{}.", name, where, modeName,
                                    note));
    }
    owner->setStreaming(false);
    report(&Impl::frequency, 0.0f, "frequency");
    if (lost) {
      say(std::format("Lost {}: no scan came for {} seconds.", where,
                      std::chrono::duration_cast<std::chrono::seconds>(
                          any ? kScanWithin : kFirstScanWithin)
                          .count()));
      return false;
    }
    // Which turns its laser off, and the motor with it.
    link->driver->stop();
    link->driver->setMotorSpeed(0);
    return again;
  }

  void run(std::stop_token stop) {
    PhThread::setCurrentThreadName("RPLidar");
    while (!stop.stop_requested()) {
      if (runOnce(stop))
        continue;
      const auto until = std::chrono::steady_clock::now() + kBetweenAttempts;
      while (!stop.stop_requested() && std::chrono::steady_clock::now() < until)
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
  }
};

PhRPLidarResource::PhRPLidarResource() : _impl(std::make_shared<Impl>()) {
  _impl->owner = this;
  setSensors({_impl->scan});
  std::lock_guard lock(liveMutex());
  live().insert(_impl.get());
}

PhRPLidarResource::~PhRPLidarResource() {
  {
    std::lock_guard lock(liveMutex());
    live().erase(_impl.get());
  }
  _impl->stop();
}

void PhRPLidarResource::stopAll() {
  std::lock_guard lock(liveMutex());
  for (Impl *impl : live())
    impl->stop();
}

void PhRPLidarResource::onEnable() {
  _impl->driver = std::jthread(
      [impl = _impl.get()](std::stop_token stop) { impl->run(stop); });
}

void PhRPLidarResource::onDisable() {
  _impl->stop();
  _impl->say("Not in use.");
}

bool PhRPLidarResource::isNetworked() const {
  return getConnection() != PhRPLidarConnection::Serial;
}

#define PH_RPLIDAR_GET(Type, Name, member)                                     \
  Type PhRPLidarResource::get##Name() const {                                  \
    std::lock_guard lock(_impl->mutex);                                        \
    return _impl->member;                                                      \
  }
PH_RPLIDAR_GET(PhRPLidarConnection, Connection, connection)
PH_RPLIDAR_GET(std::string, SerialPort, serialPort)
PH_RPLIDAR_GET(int, BaudRate, baudRate)
PH_RPLIDAR_GET(std::string, Address, address)
PH_RPLIDAR_GET(int, NetworkPort, networkPort)
PH_RPLIDAR_GET(std::string, ScanMode, scanMode)
PH_RPLIDAR_GET(std::string, Product, product)
PH_RPLIDAR_GET(std::string, SerialNumber, serialNumber)
PH_RPLIDAR_GET(std::string, Firmware, firmware)
PH_RPLIDAR_GET(std::string, ScanModeList, scanModeList)
PH_RPLIDAR_GET(float, Frequency, frequency)
PH_RPLIDAR_GET(std::string, Status, status)
#undef PH_RPLIDAR_GET

#define PH_RPLIDAR_SET(Type, Name, member, property)                           \
  void PhRPLidarResource::set##Name(Type given) {                              \
    {                                                                          \
      std::lock_guard lock(_impl->mutex);                                      \
      _impl->member = given;                                                   \
    }                                                                          \
    _impl->changed(property);                                                  \
  }
PH_RPLIDAR_SET(const std::string &, SerialPort, serialPort, "serialPort")
PH_RPLIDAR_SET(int, BaudRate, baudRate, "baudRate")
PH_RPLIDAR_SET(const std::string &, Address, address, "address")
PH_RPLIDAR_SET(int, NetworkPort, networkPort, "networkPort")
PH_RPLIDAR_SET(const std::string &, ScanMode, scanMode, "scanMode")
#undef PH_RPLIDAR_SET

void PhRPLidarResource::setConnection(PhRPLidarConnection connection) {
  {
    std::lock_guard lock(_impl->mutex);
    _impl->connection = connection;
  }
  _impl->changed("connection");
  notifyPropertyChanged("networked");
}

PH_REGISTRATION {
  constexpr int kSerial = static_cast<int>(PhRPLidarConnection::Serial);

  PhEnum<PhRPLidarConnection>("RPLidarConnection")
      .module("RPLidar")
      .value("Serial", PhRPLidarConnection::Serial)
      .value("Udp", PhRPLidarConnection::Udp)
      .value("Tcp", PhRPLidarConnection::Tcp);

  PhType<PhRPLidarResource>("RPLidarResource")
      .module("RPLidar")
      .constructor<>()
      .base_class<PhDeviceResource>()
      .type_meta(PhMeta::Category, "Device")
      .type_meta(PhMeta::AssetIcon, "radar-2")
      .type_meta("label", std::string("Slamtec RPLIDAR"))
      .property("connection", &PhRPLidarResource::getConnection,
                &PhRPLidarResource::setConnection)
      .meta(PhMeta::Description,
            "Serial for USB and UART. Udp for the Ethernet models (T1, S2E), "
            "Tcp for a serial-to-Ethernet bridge.")
      .readonly_property("networked", &PhRPLidarResource::isNetworked)
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::EditorVisible, false)
      .property("serialPort", &PhRPLidarResource::getSerialPort,
                &PhRPLidarResource::setSerialPort)
      .meta(PhMeta::Widget, "serialPort")
      .meta(PhMeta::EditorVisibleWhen, "connection")
      .meta(PhMeta::EditorVisibleEquals, kSerial)
      .meta(PhMeta::Description,
            "Its USB adapter is a CP210x or CH340, which other boards use as "
            "well, so it is not looked for.")
      .property("baudRate", &PhRPLidarResource::getBaudRate,
                &PhRPLidarResource::setBaudRate)
      .meta(PhMeta::EditorVisibleWhen, "connection")
      .meta(PhMeta::EditorVisibleEquals, kSerial)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Description,
            "0 tries 115200 (A1, A2), 256000 (A2M12, A3, S1), 460800 (C1) and "
            "1000000 (S2, S3) and keeps the one it answers at.")
      .property("address", &PhRPLidarResource::getAddress,
                &PhRPLidarResource::setAddress)
      .meta(PhMeta::EditorVisibleWhen, "networked")
      .meta(PhMeta::Description, "192.168.11.2 is what they come set to.")
      .property("networkPort", &PhRPLidarResource::getNetworkPort,
                &PhRPLidarResource::setNetworkPort)
      .meta(PhMeta::EditorVisibleWhen, "networked")
      .meta(PhMeta::Description,
            "8089 for the Ethernet models; a bridge's own over TCP (Slamtec's "
            "uses 20108).")
      .method("getScanModeList", &PhRPLidarResource::getScanModeList)
      .property("scanMode", &PhRPLidarResource::getScanMode,
                &PhRPLidarResource::setScanMode)
      .meta("options_method", "getScanModeList")
      .meta(PhMeta::Description,
            "Which of its scan modes. Empty is its own choice; the list fills "
            "in once it has been opened.")
      .readonly_property("product", &PhRPLidarResource::getProduct)
      .meta(PhMeta::Transient, true)
      .readonly_property("serialNumber", &PhRPLidarResource::getSerialNumber)
      .meta(PhMeta::Transient, true)
      .readonly_property("firmware", &PhRPLidarResource::getFirmware)
      .meta(PhMeta::Transient, true)
      .readonly_property("frequency", &PhRPLidarResource::getFrequency)
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::Description, "Turns a second, measured.")
      .readonly_property("scanModeList", &PhRPLidarResource::getScanModeList)
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::EditorVisible, false)
      .readonly_property("status", &PhRPLidarResource::getStatus)
      .meta(PhMeta::Transient, true);
}
