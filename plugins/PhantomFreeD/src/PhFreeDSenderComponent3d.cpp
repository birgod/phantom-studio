#include "PhFreeDSenderComponent3d.hpp"

#include <PhEngine.hpp>
#include <core/PhFrameStamp.hpp>
#include <core/PhLog.hpp>
#include <network/PhIpAddress.hpp>
#include <network/PhUdpSocket.hpp>
#include <reflection/PhReflection.hpp>
#include <scene/3d/PhNode3d.hpp>
#include <scene/3d/components/PhCameraComponent3d.hpp>
#include <serial/PhSerialServer.hpp>
#include "PhFreeD.hpp"

#include <algorithm>
#include <cmath>
#include <condition_variable>
#include <format>
#include <functional>
#include <mutex>
#include <optional>
#include <set>
#include <stop_token>
#include <thread>

namespace {

constexpr int kMost24 = 0xFFFFFF;
constexpr int kMost16 = 0xFFFF;
constexpr int kAnyCamera = 255;
constexpr int kSerialTransport = static_cast<int>(PhFreeDTransport::Serial);
constexpr int kNetworkTransport = static_cast<int>(PhFreeDTransport::Network);

std::mutex gLiveMutex;
std::set<PhFreeDSenderComponent3d *> gLive;

uint32_t rawAt(float ring, int low, int high) {
  const double at = static_cast<double>(low) +
                    static_cast<double>(std::clamp(ring, 0.0f, 1.0f)) *
                        static_cast<double>(high - low);
  return static_cast<uint32_t>(std::lround(at));
}

// Where a message goes: what the worker opens.
struct Link {
  PhFreeDTransport transport = PhFreeDTransport::Network;
  std::string host = "127.0.0.1";
  int port = kPhFreeDDefaultPort;
  std::string serialPort;

  std::string where() const {
    return transport == PhFreeDTransport::Serial
               ? std::format("serial port {}", serialPort)
               : std::format("{}:{}", host, port);
  }
};

} // namespace

struct PhFreeDSenderComponent3d::Impl {
  // Set and read on the scene's thread.
  int cameraId = 1;
  PhRef<PhNode3d> origin;
  int zoomWide = 0;
  int zoomTele = kMost24;
  int focusNear = 0;
  int focusFar = kMost24;
  bool irisInSpare = false;
  int irisOpen = 0;
  int irisClosed = kMost16;
  double lastPan = 0.0;
  PhSerialServer *injectedSerial = nullptr;

  // Shared with the worker.
  std::mutex mutex;
  std::condition_variable_any wake;
  Link link;
  uint64_t linkVersion = 1;
  std::optional<std::string> pending;
  std::jthread worker;
  PhStatus status;
  void report(PhDiagnostic diagnostic) { status.report(std::move(diagnostic)); }

  // The worker's own.
  struct Open {
    uint64_t version = 0;
    bool ready = false;
    PhUdpSocket socket;
    PhEndpoint target;
    PhSerialServer *serial = nullptr;
    PhSerialServer::Subscription subscription = 0;
    std::string serialPath;
    std::string where;
    // Messages sent in the last second, for the rate.
    int64_t windowStart = 0;
    int inWindow = 0;
    double rateHz = 0.0;
    bool failing = false;
  };

  void closeLink(Open &open) {
    open.socket.close();
    if (open.serial && open.subscription)
      open.serial->unsubscribe(open.subscription);
    open.serial = nullptr;
    open.subscription = 0;
    open.ready = false;
  }

  void openLink(Open &open, const Link &wanted) {
    closeLink(open);
    open.where = wanted.where();
    open.rateHz = 0.0;
    open.inWindow = 0;
    open.windowStart = PhFrameStamp::now();
    open.failing = false;
    if (wanted.transport == PhFreeDTransport::Serial) {
      if (wanted.serialPort.empty()) {
        report(PhDiagnostic::info("Choose the serial port to send on."));
        return;
      }
      open.serial =
          injectedSerial
              ? injectedSerial
              : PhEngine::getInstance().findSubsystem<PhSerialServer>();
      if (!open.serial) {
        report(PhDiagnostic::error("No serial ports."));
        return;
      }
      // Held open by subscribing; nothing comes back on a FreeD line.
      open.subscription = open.serial->subscribe(
          wanted.serialPort, phFreeDSerialLine(), [](const std::string &) {});
      if (!open.subscription) {
        report(PhDiagnostic::error(
            std::format("Cannot open serial port {}: it may not be there, "
                        "or be open at another speed.",
                        wanted.serialPort)));
        PH_LOG_WARN("FreeD: cannot open serial port {}", wanted.serialPort);
        return;
      }
      open.serialPath = wanted.serialPort;
      open.ready = true;
      return;
    }
    PhIpAddress address;
    if (auto literal = PhIpAddress::fromString(wanted.host)) {
      address = *literal;
    } else {
      const auto resolved = PhIpAddress::resolve(wanted.host);
      if (resolved.empty()) {
        report(
            PhDiagnostic::error(std::format("Cannot find {}.", wanted.host)));
        return;
      }
      address = resolved.front();
    }
    if (!open.socket.open(address.family())) {
      report(PhDiagnostic::error("Cannot open a UDP socket."));
      return;
    }
    // A broadcast address is a usual place to send tracking to.
    if (address.family() == PhIpAddress::Family::IPv4)
      open.socket.setBroadcast(true);
    open.target = PhEndpoint(address, static_cast<uint16_t>(wanted.port));
    open.ready = true;
  }

  void send(Open &open, const std::string &message) {
    if (!open.ready)
      return;
    const bool sent =
        open.serial
            ? open.serial->send(open.serialPath, message)
            : open.socket.sendTo(message.data(), message.size(), open.target) ==
                  static_cast<long>(message.size());
    if (!sent) {
      if (!open.failing)
        report(
            PhDiagnostic::error(std::format("Cannot send to {}.", open.where)));
      open.failing = true;
      return;
    }
    open.failing = false;
    ++open.inWindow;
    const int64_t now = PhFrameStamp::now();
    if (now - open.windowStart >= 1'000'000'000) {
      open.rateHz = static_cast<double>(open.inWindow) * 1e9 /
                    static_cast<double>(now - open.windowStart);
      open.inWindow = 0;
      open.windowStart = now;
    }
    report(PhDiagnostic::ok(open.rateHz > 0.0
                                ? std::format("Sending to {} at {:.1f} Hz.",
                                              open.where, open.rateHz)
                                : std::format("Sending to {}.", open.where)));
  }

  void run(std::stop_token stop) {
    Open open;
    while (true) {
      std::string message;
      Link wanted;
      uint64_t version = 0;
      {
        std::unique_lock lock(mutex);
        if (!wake.wait(lock, stop, [&] { return pending.has_value(); }))
          break;
        message = std::move(*pending);
        pending.reset();
        wanted = link;
        version = linkVersion;
      }
      if (version != open.version) {
        open.version = version;
        openLink(open, wanted);
      }
      send(open, message);
    }
    closeLink(open);
  }

  void start() {
    if (worker.joinable())
      return;
    report(PhDiagnostic::info("Waiting for the first step."));
    worker = std::jthread([this](std::stop_token stop) { run(stop); });
  }

  void stop() {
    if (worker.joinable()) {
      worker.request_stop();
      worker.join();
    }
    {
      std::lock_guard lock(mutex);
      pending.reset();
      // The next worker opens afresh.
      ++linkVersion;
    }
    report(PhDiagnostic::notInUse());
  }

  void changeLink(const std::function<void(Link &)> &change) {
    std::lock_guard lock(mutex);
    change(link);
    ++linkVersion;
  }
};

PhFreeDSenderComponent3d::PhFreeDSenderComponent3d()
    : _impl(std::make_unique<Impl>()) {
  _impl->status.setOwner(this);
  std::lock_guard lock(gLiveMutex);
  gLive.insert(this);
}

PhFreeDSenderComponent3d::~PhFreeDSenderComponent3d() {
  {
    std::lock_guard lock(gLiveMutex);
    gLive.erase(this);
  }
  _impl->stop();
}

PhFreeDTransport PhFreeDSenderComponent3d::getTransport() const {
  return _impl->link.transport;
}
void PhFreeDSenderComponent3d::setTransport(PhFreeDTransport transport) {
  if (_impl->link.transport == transport)
    return;
  _impl->changeLink([&](Link &link) { link.transport = transport; });
  notifyPropertyChanged("transport");
}

const std::string &PhFreeDSenderComponent3d::getHost() const {
  return _impl->link.host;
}
void PhFreeDSenderComponent3d::setHost(const std::string &host) {
  if (_impl->link.host == host)
    return;
  _impl->changeLink([&](Link &link) { link.host = host; });
  notifyPropertyChanged("host");
}

int PhFreeDSenderComponent3d::getPort() const { return _impl->link.port; }
void PhFreeDSenderComponent3d::setPort(int port) {
  port = std::clamp(port, 1, 65535);
  if (_impl->link.port == port)
    return;
  _impl->changeLink([&](Link &link) { link.port = port; });
  notifyPropertyChanged("port");
}

const std::string &PhFreeDSenderComponent3d::getSerialPort() const {
  return _impl->link.serialPort;
}
void PhFreeDSenderComponent3d::setSerialPort(const std::string &path) {
  if (_impl->link.serialPort == path)
    return;
  _impl->changeLink([&](Link &link) { link.serialPort = path; });
  notifyPropertyChanged("serialPort");
}

int PhFreeDSenderComponent3d::getCameraId() const { return _impl->cameraId; }
void PhFreeDSenderComponent3d::setCameraId(int id) {
  // 255 is a receiver's "any", not a camera.
  id = std::clamp(id, 0, kAnyCamera - 1);
  if (_impl->cameraId == id)
    return;
  _impl->cameraId = id;
  notifyPropertyChanged("cameraId");
}

PhRef<PhNode3d> PhFreeDSenderComponent3d::getOrigin() const {
  return _impl->origin;
}
void PhFreeDSenderComponent3d::setOrigin(PhRef<PhNode3d> origin) {
  _impl->origin = std::move(origin);
  notifyPropertyChanged("origin");
}

#define PH_FREED_RAW(Get, Set, member, property, most)                         \
  int PhFreeDSenderComponent3d::Get() const { return _impl->member; }          \
  void PhFreeDSenderComponent3d::Set(int raw) {                                \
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

bool PhFreeDSenderComponent3d::getIrisInSpare() const {
  return _impl->irisInSpare;
}
void PhFreeDSenderComponent3d::setIrisInSpare(bool inSpare) {
  if (_impl->irisInSpare == inSpare)
    return;
  _impl->irisInSpare = inSpare;
  notifyPropertyChanged("irisInSpare");
}

PhDiagnostic PhFreeDSenderComponent3d::getStatus() const {
  return _impl->status.get();
}

void PhFreeDSenderComponent3d::setSerialServer(PhSerialServer *server) {
  _impl->injectedSerial = server;
}

void PhFreeDSenderComponent3d::lateUpdateContent() {
  PhNode3d *node = getNode();
  if (!node || !isEnabled() || !_impl->worker.joinable())
    return;

  PhMatrix4f pose = node->getWorldMatrix();
  if (PhNode3d *origin = _impl->origin.get();
      origin && origin->getScene() == node->getScene())
    pose = origin->getWorldMatrix().inverse() * pose;
  const PhVector3f position(pose(0, 3), pose(1, 3), pose(2, 3));
  // The turn alone: a scaled node still looks where it looks.
  PhMatrix3f turn;
  for (int column = 0; column < 3; ++column) {
    const PhVector3f axis(pose(0, column), pose(1, column), pose(2, column));
    const float length = axis.norm();
    for (int row = 0; row < 3; ++row)
      turn(row, column) = length > 0.0f ? axis[row] / length : 0.0f;
  }

  PhFreeDPacket packet;
  packet.camera = static_cast<uint8_t>(_impl->cameraId);
  phFreeDSetPose(packet, position, PhQuaternionf(turn), _impl->lastPan);
  _impl->lastPan = packet.pan;
  if (const auto *camera = node->getComponent<PhCameraComponent3d>()) {
    packet.zoom =
        rawAt(camera->getZoomInEffect(), _impl->zoomWide, _impl->zoomTele);
    packet.focus =
        rawAt(camera->getFocusInEffect(), _impl->focusNear, _impl->focusFar);
    if (_impl->irisInSpare)
      packet.spare = static_cast<uint16_t>(
          rawAt(camera->getIrisInEffect(), _impl->irisOpen, _impl->irisClosed));
  } else {
    packet.zoom = rawAt(0.0f, _impl->zoomWide, _impl->zoomTele);
    packet.focus = rawAt(0.0f, _impl->focusNear, _impl->focusFar);
  }

  {
    std::lock_guard lock(_impl->mutex);
    _impl->pending = phFreeDEncode(packet);
  }
  _impl->wake.notify_one();
}

void PhFreeDSenderComponent3d::stopAll() {
  std::lock_guard lock(gLiveMutex);
  for (auto *sender : gLive)
    sender->_impl->stop();
}

void PhFreeDSenderComponent3d::onLoad() {
  PhComponent3d::onLoad();
  if (isEnabled())
    _impl->start();
}

void PhFreeDSenderComponent3d::onUnload() {
  _impl->stop();
  PhComponent3d::onUnload();
}

void PhFreeDSenderComponent3d::onEnabledChanged(bool enabled) {
  PhComponent3d::onEnabledChanged(enabled);
  if (enabled && isLoaded())
    _impl->start();
  else
    _impl->stop();
}

PH_REGISTRATION {
  using C = PhFreeDSenderComponent3d;
  PhType<C>("FreeDSenderComponent3d")
      .module("FreeD")
      .constructor<>()
      .base_class<PhComponent3d>()
      .type_meta("label", std::string("FreeD Sender"))
      .type_meta(PhMeta::PresetCategory, "Output")
      .property("transport", &C::getTransport, &C::setTransport)
      .meta(PhMeta::Description,
            "UDP, or a serial line (RS-422, 38400 baud 8O1).")
      .property(
          "host", [](const C &c) { return c.getHost(); },
          [](C &c, const std::string &v) { c.setHost(v); })
      .meta(PhMeta::EditorVisibleWhen, "transport")
      .meta(PhMeta::EditorVisibleEquals, kNetworkTransport)
      .meta(PhMeta::Description,
            "Where the render engine listens: a name, an address, or a "
            "broadcast address.")
      .property("port", &C::getPort, &C::setPort)
      .meta(PhMeta::Min, 1)
      .meta(PhMeta::Max, 65535)
      .meta(PhMeta::EditorVisibleWhen, "transport")
      .meta(PhMeta::EditorVisibleEquals, kNetworkTransport)
      .meta(PhMeta::Description, "The UDP port it listens on.")
      .property(
          "serialPort", [](const C &c) { return c.getSerialPort(); },
          [](C &c, const std::string &v) { c.setSerialPort(v); })
      .meta(PhMeta::Widget, "serialPort")
      .meta(PhMeta::EditorVisibleWhen, "transport")
      .meta(PhMeta::EditorVisibleEquals, kSerialTransport)
      .meta(PhMeta::Description, "The serial port to send on.")
      .property("cameraId", &C::getCameraId, &C::setCameraId)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, kAnyCamera - 1)
      .meta(PhMeta::Description,
            "The camera number in each message: the receiving end tells "
            "cameras on one port apart by it.")
      .property("origin", &C::getOrigin, &C::setOrigin)
      .meta(PhMeta::Description,
            "The studio's origin: the pose is sent from this node. None: from "
            "the world.")
      .property("zoomWide", &C::getZoomWide, &C::setZoomWide)
      .meta(PhMeta::Description,
            "The raw zoom sent with the zoom ring all the way wide (0).")
      .property("zoomTele", &C::getZoomTele, &C::setZoomTele)
      .meta(PhMeta::Description,
            "The raw zoom sent with the zoom ring all the way long (1).")
      .property("focusNear", &C::getFocusNear, &C::setFocusNear)
      .meta(PhMeta::Description,
            "The raw focus sent with the focus ring at its near end (0).")
      .property("focusFar", &C::getFocusFar, &C::setFocusFar)
      .meta(PhMeta::Description,
            "The raw focus sent with the focus ring at its far end (1).")
      .property("irisInSpare", &C::getIrisInSpare, &C::setIrisInSpare)
      .meta(PhMeta::Description,
            "Whether to put the camera's iris in the message's spare field.")
      .property("irisOpen", &C::getIrisOpen, &C::setIrisOpen)
      .meta(PhMeta::EditorVisibleWhen, "irisInSpare")
      .meta(PhMeta::Description, "The spare field's value with the iris open.")
      .property("irisClosed", &C::getIrisClosed, &C::setIrisClosed)
      .meta(PhMeta::EditorVisibleWhen, "irisInSpare")
      .meta(PhMeta::Description,
            "The spare field's value with the iris closed.")
      .readonly_property("status", &C::getStatus)
      .meta(PhMeta::Transient, true);
}
