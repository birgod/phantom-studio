#include "PhFreeDReceiverResource.hpp"

#include <PhEngine.hpp>
#include <core/PhArrivalClock.hpp>
#include <core/PhFrameStamp.hpp>
#include <core/PhLog.hpp>
#include <network/PhNetworkServer.hpp>
#include <reflection/PhReflection.hpp>
#include <serial/PhSerialServer.hpp>
#include "PhFreeD.hpp"

#include <algorithm>
#include <atomic>
#include <format>
#include <mutex>
#include <set>
#include <thread>

namespace {

constexpr int kDefaultPort = kPhFreeDDefaultPort;
constexpr int kSerialTransport = static_cast<int>(PhFreeDTransport::Serial);
constexpr int kNetworkTransport = static_cast<int>(PhFreeDTransport::Network);
constexpr int kAnyCamera = 255;
constexpr int kMost24 = 0xFFFFFF;
constexpr int kMost16 = 0xFFFF;
constexpr int64_t kQuietNs = 2'000'000'000;
// Long enough to look a good second back at the field rate.
constexpr size_t kHistory = 256;

float ringAt(int raw, int low, int high) {
  if (low == high)
    return 0.0f;
  return std::clamp(static_cast<float>(raw - low) /
                        static_cast<float>(high - low),
                    0.0f, 1.0f);
}

std::string camerasText(const std::set<int> &cameras, int following) {
  std::string text;
  for (const int camera : cameras)
    if (camera != following)
      text += (text.empty() ? "" : ", ") + std::to_string(camera);
  return text;
}

} // namespace

struct PhFreeDReceiverResource::Impl {
  PhFreeDReceiverResource *owner = nullptr;
  PhFreeDTransport transport = PhFreeDTransport::Network;
  int port = kDefaultPort;
  std::string serialPort;
  std::atomic<int> cameraId{kAnyCamera};
  std::atomic<int> zoomWide{0};
  std::atomic<int> zoomTele{kMost24};
  std::atomic<int> focusNear{0};
  std::atomic<int> focusFar{kMost24};
  std::atomic<bool> irisInSpare{false};
  std::atomic<int> irisOpen{0};
  std::atomic<int> irisClosed{kMost16};
  PhNetworkServer *injected = nullptr;
  PhSerialServer *injectedSerial = nullptr;
  std::shared_ptr<PhPoseSensor> pose =
      std::make_shared<PhPoseSensor>("Pose", kHistory);
  std::shared_ptr<PhLensEncoderSensor> lens =
      std::make_shared<PhLensEncoderSensor>("Lens", kHistory);

  std::atomic<int> rawZoom{0};
  std::atomic<int> rawFocus{0};
  std::atomic<int> rawSpare{0};
  std::atomic<int64_t> lastPacketNs{0};
  // The same moment on the device's clock, for its silence.
  std::atomic<PhDeviceResource::Clock::rep> lastHeard{0};

  std::mutex mutex; // the stream's state below
  PhArrivalClock clock;
  PhFreeDStream line; // the serial line's bytes between chunks
  int following = -1;
  std::set<int> heard;
  uint64_t sequence = 0;
  int rejected = 0;
  bool warned = false;

  PhNetworkServer *server = nullptr;
  PhNetworkServer::UdpSubscription subscription = 0;
  PhSerialServer *serial = nullptr;
  PhSerialServer::Subscription serialSubscription = 0;

  void forgetStream() {
    std::lock_guard lock(mutex);
    clock.reset();
    line.reset();
    following = -1;
    heard.clear();
    rejected = 0;
    sequence = 0;
  }

  // Where it listens, for the status.
  std::string where() const {
    return transport == PhFreeDTransport::Serial
               ? std::format("serial port {}", serialPort)
               : std::format("UDP port {}", port);
  }

  void receive(const std::string &data) {
    const int64_t now = PhFrameStamp::now();
    std::lock_guard lock(mutex);
    int bad = 0;
    std::vector<PhFreeDPacket> packets;
    if (transport == PhFreeDTransport::Serial) {
      const int before = line.rejected();
      packets = line.feed(data);
      bad = line.rejected() - before;
    } else {
      packets = phFreeDDecode(data, &bad);
    }
    if (bad > 0) {
      rejected += bad;
      if (!warned) {
        warned = true;
        PH_LOG_WARN("FreeD: a message on {} failed its checksum", where());
      }
    }
    const int wanted = cameraId;
    for (const auto &packet : packets) {
      heard.insert(packet.camera);
      if (wanted != kAnyCamera ? packet.camera != wanted
                               : following >= 0 && packet.camera != following)
        continue;
      following = packet.camera;
      publish(packet, clock.note(now));
    }
    if (!packets.empty()) {
      lastPacketNs = now;
      lastHeard = PhDeviceResource::Clock::now().time_since_epoch().count();
    }
  }

  void publish(const PhFreeDPacket &packet, int64_t timeNs) {
    rawZoom = static_cast<int>(packet.zoom);
    rawFocus = static_cast<int>(packet.focus);
    rawSpare = packet.spare;

    PhSensorStamp stamp;
    stamp.sequence = ++sequence;
    stamp.hostTimeNs = timeNs;

    PhPoseFrame where;
    where.stamp = stamp;
    where.position = phFreeDPosition(packet);
    where.rotation = phFreeDRotation(packet);
    pose->publish(std::move(where));

    PhLensEncoderFrame rings;
    rings.stamp = stamp;
    rings.zoom = ringAt(rawZoom, zoomWide, zoomTele);
    rings.focus = ringAt(rawFocus, focusNear, focusFar);
    rings.hasIris = irisInSpare;
    if (rings.hasIris)
      rings.iris = ringAt(rawSpare, irisOpen, irisClosed);
    lens->publish(std::move(rings));
  }

  std::string describe() {
    const int64_t last = lastPacketNs;
    std::lock_guard lock(mutex);
    std::string text;
    if (last == 0)
      text = std::format("Listening on {}; nothing heard yet.", where());
    else if (PhFrameStamp::now() - last >= kQuietNs)
      text =
          std::format("Listening on {}; the camera has gone quiet.", where());
    else if (following < 0)
      text = std::format("On {}: camera {} is not among those heard ({}).",
                         where(), cameraId.load(), camerasText(heard, -1));
    else
      text = std::format("Receiving camera {} on {} at {:.1f} Hz.", following,
                         where(), clock.rateHz());
    if (const std::string others = camerasText(heard, following);
        following >= 0 && !others.empty())
      text += std::format(" Also heard {}: Camera Id chooses.", others);
    if (rejected > 0)
      text += std::format(" {} failed the checksum.", rejected);
    return text;
  }

  // Listening, or why not in `why`; a step of the person's is said on the
  // status, with `why` empty.
  bool listenToNetwork(std::string &why) {
    server = injected
                 ? injected
                 : PhEngine::getInstance().findSubsystem<PhNetworkServer>();
    if (!server) {
      why = "No network.";
      return false;
    }
    subscription = server->subscribeUdp(
        static_cast<uint16_t>(port),
        [this](const std::string &data, const PhEndpoint &) { receive(data); });
    if (!subscription) {
      why = std::format("Cannot listen on UDP port {}: another program may "
                        "hold it.",
                        port);
      return false;
    }
    return true;
  }

  bool listenToSerial(std::string &why) {
    if (serialPort.empty()) {
      owner->status().info("Choose the serial port the head is on.");
      return false;
    }
    serial = injectedSerial
                 ? injectedSerial
                 : PhEngine::getInstance().findSubsystem<PhSerialServer>();
    if (!serial) {
      why = "No serial ports.";
      return false;
    }
    serialSubscription =
        serial->subscribe(serialPort, phFreeDSerialLine(),
                          [this](const std::string &chunk) { receive(chunk); });
    if (!serialSubscription) {
      why = std::format("Cannot open serial port {}: it may not be there, or "
                        "be open at another speed.",
                        serialPort);
      return false;
    }
    return true;
  }

  bool start(std::string &why) {
    forgetStream();
    lastPacketNs = 0;
    lastHeard = 0;
    std::lock_guard lock(mutex);
    return transport == PhFreeDTransport::Serial ? listenToSerial(why)
                                                 : listenToNetwork(why);
  }

  void stop() {
    if (server && subscription)
      server->unsubscribeUdp(subscription);
    if (serial && serialSubscription)
      serial->unsubscribe(serialSubscription);
    server = nullptr;
    subscription = 0;
    serial = nullptr;
    serialSubscription = 0;
  }
};

namespace {

using Clock = PhDeviceResource::Clock;

// Listening: packets arrive on the network's or the serial port's thread, and
// a turn here, four times a second, says what is being heard.
class ReceiverDriver final : public PhDeviceResource::Driver {
public:
  ReceiverDriver(PhFreeDReceiverResource::Impl &impl, PhStatus &status)
      : _impl(impl), _status(status) {}
  ~ReceiverDriver() override { _impl.stop(); }

  Clock::time_point lastHeard() const override {
    const auto heard = _impl.lastHeard.load();
    return heard ? Clock::time_point(Clock::duration(heard))
                 : Clock::time_point{};
  }
  std::string describe() const override {
    std::lock_guard lock(_impl.mutex);
    return _impl.where();
  }

  bool pump(std::chrono::milliseconds) override {
    std::this_thread::sleep_for(std::chrono::milliseconds(250));
    const int64_t last = _impl.lastPacketNs;
    const int64_t now = PhFrameStamp::now();
    const bool heard = last != 0 && now - last < kQuietNs;
    if (heard)
      _status.ok(_impl.describe());
    else if (_wasHeard) {
      // Whoever comes back is free to be someone else, and the gap is not the
      // rhythm.
      std::lock_guard lock(_impl.mutex);
      _impl.following = -1;
      _impl.clock.reset();
    }
    _wasHeard = heard;
    // A camera switched off stops being mentioned.
    if (now - _lastCleared >= kQuietNs) {
      _lastCleared = now;
      std::lock_guard lock(_impl.mutex);
      _impl.heard.clear();
      if (_impl.following >= 0)
        _impl.heard.insert(_impl.following);
    }
    return true;
  }

private:
  PhFreeDReceiverResource::Impl &_impl;
  PhStatus &_status;
  bool _wasHeard = false;
  int64_t _lastCleared = PhFrameStamp::now();
};

} // namespace

PhFreeDReceiverResource::PhFreeDReceiverResource()
    : _impl(std::make_shared<Impl>()) {
  _impl->owner = this;
  setSensors({_impl->pose, _impl->lens});
  _impl->pose->setToDevice(phSensorOpticalToScene());
}

PhFreeDReceiverResource::~PhFreeDReceiverResource() { stopDriver(); }

std::unique_ptr<PhDeviceResource::Driver>
PhFreeDReceiverResource::openDriver(std::string &why) {
  if (!_impl->start(why))
    return nullptr;
  return std::make_unique<ReceiverDriver>(*_impl, status());
}

std::chrono::milliseconds PhFreeDReceiverResource::silenceTimeout() const {
  return std::chrono::milliseconds(kQuietNs / 1'000'000);
}

// The listener reads these under the stream's lock, on its own thread.
PhFreeDTransport PhFreeDReceiverResource::getTransport() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->transport;
}
void PhFreeDReceiverResource::setTransport(PhFreeDTransport transport) {
  {
    std::lock_guard lock(_impl->mutex);
    if (_impl->transport == transport)
      return;
    _impl->transport = transport;
  }
  restartDriver();
  notifyPropertyChanged("transport");
}

int PhFreeDReceiverResource::getPort() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->port;
}
void PhFreeDReceiverResource::setPort(int port) {
  {
    std::lock_guard lock(_impl->mutex);
    if (_impl->port == port)
      return;
    _impl->port = port;
  }
  restartDriver();
  notifyPropertyChanged("port");
}

std::string PhFreeDReceiverResource::getSerialPort() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->serialPort;
}
void PhFreeDReceiverResource::setSerialPort(const std::string &path) {
  {
    std::lock_guard lock(_impl->mutex);
    if (_impl->serialPort == path)
      return;
    _impl->serialPort = path;
  }
  restartDriver();
  notifyPropertyChanged("serialPort");
}

int PhFreeDReceiverResource::getCameraId() const { return _impl->cameraId; }
void PhFreeDReceiverResource::setCameraId(int id) {
  id = std::clamp(id, 0, kAnyCamera);
  if (_impl->cameraId == id)
    return;
  _impl->cameraId = id;
  _impl->forgetStream();
  notifyPropertyChanged("cameraId");
}

#define PH_FREED_RAW(Get, Set, member, property, most)                         \
  int PhFreeDReceiverResource::Get() const { return _impl->member; }           \
  void PhFreeDReceiverResource::Set(int raw) {                                 \
    raw = std::clamp(raw, 0, most);                                            \
    if (_impl->member == raw)                                                  \
      return;                                                                  \
    _impl->member = raw;                                                       \
    notifyPropertyChanged(property);                                           \
  }
PH_FREED_RAW(getZoomWide, setZoomWide, zoomWide, "zoomWide", kMost24)
PH_FREED_RAW(getZoomTele, setZoomTele, zoomTele, "zoomTele", kMost24)
PH_FREED_RAW(getFocusNear, setFocusNear, focusNear, "focusNear", kMost24)
PH_FREED_RAW(getFocusFar, setFocusFar, focusFar, "focusFar", kMost24)
PH_FREED_RAW(getIrisOpen, setIrisOpen, irisOpen, "irisOpen", kMost16)
PH_FREED_RAW(getIrisClosed, setIrisClosed, irisClosed, "irisClosed", kMost16)
#undef PH_FREED_RAW

bool PhFreeDReceiverResource::getIrisInSpare() const {
  return _impl->irisInSpare;
}
void PhFreeDReceiverResource::setIrisInSpare(bool inSpare) {
  if (_impl->irisInSpare == inSpare)
    return;
  _impl->irisInSpare = inSpare;
  notifyPropertyChanged("irisInSpare");
}

int PhFreeDReceiverResource::getRawZoom() const { return _impl->rawZoom; }
int PhFreeDReceiverResource::getRawFocus() const { return _impl->rawFocus; }
int PhFreeDReceiverResource::getRawSpare() const { return _impl->rawSpare; }

void PhFreeDReceiverResource::markZoomWide() { setZoomWide(_impl->rawZoom); }
void PhFreeDReceiverResource::markZoomTele() { setZoomTele(_impl->rawZoom); }
void PhFreeDReceiverResource::markFocusNear() { setFocusNear(_impl->rawFocus); }
void PhFreeDReceiverResource::markFocusFar() { setFocusFar(_impl->rawFocus); }

void PhFreeDReceiverResource::setNetworkServer(PhNetworkServer *server) {
  _impl->injected = server;
}

void PhFreeDReceiverResource::setSerialServer(PhSerialServer *server) {
  _impl->injectedSerial = server;
}

PH_REGISTRATION {
  PhEnum<PhFreeDTransport>("FreeDTransport")
      .module("FreeD")
      .value("Network", PhFreeDTransport::Network)
      .value("Serial", PhFreeDTransport::Serial);

  PhType<PhFreeDReceiverResource>("FreeDReceiverResource")
      .module("FreeD")
      .constructor<>()
      .base_class<PhDeviceResource>()
      .type_meta(PhMeta::Category, "Device")
      .type_meta(PhMeta::AssetIcon, "target")
      .type_meta("label", std::string("FreeD Receiver"))
      .property("transport", &PhFreeDReceiverResource::getTransport,
                &PhFreeDReceiverResource::setTransport)
      .meta(PhMeta::Description,
            "UDP, or the serial line (RS-422, 38400 baud 8O1) a head sends "
            "on.")
      .property("port", &PhFreeDReceiverResource::getPort,
                &PhFreeDReceiverResource::setPort)
      .meta(PhMeta::EditorVisibleWhen, "transport")
      .meta(PhMeta::EditorVisibleEquals, kNetworkTransport)
      .meta(PhMeta::Description, "The UDP port the camera tracker sends to.")
      .property(
          "serialPort",
          [](const PhFreeDReceiverResource &r) { return r.getSerialPort(); },
          [](PhFreeDReceiverResource &r, const std::string &v) {
            r.setSerialPort(v);
          })
      .meta(PhMeta::Widget, "serialPort")
      .meta(PhMeta::EditorVisibleWhen, "transport")
      .meta(PhMeta::EditorVisibleEquals, kSerialTransport)
      .meta(PhMeta::Description,
            "The serial port the head is on (COM3, /dev/ttyUSB0), through an "
            "RS-422 adapter.")
      .property("cameraId", &PhFreeDReceiverResource::getCameraId,
                &PhFreeDReceiverResource::setCameraId)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, kAnyCamera)
      .meta(PhMeta::Description,
            "Which camera on the port to follow. 255: the first heard.")
      .property("zoomWide", &PhFreeDReceiverResource::getZoomWide,
                &PhFreeDReceiverResource::setZoomWide)
      .meta(PhMeta::Description,
            "The encoder's value at the wide end of the zoom ring: ring "
            "position 0 in a Lens asset.")
      .property("zoomTele", &PhFreeDReceiverResource::getZoomTele,
                &PhFreeDReceiverResource::setZoomTele)
      .meta(PhMeta::Description,
            "The encoder's value at the long end of the zoom ring: position "
            "1.")
      .property("focusNear", &PhFreeDReceiverResource::getFocusNear,
                &PhFreeDReceiverResource::setFocusNear)
      .meta(PhMeta::Description,
            "The encoder's value at the near end of the focus ring: position "
            "0.")
      .property("focusFar", &PhFreeDReceiverResource::getFocusFar,
                &PhFreeDReceiverResource::setFocusFar)
      .meta(PhMeta::Description,
            "The encoder's value at the far end of the focus ring: position "
            "1.")
      .property("irisInSpare", &PhFreeDReceiverResource::getIrisInSpare,
                &PhFreeDReceiverResource::setIrisInSpare)
      .meta(PhMeta::Description,
            "Whether the message's spare field carries the iris. FreeD itself "
            "leaves it to the sender.")
      .property("irisOpen", &PhFreeDReceiverResource::getIrisOpen,
                &PhFreeDReceiverResource::setIrisOpen)
      .meta(PhMeta::EditorVisibleWhen, "irisInSpare")
      .meta(PhMeta::Description, "The spare field's value with the iris open.")
      .property("irisClosed", &PhFreeDReceiverResource::getIrisClosed,
                &PhFreeDReceiverResource::setIrisClosed)
      .meta(PhMeta::EditorVisibleWhen, "irisInSpare")
      .meta(PhMeta::Description,
            "The spare field's value with the iris closed.")
      .readonly_property("rawZoom", &PhFreeDReceiverResource::getRawZoom)
      .meta(PhMeta::Transient, true)
      .readonly_property("rawFocus", &PhFreeDReceiverResource::getRawFocus)
      .meta(PhMeta::Transient, true)
      .readonly_property("rawSpare", &PhFreeDReceiverResource::getRawSpare)
      .meta(PhMeta::Transient, true)
      .method("markZoomWide", &PhFreeDReceiverResource::markZoomWide)
      .meta(PhMeta::AssetAction, "Zoom Is Wide")
      .meta(PhMeta::Description,
            "With the zoom ring all the way wide: makes this position 0.")
      .method("markZoomTele", &PhFreeDReceiverResource::markZoomTele)
      .meta(PhMeta::AssetAction, "Zoom Is Long")
      .meta(PhMeta::Description,
            "With the zoom ring all the way long: makes this position 1.")
      .method("markFocusNear", &PhFreeDReceiverResource::markFocusNear)
      .meta(PhMeta::AssetAction, "Focus Is Near")
      .meta(PhMeta::Description,
            "With the focus ring at its near end: makes this position 0.")
      .method("markFocusFar", &PhFreeDReceiverResource::markFocusFar)
      .meta(PhMeta::AssetAction, "Focus Is Far")
      .meta(PhMeta::Description,
            "With the focus ring at its far end: makes this position 1.");
}
