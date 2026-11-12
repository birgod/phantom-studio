#include "PhViscaCameraResource.hpp"
#include "PhVisca.hpp"
#include <PhEngine.hpp>
#include <PhIpAddress.hpp>
#include <PhReflection.hpp>
#include <PhSerialServer.hpp>
#include <PhSocketPoller.hpp>
#include <PhUdpSocket.hpp>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <deque>
#include <format>
#include <mutex>

namespace {

using Clock = std::chrono::steady_clock;
constexpr auto kAnswerWait = std::chrono::milliseconds(200);
constexpr int kNetworkTransport = static_cast<int>(PhViscaTransport::Network);
constexpr int kSerialTransport = static_cast<int>(PhViscaTransport::Serial);

// A BRC-X400's pan and tilt speed steps 01 to 18h, degrees a second (PAN-TILT
// SLOW off). Tilt goes to 17h.
constexpr double kSpeeds[] = {1.1, 1.3, 1.6, 2.2, 2.9, 6.7, 11, 23,
                              24,  27,  41,  43,  47,  49,  54, 57,
                              62,  64,  69,  72,  80,  84,  91, 101};
constexpr int kFastestPan = 0x18;
constexpr int kFastestTilt = 0x17;

float ringOf(uint32_t raw, int low, int high) {
  if (low == high)
    return 0.0f;
  return std::clamp(static_cast<float>(static_cast<int>(raw) - low) /
                        static_cast<float>(high - low),
                    0.0f, 1.0f);
}

uint32_t rawOf(float ring, int low, int high) {
  return static_cast<uint32_t>(std::lround(
      low + static_cast<double>(std::clamp(ring, 0.0f, 1.0f)) * (high - low)));
}

// One way of getting a packet to the head and its reply back.
class Link {
public:
  virtual ~Link() = default;
  // Send `packet` and wait for what answers it: an ACK (or a completion, or an
  // error) for a command, the answer (or an error) for an inquiry.
  virtual bool exchange(const std::string &packet, bool inquiry,
                        PhViscaReply &reply, std::string &error) = 0;
};

bool answers(const PhViscaReply &reply, bool inquiry) {
  using Kind = PhViscaReply::Kind;
  if (reply.kind == Kind::Error)
    return true;
  return inquiry ? reply.kind == Kind::Answer
                 : reply.kind == Kind::Ack || reply.kind == Kind::Completion;
}

// Sony's VISCA over IP: the header, and a sequence number that matches a reply
// to what it answers.
class NetworkLink : public Link {
  PhUdpSocket _socket;
  PhEndpoint _camera;
  uint32_t _sequence = 0;

  bool sendMessage(uint16_t type, const std::string &payload) {
    PhViscaMessage message{type, _sequence, payload};
    const std::string data = phViscaWrap(message);
    return _socket.sendTo(data.data(), data.size(), _camera) ==
           static_cast<long>(data.size());
  }

  // The next message from the camera within the time left. Null at the end.
  std::optional<PhViscaMessage> receive(Clock::time_point until) {
    PhSocketPoller poller;
    poller.add(_socket, PhSocketPoller::Read);
    std::vector<PhSocketPoller::Entry> ready;
    while (true) {
      const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(
          until - Clock::now());
      if (left.count() <= 0)
        return std::nullopt;
      if (poller.poll(static_cast<int>(left.count()), ready) <= 0)
        return std::nullopt;
      char buffer[64];
      PhEndpoint from;
      const long got = _socket.receiveFrom(buffer, sizeof(buffer), from);
      if (got <= 0)
        continue;
      if (auto message =
              phViscaUnwrap(std::string(buffer, static_cast<size_t>(got))))
        return message;
    }
  }

public:
  bool open(const std::string &host, int port, std::string &why) {
    PhIpAddress address;
    if (auto literal = PhIpAddress::fromString(host)) {
      address = *literal;
    } else {
      const auto found = PhIpAddress::resolve(host);
      if (found.empty()) {
        why = std::format("Cannot find {}", host);
        return false;
      }
      address = found.front();
    }
    if (!_socket.open(address.family())) {
      why = "Cannot open a UDP socket";
      return false;
    }
    _socket.setBlocking(false);
    _camera = PhEndpoint(address, static_cast<uint16_t>(port));
    resetSequence();
    return true;
  }

  // Start counting from 0, as the camera is told to. A camera that does not
  // answer this is asked anyway: the inquiries say whether it is there.
  void resetSequence() {
    _sequence = 0;
    sendMessage(kPhViscaControl, std::string(1, '\x01'));
    const auto until = Clock::now() + kAnswerWait;
    while (auto message = receive(until))
      if (message->type == kPhViscaControlReply)
        break;
  }

  bool exchange(const std::string &packet, bool inquiry, PhViscaReply &reply,
                std::string &error) override {
    ++_sequence;
    if (!sendMessage(inquiry ? kPhViscaInquiry : kPhViscaCommand, packet)) {
      error = "cannot send";
      return false;
    }
    const auto until = Clock::now() + kAnswerWait;
    while (auto message = receive(until)) {
      if (message->type == kPhViscaControlReply) {
        // ERROR 0F 01: the camera lost count of the sequence.
        if (message->payload.size() >= 2 &&
            static_cast<uint8_t>(message->payload[0]) == 0x0F) {
          resetSequence();
          error = "the sequence was out of step";
          return false;
        }
        continue;
      }
      if (message->type != kPhViscaReply || message->sequence != _sequence)
        continue;
      reply = phViscaReadReply(message->payload);
      if (answers(reply, inquiry))
        return true;
    }
    error = "no answer";
    return false;
  }
};

// VISCA bare on a serial line. Replies come in order; a command's completion
// that arrives while an inquiry waits is passed over.
class SerialLink : public Link {
  PhSerialServer *_server = nullptr;
  PhSerialServer::Subscription _subscription = 0;
  std::string _path;
  std::mutex _mutex;
  std::condition_variable _arrived;
  std::string _bytes;
  std::deque<std::string> _packets;

  void receive(const std::string &chunk) {
    {
      std::lock_guard lock(_mutex);
      _bytes += chunk;
      for (size_t end; (end = _bytes.find('\xFF')) != std::string::npos;) {
        _packets.push_back(_bytes.substr(0, end + 1));
        _bytes.erase(0, end + 1);
      }
    }
    _arrived.notify_all();
  }

public:
  ~SerialLink() override {
    if (_server && _subscription)
      _server->unsubscribe(_subscription);
  }

  bool open(PhSerialServer *server, const std::string &path, int baud,
            std::string &why) {
    if (path.empty()) {
      why = "No serial port: Serial Port names the line the camera is on";
      return false;
    }
    _server = server;
    if (!_server) {
      why = "No serial ports";
      return false;
    }
    PhSerialConfig config;
    config.baud = baud;
    _path = path;
    _subscription = _server->subscribe(
        path, config, [this](const std::string &chunk) { receive(chunk); });
    if (!_subscription) {
      why = std::format("Cannot open serial port {}", path);
      return false;
    }
    return true;
  }

  bool exchange(const std::string &packet, bool inquiry, PhViscaReply &reply,
                std::string &error) override {
    {
      std::lock_guard lock(_mutex);
      _packets.clear();
    }
    if (!_server->send(_path, packet)) {
      error = "cannot send";
      return false;
    }
    std::unique_lock lock(_mutex);
    const auto until = Clock::now() + kAnswerWait;
    while (true) {
      while (!_packets.empty()) {
        reply = phViscaReadReply(_packets.front());
        _packets.pop_front();
        if (answers(reply, inquiry))
          return true;
      }
      if (_arrived.wait_until(lock, until) == std::cv_status::timeout &&
          _packets.empty()) {
        error = "no answer";
        return false;
      }
    }
  }
};

} // namespace

struct PhViscaCameraResource::Settings {
  PhViscaTransport transport = PhViscaTransport::Network;
  std::string host = "192.168.0.100";
  int port = kPhViscaPort;
  std::string serialPort;
  int baud = 9600;
  int address = 1;
  double panUnitsPerDegree = 51.2;
  double tiltUnitsPerDegree = 51.2;
  int zoomWide = 0;
  int zoomTele = 0x4000;
  int focusNear = 0xF000;
  int focusFar = 0x1000;
  int irisClosed = 0;
  int irisOpen = 0x19;
};

namespace {

class ViscaCamera : public PhPtzCamera {
  PhViscaCameraResource::Settings _settings;
  std::unique_ptr<Link> _link;
  std::string _source;
  int _address = 1;
  // Where it was last heard to be: the other half of a pan or tilt alone.
  double _pan = 0.0;
  double _tilt = 0.0;
  int _round = 0;

  int32_t panUnits(double degrees) const {
    return static_cast<int32_t>(
        std::lround(degrees * _settings.panUnitsPerDegree));
  }
  int32_t tiltUnits(double degrees) const {
    return static_cast<int32_t>(
        std::lround(degrees * _settings.tiltUnitsPerDegree));
  }

  bool send(const std::string &packet, std::string &error) {
    PhViscaReply reply;
    if (!_link->exchange(packet, false, reply, error))
      return false;
    if (reply.kind == PhViscaReply::Kind::Error)
      error = phViscaErrorText(reply.error);
    // A head that refuses one command is still a head that answers.
    return true;
  }

  // The answer to an inquiry, or nothing.
  std::optional<std::string> ask(const std::string &packet,
                                 std::string &error) {
    PhViscaReply reply;
    if (!_link->exchange(packet, true, reply, error))
      return std::nullopt;
    if (reply.kind != PhViscaReply::Kind::Answer) {
      error = phViscaErrorText(reply.error);
      return std::nullopt;
    }
    return reply.data;
  }

public:
  ViscaCamera(PhViscaCameraResource::Settings settings,
              std::unique_ptr<Link> link, std::string source)
      : _settings(std::move(settings)), _link(std::move(link)),
        _source(std::move(source)) {
    _address = _settings.transport == PhViscaTransport::Network
                   ? 1
                   : std::clamp(_settings.address, 1, 7);
  }

  const std::string &source() const override { return _source; }

  bool apply(const PhPtzCommand &command, std::string &error) override {
    if (command.pan || command.tilt) {
      const double pan = command.pan.value_or(_pan);
      const double tilt = command.tilt.value_or(_tilt);
      if (!send(PhVisca::absolutePosition(_address, kFastestPan, kFastestTilt,
                                          panUnits(pan), tiltUnits(tilt)),
                 error))
        return false;
    }
    if (command.panSpeed || command.tiltSpeed) {
      const double pan = command.panSpeed.value_or(0.0);
      const double tilt = command.tiltSpeed.value_or(0.0);
      // Which way, in the head's own sense of right and up.
      const double right = pan * _settings.panUnitsPerDegree;
      const double up = tilt * _settings.tiltUnitsPerDegree;
      const int panStep = std::min(phPtzSpeedStep(pan, kSpeeds, 24), kFastestPan);
      const int tiltStep =
          std::min(phPtzSpeedStep(tilt, kSpeeds, 24), kFastestTilt);
      if (!send(PhVisca::drive(_address, panStep, tiltStep,
                               panStep ? (right > 0 ? 1 : -1) : 0,
                               tiltStep ? (up > 0 ? 1 : -1) : 0),
                error))
        return false;
    }
    if (command.zoom &&
        !send(PhVisca::zoomDirect(_address, rawOf(*command.zoom,
                                                  _settings.zoomWide,
                                                  _settings.zoomTele)),
              error))
      return false;
    if (command.autoFocus &&
        !send(PhVisca::focusMode(_address, *command.autoFocus), error))
      return false;
    if (command.focus &&
        !send(PhVisca::focusDirect(_address, rawOf(*command.focus,
                                                   _settings.focusNear,
                                                   _settings.focusFar)),
              error))
      return false;
    if (command.iris &&
        !send(PhVisca::irisDirect(_address, rawOf(*command.iris,
                                                  _settings.irisClosed,
                                                  _settings.irisOpen)),
              error))
      return false;
    return true;
  }

  bool read(PhPtzReading &reading, std::string &error) override {
    const auto panTilt = ask(PhVisca::panTiltInquiry(_address), error);
    if (!panTilt || panTilt->size() < 8) {
      if (error.empty())
        error = "a short answer";
      return false;
    }
    const int32_t pan = phViscaSigned(phViscaFromNibbles(*panTilt, 0, 4), 16);
    const int32_t tilt = phViscaSigned(phViscaFromNibbles(*panTilt, 4, 4), 16);
    if (_settings.panUnitsPerDegree != 0.0)
      reading.pan = _pan = pan / _settings.panUnitsPerDegree;
    if (_settings.tiltUnitsPerDegree != 0.0)
      reading.tilt = _tilt = tilt / _settings.tiltUnitsPerDegree;

    std::string ignored;
    if (auto zoom = ask(PhVisca::zoomInquiry(_address), ignored))
      reading.zoom = ringOf(phViscaFromNibbles(*zoom, 0, 4),
                            _settings.zoomWide, _settings.zoomTele);
    if (auto focus = ask(PhVisca::focusInquiry(_address), ignored))
      reading.focus = ringOf(phViscaFromNibbles(*focus, 0, 4),
                             _settings.focusNear, _settings.focusFar);
    // What turns by hand rarely: asked one round in five.
    if (_round++ % 5 == 0) {
      if (auto iris = ask(PhVisca::irisInquiry(_address), ignored))
        reading.iris = ringOf(phViscaFromNibbles(*iris, 0, 4),
                              _settings.irisClosed, _settings.irisOpen);
      if (auto mode = ask(PhVisca::focusModeInquiry(_address), ignored);
          mode && !mode->empty())
        reading.autoFocus = static_cast<uint8_t>((*mode)[0]) == 0x02;
    }
    return true;
  }
};

} // namespace

struct PhViscaCameraResource::Impl {
  mutable std::mutex mutex;
  Settings settings;
  PhSerialServer *injectedSerial = nullptr;
};

PhViscaCameraResource::PhViscaCameraResource()
    : _impl(std::make_unique<Impl>()) {}

PhViscaCameraResource::~PhViscaCameraResource() { stopCamera(); }

std::unique_ptr<PhPtzCamera>
PhViscaCameraResource::openCamera(std::string &why) {
  Settings settings;
  PhSerialServer *serial;
  {
    std::lock_guard lock(_impl->mutex);
    settings = _impl->settings;
    serial = _impl->injectedSerial;
  }
  if (settings.transport == PhViscaTransport::Serial) {
    auto link = std::make_unique<SerialLink>();
    if (!serial)
      serial = PhEngine::getInstance().getSubsystem<PhSerialServer>();
    if (!link->open(serial, settings.serialPort, settings.baud, why))
      return nullptr;
    const std::string source =
        std::format("VISCA on {} (camera {})", settings.serialPort,
                    std::clamp(settings.address, 1, 7));
    return std::make_unique<ViscaCamera>(settings, std::move(link), source);
  }
  auto link = std::make_unique<NetworkLink>();
  if (!link->open(settings.host, settings.port, why))
    return nullptr;
  const std::string source =
      std::format("VISCA at {}:{}", settings.host, settings.port);
  return std::make_unique<ViscaCamera>(settings, std::move(link), source);
}

void PhViscaCameraResource::setSerialServer(PhSerialServer *server) {
  std::lock_guard lock(_impl->mutex);
  _impl->injectedSerial = server;
}

// Every setting is read when the link opens: a change opens it again.
#define PH_VISCA_SETTING(Type, Get, Set, field, property)                      \
  Type PhViscaCameraResource::Get() const {                                    \
    std::lock_guard lock(_impl->mutex);                                        \
    return _impl->settings.field;                                              \
  }                                                                            \
  void PhViscaCameraResource::Set(Type value) {                                \
    {                                                                          \
      std::lock_guard lock(_impl->mutex);                                      \
      if (_impl->settings.field == value)                                      \
        return;                                                                \
      _impl->settings.field = value;                                           \
    }                                                                          \
    restartCamera();                                                           \
    notifyPropertyChanged(property);                                           \
  }
PH_VISCA_SETTING(PhViscaTransport, getTransport, setTransport, transport,
                 "transport")
PH_VISCA_SETTING(int, getPort, setPort, port, "port")
PH_VISCA_SETTING(int, getBaud, setBaud, baud, "baud")
PH_VISCA_SETTING(int, getAddress, setAddress, address, "address")
PH_VISCA_SETTING(double, getPanUnitsPerDegree, setPanUnitsPerDegree,
                 panUnitsPerDegree, "panUnitsPerDegree")
PH_VISCA_SETTING(double, getTiltUnitsPerDegree, setTiltUnitsPerDegree,
                 tiltUnitsPerDegree, "tiltUnitsPerDegree")
PH_VISCA_SETTING(int, getZoomWide, setZoomWide, zoomWide, "zoomWide")
PH_VISCA_SETTING(int, getZoomTele, setZoomTele, zoomTele, "zoomTele")
PH_VISCA_SETTING(int, getFocusNear, setFocusNear, focusNear, "focusNear")
PH_VISCA_SETTING(int, getFocusFar, setFocusFar, focusFar, "focusFar")
PH_VISCA_SETTING(int, getIrisClosed, setIrisClosed, irisClosed, "irisClosed")
PH_VISCA_SETTING(int, getIrisOpen, setIrisOpen, irisOpen, "irisOpen")
#undef PH_VISCA_SETTING

// The strings are returned by reference, so they are read without the lock:
// only the asset's own thread writes them.
const std::string &PhViscaCameraResource::getHost() const {
  return _impl->settings.host;
}
void PhViscaCameraResource::setHost(const std::string &host) {
  {
    std::lock_guard lock(_impl->mutex);
    if (_impl->settings.host == host)
      return;
    _impl->settings.host = host;
  }
  restartCamera();
  notifyPropertyChanged("host");
}
const std::string &PhViscaCameraResource::getSerialPort() const {
  return _impl->settings.serialPort;
}
void PhViscaCameraResource::setSerialPort(const std::string &path) {
  {
    std::lock_guard lock(_impl->mutex);
    if (_impl->settings.serialPort == path)
      return;
    _impl->settings.serialPort = path;
  }
  restartCamera();
  notifyPropertyChanged("serialPort");
}

PH_REGISTRATION {
  PhEnum<PhViscaTransport>("ViscaTransport")
      .module("VISCA")
      .value("Network", PhViscaTransport::Network)
      .value("Serial", PhViscaTransport::Serial);

  using R = PhViscaCameraResource;
  PhType<R>("ViscaCameraResource")
      .module("VISCA")
      .constructor<>()
      .base_class<PhPtzCameraResource>()
      .type_meta(PhMeta::Category, "Device")
      .type_meta(PhMeta::AssetIcon, "camera")
      .type_meta("label", std::string("VISCA Camera"))
      .property("transport", &R::getTransport, &R::setTransport)
      .meta(PhMeta::Description,
            "VISCA over IP (UDP, Sony's header), or bare on a serial line.")
      .property(
          "host", [](const R &r) { return r.getHost(); },
          [](R &r, const std::string &v) { r.setHost(v); })
      .meta(PhMeta::EditorVisibleWhen, "transport")
      .meta(PhMeta::EditorVisibleEquals, kNetworkTransport)
      .meta(PhMeta::Description, "The camera's address or name.")
      .property("port", &R::getPort, &R::setPort)
      .meta(PhMeta::Min, 1)
      .meta(PhMeta::Max, 65535)
      .meta(PhMeta::EditorVisibleWhen, "transport")
      .meta(PhMeta::EditorVisibleEquals, kNetworkTransport)
      .meta(PhMeta::Description, "The camera's VISCA over IP port: 52381.")
      .property(
          "serialPort", [](const R &r) { return r.getSerialPort(); },
          [](R &r, const std::string &v) { r.setSerialPort(v); })
      .meta(PhMeta::Widget, "serialPort")
      .meta(PhMeta::EditorVisibleWhen, "transport")
      .meta(PhMeta::EditorVisibleEquals, kSerialTransport)
      .meta(PhMeta::Description, "The serial port the camera is on.")
      .property("baud", &R::getBaud, &R::setBaud)
      .meta(PhMeta::EditorVisibleWhen, "transport")
      .meta(PhMeta::EditorVisibleEquals, kSerialTransport)
      .meta(PhMeta::Description, "The line's speed: 9600 for most cameras.")
      .property("address", &R::getAddress, &R::setAddress)
      .meta(PhMeta::Min, 1)
      .meta(PhMeta::Max, 7)
      .meta(PhMeta::EditorVisibleWhen, "transport")
      .meta(PhMeta::EditorVisibleEquals, kSerialTransport)
      .meta(PhMeta::Description,
            "The camera's address on the line, 1 to 7 in a daisy chain.")
      .property("panUnitsPerDegree", &R::getPanUnitsPerDegree,
                &R::setPanUnitsPerDegree)
      .meta(PhMeta::Description,
            "Pan position units in a degree: 51.2 for a BRC-X400. Negative "
            "if the head counts the other way.")
      .property("tiltUnitsPerDegree", &R::getTiltUnitsPerDegree,
                &R::setTiltUnitsPerDegree)
      .meta(PhMeta::Description,
            "Tilt position units in a degree: 51.2 for a BRC-X400. Negative "
            "if the head counts the other way.")
      .property("zoomWide", &R::getZoomWide, &R::setZoomWide)
      .meta(PhMeta::Description, "The zoom position at the wide end: 0.")
      .property("zoomTele", &R::getZoomTele, &R::setZoomTele)
      .meta(PhMeta::Description,
            "The zoom position at the long end: 4000h (16384) for a BRC-X400's "
            "optical zoom.")
      .property("focusNear", &R::getFocusNear, &R::setFocusNear)
      .meta(PhMeta::Description,
            "The focus position at the near end: F000h (61440).")
      .property("focusFar", &R::getFocusFar, &R::setFocusFar)
      .meta(PhMeta::Description,
            "The focus position at infinity: 1000h (4096).")
      .property("irisClosed", &R::getIrisClosed, &R::setIrisClosed)
      .meta(PhMeta::Description, "The iris position closed: 0.")
      .property("irisOpen", &R::getIrisOpen, &R::setIrisOpen)
      .meta(PhMeta::Description,
            "The iris position fully open: 19h (25) for a BRC-X400 (F2.0).");
}
