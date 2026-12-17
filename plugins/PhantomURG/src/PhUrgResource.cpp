#include "PhUrgResource.hpp"

#include <core/PhFrameStamp.hpp>
#include <device/range/PhRange.hpp>
#include <device/sensor/PhSensors.hpp>
#include <reflection/PhReflection.hpp>

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <format>
#include <mutex>
#include <vector>

extern "C" {
#include <urg_sensor.h>
#include <urg_serial_utils.h>
#include <urg_utils.h>
}

namespace {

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

  void changed(const char *property) {
    owner->restartDriver();
    owner->notifyPropertyChanged(property);
  }
};

namespace {

using Clock = PhDeviceResource::Clock;

// One connection to the scanner, measuring until it is closed (which stops
// it, and turns its laser off).
class UrgDriver final : public PhDeviceResource::Driver {
public:
  UrgDriver(PhUrgResource::Impl &impl, PhStatus &status, std::string where,
            bool intensity)
      : _impl(impl), _status(status), _where(std::move(where)),
        _intensity(intensity) {}
  ~UrgDriver() override {
    if (_open)
      urg_close(&_urg);
  }

  // Connected and measuring, or why not.
  bool open(bool serial, const std::string &port, int baudOrPort, float first,
            float last, std::string &why) {
    if (urg_open(&_urg, serial ? URG_SERIAL : URG_ETHERNET, port.c_str(),
                 baudOrPort) < 0) {
      why = std::format("Could not open {}: {}.", _where, urg_error(&_urg));
      urg_close(&_urg);
      return false;
    }
    _open = true;
    // Asked once, here: each of these is a command to the scanner, and one
    // sent while it is scanning wrecks what comes back.
    _name = urg_sensor_product_type(&_urg);
    {
      std::lock_guard lock(_impl.mutex);
      _impl.product = _name;
      _impl.serialNumber = urg_sensor_serial_id(&_urg);
    }
    if ((first != 0.0f || last != 0.0f) &&
        urg_set_scanning_parameter(&_urg, urg_deg2step(&_urg, first),
                                   urg_deg2step(&_urg, last), 1) < 0)
      _status.warning(
          std::format("{} cannot scan {} to {} degrees.", _where, first, last));
    if (urg_start_measurement(
            &_urg, _intensity ? URG_DISTANCE_INTENSITY : URG_DISTANCE,
            URG_SCAN_INFINITY, 0, 0) < 0) {
      why = std::format("{} would not start: {}.", _where, urg_error(&_urg));
      return false;
    }
    urg_distance_min_max(&_urg, &_nearest, &_furthest);
    const size_t size = static_cast<size_t>(urg_max_data_size(&_urg));
    _distances.resize(size);
    _strengths.resize(size);
    return true;
  }

  std::string describe() const override {
    return std::format("{} on {}", _name, _where);
  }
  Clock::time_point lastHeard() const override { return _heard; }

  bool pump(std::chrono::milliseconds) override {
    int32_t timestamp = 0;
    const int count =
        _intensity ? urg_get_distance_intensity(&_urg, _distances.data(),
                                                _strengths.data(), &timestamp)
                   : urg_get_distance(&_urg, _distances.data(), &timestamp);
    if (count <= 0) {
      _status.error(std::format("Lost {}: {}.", _where, urg_error(&_urg)));
      return false;
    }

    PhLaserScanFrame frame;
    frame.stamp.sequence = _sequence++;
    frame.stamp.deviceTimeNs = static_cast<int64_t>(timestamp) * 1'000'000;
    frame.stamp.hostTimeNs = PhFrameStamp::now();
    frame.angleMin = static_cast<float>(urg_index2rad(&_urg, 0));
    frame.angleIncrement = count > 1
                               ? static_cast<float>(urg_index2rad(&_urg, 1) -
                                                    urg_index2rad(&_urg, 0))
                               : 0.0f;
    frame.minRange = static_cast<float>(_nearest) / 1000.0f;
    frame.maxRange = static_cast<float>(_furthest) / 1000.0f;
    frame.ranges.resize(static_cast<size_t>(count));
    for (int i = 0; i < count; ++i)
      // What is under the minimum is an error code rather than a distance.
      frame.ranges[i] = _distances[i] >= _nearest && _distances[i] <= _furthest
                            ? static_cast<float>(_distances[i]) / 1000.0f
                            : 0.0f;
    if (_intensity) {
      frame.intensities.resize(static_cast<size_t>(count));
      for (int i = 0; i < count; ++i)
        frame.intensities[i] = static_cast<float>(_strengths[i]);
    }
    _impl.scan->publish(std::move(frame));
    _heard = Clock::now();
    _status.ok(std::format("{}: {} returns a scan.", describe(), count));
    return true;
  }

private:
  PhUrgResource::Impl &_impl;
  PhStatus &_status;
  std::string _where;
  bool _intensity;
  urg_t _urg{};
  bool _open = false;
  std::string _name;
  int32_t _nearest = 0, _furthest = 0;
  std::vector<int32_t> _distances;
  std::vector<unsigned short> _strengths;
  uint64_t _sequence = 0;
  Clock::time_point _heard{};
};

} // namespace

PhUrgResource::PhUrgResource() : _impl(std::make_shared<Impl>()) {
  _impl->owner = this;
  setSensors({_impl->scan});
}

PhUrgResource::~PhUrgResource() { stopDriver(); }

std::unique_ptr<PhDeviceResource::Driver>
PhUrgResource::openDriver(std::string &why) {
  PhUrgConnection how;
  std::string port, host;
  int baud, tcpPort;
  bool withIntensity;
  float first, last;
  {
    std::lock_guard lock(_impl->mutex);
    how = _impl->connection;
    port = _impl->serialPort;
    host = _impl->address;
    baud = _impl->baudRate;
    tcpPort = _impl->networkPort;
    withIntensity = _impl->intensity;
    first = _impl->minAngle;
    last = _impl->maxAngle;
  }
  const bool serial = how == PhUrgConnection::Serial;
  if (serial && port.empty())
    port = firstScannerPort();
  if (serial && port.empty()) {
    statusReporter().info(
        "No serial port says it is a Hokuyo. Choose its port.");
    return nullptr;
  }
  const std::string where = serial ? port : std::format("{}:{}", host, tcpPort);
  statusReporter().info(std::format("Opening {}.", where));
  auto driver = std::make_unique<UrgDriver>(*_impl, statusReporter(), where,
                                            withIntensity);
  if (!driver->open(serial, serial ? port : host, serial ? baud : tcpPort,
                    first, last, why))
    return nullptr;
  notifyPropertyChanged("product");
  notifyPropertyChanged("serialNumber");
  return driver;
}

#define PH_URG_GET(Type, Name, member)                                         \
  Type PhUrgResource::member() const {                                         \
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
      .property("connection", &PhUrgResource::connection,
                &PhUrgResource::setConnection)
      .property("serialPort", &PhUrgResource::serialPort,
                &PhUrgResource::setSerialPort)
      .meta(PhMeta::Widget, "serialPort")
      .meta(PhMeta::EditorVisibleWhen, "connection")
      .meta(PhMeta::EditorVisibleEquals, kSerial)
      .meta(PhMeta::Description,
            "Empty is the first port that says it is a Hokuyo. Nothing else is "
            "opened to find out.")
      .property("baudRate", &PhUrgResource::baudRate,
                &PhUrgResource::setBaudRate)
      .meta(PhMeta::EditorVisibleWhen, "connection")
      .meta(PhMeta::EditorVisibleEquals, kSerial)
      .meta(PhMeta::Description,
            "Over USB this makes no difference. Over RS-232 it is what the "
            "scanner is set to.")
      .property("address", &PhUrgResource::address, &PhUrgResource::setAddress)
      .meta(PhMeta::EditorVisibleWhen, "connection")
      .meta(PhMeta::EditorVisibleEquals, kEthernet)
      .property("networkPort", &PhUrgResource::networkPort,
                &PhUrgResource::setNetworkPort)
      .meta(PhMeta::EditorVisibleWhen, "connection")
      .meta(PhMeta::EditorVisibleEquals, kEthernet)
      .property("intensity", &PhUrgResource::intensity,
                &PhUrgResource::setIntensity)
      .meta(PhMeta::Description,
            "Ask for how strong each return is as well, which not every model "
            "can give.")
      .property("minAngle", &PhUrgResource::minAngle,
                &PhUrgResource::setMinAngle)
      .meta(PhMeta::Unit, "deg")
      .meta(PhMeta::Description,
            "Degrees of the scan to keep, positive to the scanner's left. Both "
            "0 for all it has.")
      .property("maxAngle", &PhUrgResource::maxAngle,
                &PhUrgResource::setMaxAngle)
      .meta(PhMeta::Unit, "deg")
      .readonly_property("product", &PhUrgResource::product)
      .meta(PhMeta::Transient, true)
      .readonly_property("serialNumber", &PhUrgResource::serialNumber)
      .meta(PhMeta::Transient, true);
}
