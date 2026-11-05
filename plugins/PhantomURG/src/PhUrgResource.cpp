#include "PhUrgResource.hpp"
#include <PhFrameStamp.hpp>
#include <PhRange.hpp>
#include <PhReflection.hpp>
#include <PhSensors.hpp>
#include <PhThread.hpp>
#include <algorithm>
#include <chrono>
#include <filesystem>
#include <format>
#include <mutex>
#include <set>
#include <thread>
#include <vector>

extern "C" {
#include <urg_sensor.h>
#include <urg_serial_utils.h>
#include <urg_utils.h>
}

namespace {

constexpr auto kBetweenAttempts = std::chrono::seconds(1);

std::mutex &liveMutex() {
  static std::mutex mutex;
  return mutex;
}

std::set<PhUrgResource::Impl *> &live() {
  static std::set<PhUrgResource::Impl *> set;
  return set;
}

// The first serial port that says it is a Hokuyo. Only that:
// urg_serial_find_port on Linux lists every ttyACM and ttyUSB as it finds them,
// and opening one to ask is enough to reset an Arduino, every second for as
// long as this looks.
std::string firstScannerPort() {
  const int found = urg_serial_find_port();
  for (int i = 0; i < found; ++i)
    if (urg_serial_is_urg_port(i))
      return urg_serial_port_name(i);
#if defined(__linux__)
  std::error_code error;
  for (const auto &entry :
       std::filesystem::directory_iterator("/dev/serial/by-id", error))
    if (entry.path().filename().string().find("Hokuyo") != std::string::npos) {
      const auto port = std::filesystem::canonical(entry.path(), error);
      if (!error)
        return port.string();
    }
#endif
  return {};
}

} // namespace

struct PhUrgResource::Impl {
  PhUrgResource *owner = nullptr;
  std::shared_ptr<PhLaserScanSensor> scan =
      std::make_shared<PhLaserScanSensor>("Scan");

  mutable std::mutex mutex;
  PhUrgConnection connection = PhUrgConnection::Serial;
  std::string serialPort;
  int baudRate = 115200;
  std::string address = "192.168.0.10";
  int networkPort = 10940;
  bool intensity = false;
  float minAngle = 0.0f;
  float maxAngle = 0.0f;
  std::string product;
  std::string serialNumber;
  std::string status = "Not in use.";
  uint64_t settings = 0;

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

  void changed(const char *property) {
    {
      std::lock_guard lock(mutex);
      ++settings;
    }
    owner->notifyPropertyChanged(property);
  }

  void stop() {
    if (driver.joinable()) {
      driver.request_stop();
      driver.join();
    }
  }

  // One connection, until it fails or is told to stop. True to go round again
  // at once, which is what a change of settings wants.
  bool runOnce(const std::stop_token &stop) {
    PhUrgConnection how;
    std::string port, host;
    int baud, tcpPort;
    bool withIntensity;
    float first, last;
    uint64_t version;
    {
      std::lock_guard lock(mutex);
      how = connection;
      port = serialPort;
      host = address;
      baud = baudRate;
      tcpPort = networkPort;
      withIntensity = intensity;
      first = minAngle;
      last = maxAngle;
      version = settings;
    }

    const bool serial = how == PhUrgConnection::Serial;
    if (serial && port.empty())
      port = firstScannerPort();
    if (serial && port.empty()) {
      say("No serial port says it is a Hokuyo. Choose its port.");
      return false;
    }
    const std::string where =
        serial ? port : std::format("{}:{}", host, tcpPort);
    say(std::format("Opening {}.", where));

    urg_t urg;
    if (urg_open(&urg, serial ? URG_SERIAL : URG_ETHERNET,
                 serial ? port.c_str() : host.c_str(),
                 serial ? baud : tcpPort) < 0) {
      say(std::format("Could not open {}: {}.", where, urg_error(&urg)));
      urg_close(&urg);
      return false;
    }
    // Asked once, here: each of these is a command to the scanner, and one sent
    // while it is scanning wrecks what comes back.
    const std::string name = urg_sensor_product_type(&urg);
    {
      std::lock_guard lock(mutex);
      product = name;
      serialNumber = urg_sensor_serial_id(&urg);
    }
    owner->notifyPropertyChanged("product");
    owner->notifyPropertyChanged("serialNumber");

    if (first != 0.0f || last != 0.0f) {
      if (urg_set_scanning_parameter(&urg, urg_deg2step(&urg, first),
                                     urg_deg2step(&urg, last), 1) < 0)
        say(std::format("{} cannot scan {} to {} degrees.", where, first,
                        last));
    }

    const urg_measurement_type_t type =
        withIntensity ? URG_DISTANCE_INTENSITY : URG_DISTANCE;
    if (urg_start_measurement(&urg, type, URG_SCAN_INFINITY, 0, 0) < 0) {
      say(std::format("{} would not start: {}.", where, urg_error(&urg)));
      urg_close(&urg);
      return false;
    }

    int32_t nearest = 0, furthest = 0;
    urg_distance_min_max(&urg, &nearest, &furthest);
    const int size = urg_max_data_size(&urg);
    std::vector<int32_t> distances(static_cast<size_t>(size));
    std::vector<unsigned short> strengths(static_cast<size_t>(size));

    uint64_t sequence = 0;
    bool again = false;
    while (!stop.stop_requested()) {
      {
        std::lock_guard lock(mutex);
        if (settings != version) {
          again = true;
          break;
        }
      }
      int32_t timestamp = 0;
      const int count =
          withIntensity
              ? urg_get_distance_intensity(&urg, distances.data(),
                                           strengths.data(), &timestamp)
              : urg_get_distance(&urg, distances.data(), &timestamp);
      if (count <= 0) {
        owner->setStreaming(false);
        say(std::format("Lost {}: {}.", where, urg_error(&urg)));
        urg_close(&urg);
        return false;
      }

      PhLaserScanFrame frame;
      frame.stamp.sequence = sequence++;
      frame.stamp.deviceTimeNs = static_cast<int64_t>(timestamp) * 1'000'000;
      frame.stamp.hostTimeNs = PhFrameStamp::now();
      frame.angleMin = static_cast<float>(urg_index2rad(&urg, 0));
      frame.angleIncrement = count > 1
                                 ? static_cast<float>(urg_index2rad(&urg, 1) -
                                                      urg_index2rad(&urg, 0))
                                 : 0.0f;
      frame.minRange = static_cast<float>(nearest) / 1000.0f;
      frame.maxRange = static_cast<float>(furthest) / 1000.0f;
      frame.ranges.resize(static_cast<size_t>(count));
      for (int i = 0; i < count; ++i)
        // What is under the minimum is an error code rather than a distance.
        frame.ranges[i] = distances[i] >= nearest && distances[i] <= furthest
                              ? static_cast<float>(distances[i]) / 1000.0f
                              : 0.0f;
      if (withIntensity) {
        frame.intensities.resize(static_cast<size_t>(count));
        for (int i = 0; i < count; ++i)
          frame.intensities[i] = static_cast<float>(strengths[i]);
      }
      scan->publish(std::move(frame));
      owner->setStreaming(true);
      say(std::format("{} on {}: {} returns a scan.", name, where, count));
    }
    owner->setStreaming(false);
    // Which tells it to stop as well, and so turns its laser off.
    urg_close(&urg);
    return again;
  }

  void run(std::stop_token stop) {
    PhThread::setCurrentThreadName("URG");
    while (!stop.stop_requested()) {
      if (runOnce(stop))
        continue;
      const auto until = std::chrono::steady_clock::now() + kBetweenAttempts;
      while (!stop.stop_requested() && std::chrono::steady_clock::now() < until)
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
  }
};

PhUrgResource::PhUrgResource() : _impl(std::make_shared<Impl>()) {
  _impl->owner = this;
  setSensors({_impl->scan});
  std::lock_guard lock(liveMutex());
  live().insert(_impl.get());
}

PhUrgResource::~PhUrgResource() {
  {
    std::lock_guard lock(liveMutex());
    live().erase(_impl.get());
  }
  _impl->stop();
}

void PhUrgResource::stopAll() {
  std::lock_guard lock(liveMutex());
  for (Impl *impl : live())
    impl->stop();
}

void PhUrgResource::onEnable() {
  _impl->driver = std::jthread(
      [impl = _impl.get()](std::stop_token stop) { impl->run(stop); });
}

void PhUrgResource::onDisable() {
  _impl->stop();
  _impl->say("Not in use.");
}

#define PH_URG_GET(Type, Name, member)                                         \
  Type PhUrgResource::get##Name() const {                                      \
    std::lock_guard lock(_impl->mutex);                                        \
    return _impl->member;                                                      \
  }
PH_URG_GET(PhUrgConnection, Connection, connection)
PH_URG_GET(std::string, SerialPort, serialPort)
PH_URG_GET(int, BaudRate, baudRate)
PH_URG_GET(std::string, Address, address)
PH_URG_GET(int, NetworkPort, networkPort)
PH_URG_GET(bool, Intensity, intensity)
PH_URG_GET(float, MinAngle, minAngle)
PH_URG_GET(float, MaxAngle, maxAngle)
PH_URG_GET(std::string, Product, product)
PH_URG_GET(std::string, SerialNumber, serialNumber)
PH_URG_GET(std::string, Status, status)
#undef PH_URG_GET

#define PH_URG_SET(Type, Name, member, property, value)                        \
  void PhUrgResource::set##Name(Type given) {                                  \
    {                                                                          \
      std::lock_guard lock(_impl->mutex);                                      \
      _impl->member = value;                                                   \
    }                                                                          \
    _impl->changed(property);                                                  \
  }
PH_URG_SET(PhUrgConnection, Connection, connection, "connection", given)
PH_URG_SET(const std::string &, SerialPort, serialPort, "serialPort", given)
PH_URG_SET(int, BaudRate, baudRate, "baudRate", given)
PH_URG_SET(const std::string &, Address, address, "address", given)
PH_URG_SET(int, NetworkPort, networkPort, "networkPort", given)
PH_URG_SET(bool, Intensity, intensity, "intensity", given)
PH_URG_SET(float, MinAngle, minAngle, "minAngle", given)
PH_URG_SET(float, MaxAngle, maxAngle, "maxAngle", given)
#undef PH_URG_SET

PH_REGISTRATION {
  constexpr int kSerial = static_cast<int>(PhUrgConnection::Serial);
  constexpr int kEthernet = static_cast<int>(PhUrgConnection::Ethernet);

  PhEnum<PhUrgConnection>("UrgConnection")
      .module("URG")
      .value("Serial", PhUrgConnection::Serial)
      .value("Ethernet", PhUrgConnection::Ethernet);

  PhType<PhUrgResource>("UrgResource")
      .module("URG")
      .constructor<>()
      .base_class<PhDeviceResource>()
      .type_meta(PhMeta::Category, "Device")
      .type_meta(PhMeta::AssetIcon, "radar-2")
      .type_meta("label", std::string("Hokuyo URG"))
      .property("connection", &PhUrgResource::getConnection,
                &PhUrgResource::setConnection)
      .property("serialPort", &PhUrgResource::getSerialPort,
                &PhUrgResource::setSerialPort)
      .meta(PhMeta::Widget, "serialPort")
      .meta(PhMeta::EditorVisibleWhen, "connection")
      .meta(PhMeta::EditorVisibleEquals, kSerial)
      .meta(PhMeta::Description,
            "Empty is the first port that says it is a Hokuyo. Nothing else is "
            "opened to find out.")
      .property("baudRate", &PhUrgResource::getBaudRate,
                &PhUrgResource::setBaudRate)
      .meta(PhMeta::EditorVisibleWhen, "connection")
      .meta(PhMeta::EditorVisibleEquals, kSerial)
      .meta(PhMeta::Description,
            "Over USB this makes no difference. Over RS-232 it is what the "
            "scanner is set to.")
      .property("address", &PhUrgResource::getAddress,
                &PhUrgResource::setAddress)
      .meta(PhMeta::EditorVisibleWhen, "connection")
      .meta(PhMeta::EditorVisibleEquals, kEthernet)
      .property("networkPort", &PhUrgResource::getNetworkPort,
                &PhUrgResource::setNetworkPort)
      .meta(PhMeta::EditorVisibleWhen, "connection")
      .meta(PhMeta::EditorVisibleEquals, kEthernet)
      .property("intensity", &PhUrgResource::getIntensity,
                &PhUrgResource::setIntensity)
      .meta(PhMeta::Description,
            "Ask for how strong each return is as well, which not every model "
            "can give.")
      .property("minAngle", &PhUrgResource::getMinAngle,
                &PhUrgResource::setMinAngle)
      .meta(PhMeta::Description,
            "Degrees of the scan to keep, positive to the scanner's left. Both "
            "0 for all it has.")
      .property("maxAngle", &PhUrgResource::getMaxAngle,
                &PhUrgResource::setMaxAngle)
      .readonly_property("product", &PhUrgResource::getProduct)
      .meta(PhMeta::Transient, true)
      .readonly_property("serialNumber", &PhUrgResource::getSerialNumber)
      .meta(PhMeta::Transient, true)
      .readonly_property("status", &PhUrgResource::getStatus)
      .meta(PhMeta::Transient, true);
}
