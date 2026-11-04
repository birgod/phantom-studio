#include "PhFreeDReceiverResource.hpp"
#include "PhFreeD.hpp"
#include <PhArrivalClock.hpp>
#include <PhEngine.hpp>
#include <PhFrameStamp.hpp>
#include <PhLog.hpp>
#include <PhNetworkServer.hpp>
#include <PhReflection.hpp>
#include <algorithm>
#include <atomic>
#include <format>
#include <mutex>
#include <set>
#include <thread>

namespace {

constexpr int kDefaultPort = 40000;
constexpr int kAnyCamera = 255;
constexpr int kMost24 = 0xFFFFFF;
constexpr int kMost16 = 0xFFFF;
constexpr int64_t kQuietNs = 2'000'000'000;
// Long enough to look a good second back at the field rate.
constexpr size_t kHistory = 256;

std::mutex gLiveMutex;
std::set<PhFreeDReceiverResource *> gLive;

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
  int port = kDefaultPort;
  std::atomic<int> cameraId{kAnyCamera};
  std::atomic<int> zoomWide{0};
  std::atomic<int> zoomTele{kMost24};
  std::atomic<int> focusNear{0};
  std::atomic<int> focusFar{kMost24};
  std::atomic<bool> irisInSpare{false};
  std::atomic<int> irisOpen{0};
  std::atomic<int> irisClosed{kMost16};
  PhNetworkServer *injected = nullptr;
  std::shared_ptr<PhPoseSensor> pose =
      std::make_shared<PhPoseSensor>("Pose", kHistory);
  std::shared_ptr<PhLensEncoderSensor> lens =
      std::make_shared<PhLensEncoderSensor>("Lens", kHistory);

  std::atomic<int> rawZoom{0};
  std::atomic<int> rawFocus{0};
  std::atomic<int> rawSpare{0};
  std::atomic<int64_t> lastPacketNs{0};

  std::mutex mutex; // the stream's state below
  PhArrivalClock clock;
  int following = -1;
  std::set<int> heard;
  uint64_t sequence = 0;
  int rejected = 0;
  bool warned = false;

  PhNetworkServer *server = nullptr;
  PhNetworkServer::UdpSubscription subscription = 0;
  std::jthread watchdog;

  mutable std::mutex statusMutex;
  std::string status = "Not in use.";
  bool report(std::string text) {
    std::lock_guard lock(statusMutex);
    if (status == text)
      return false;
    status = std::move(text);
    return true;
  }

  void forgetStream() {
    std::lock_guard lock(mutex);
    clock.reset();
    following = -1;
    heard.clear();
    rejected = 0;
    sequence = 0;
  }

  void receive(const std::string &data) {
    int bad = 0;
    const auto packets = phFreeDDecode(data, &bad);
    const int64_t now = PhFrameStamp::now();
    std::lock_guard lock(mutex);
    if (bad > 0) {
      rejected += bad;
      if (!warned) {
        warned = true;
        PH_LOG_WARN("FreeD: a message on port {} failed its checksum", port);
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
    if (!packets.empty())
      lastPacketNs = now;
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
      text = std::format("Listening on UDP port {}; nothing heard yet.", port);
    else if (PhFrameStamp::now() - last >= kQuietNs)
      text = std::format("Listening on UDP port {}; the camera has gone quiet.",
                         port);
    else if (following < 0)
      text = std::format("On UDP port {}: camera {} is not among those heard "
                         "({}).",
                         port, cameraId.load(), camerasText(heard, -1));
    else
      text = std::format("Receiving camera {} on UDP port {} at {:.1f} Hz.",
                         following, port, clock.rateHz());
    if (const std::string others = camerasText(heard, following);
        following >= 0 && !others.empty())
      text += std::format(" Also heard {}: Camera Id chooses.", others);
    if (rejected > 0)
      text += std::format(" {} failed the checksum.", rejected);
    return text;
  }

  void start() {
    stop();
    server = injected ? injected
                      : PhEngine::getInstance().getSubsystem<PhNetworkServer>();
    if (!server) {
      report("No network.");
      return;
    }
    forgetStream();
    lastPacketNs = 0;
    subscription = server->subscribeUdp(
        static_cast<uint16_t>(port),
        [this](const std::string &data, const PhEndpoint &) { receive(data); });
    if (!subscription) {
      report(std::format("Cannot listen on UDP port {}: another program may "
                         "hold it.",
                         port));
      PH_LOG_WARN("FreeD: cannot listen on UDP port {}", port);
      return;
    }
    report(std::format("Listening on UDP port {}; nothing heard yet.", port));
    watchdog = std::jthread([this](std::stop_token stop) {
      int64_t lastCleared = PhFrameStamp::now();
      while (!stop.stop_requested()) {
        std::this_thread::sleep_for(std::chrono::milliseconds(250));
        const int64_t last = lastPacketNs;
        const int64_t now = PhFrameStamp::now();
        const bool streaming = last != 0 && now - last < kQuietNs;
        if (streaming != owner->isStreaming()) {
          owner->setStreaming(streaming);
          if (!streaming) {
            // Whoever comes back is free to be someone else, and the gap is
            // not the rhythm.
            std::lock_guard lock(mutex);
            following = -1;
            clock.reset();
          }
        }
        if (report(describe()))
          owner->notifyPropertyChanged("status");
        // A camera switched off stops being mentioned.
        if (now - lastCleared >= kQuietNs) {
          lastCleared = now;
          std::lock_guard lock(mutex);
          heard.clear();
          if (following >= 0)
            heard.insert(following);
        }
      }
    });
  }

  void stop() {
    if (watchdog.joinable()) {
      watchdog.request_stop();
      watchdog.join();
    }
    if (server && subscription)
      server->unsubscribeUdp(subscription);
    server = nullptr;
    subscription = 0;
    owner->setStreaming(false);
  }
};

PhFreeDReceiverResource::PhFreeDReceiverResource()
    : _impl(std::make_shared<Impl>()) {
  _impl->owner = this;
  setSensors({_impl->pose, _impl->lens});
  _impl->pose->setToDevice(phSensorOpticalToScene());
  std::lock_guard lock(gLiveMutex);
  gLive.insert(this);
}

PhFreeDReceiverResource::~PhFreeDReceiverResource() {
  {
    std::lock_guard lock(gLiveMutex);
    gLive.erase(this);
  }
  _impl->stop();
}

int PhFreeDReceiverResource::getPort() const { return _impl->port; }
void PhFreeDReceiverResource::setPort(int port) {
  if (_impl->port == port)
    return;
  _impl->port = port;
  if (_impl->subscription)
    _impl->start();
  notifyPropertyChanged("port");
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

std::string PhFreeDReceiverResource::getStatus() const {
  std::lock_guard lock(_impl->statusMutex);
  return _impl->status;
}

void PhFreeDReceiverResource::setNetworkServer(PhNetworkServer *server) {
  _impl->injected = server;
}

void PhFreeDReceiverResource::stopAll() {
  std::lock_guard lock(gLiveMutex);
  for (auto *receiver : gLive)
    receiver->_impl->stop();
}

void PhFreeDReceiverResource::onEnable() { _impl->start(); }

void PhFreeDReceiverResource::onDisable() {
  _impl->stop();
  _impl->report("Not in use.");
}

PH_REGISTRATION {
  PhType<PhFreeDReceiverResource>("FreeDReceiverResource")
      .module("FreeD")
      .constructor<>()
      .base_class<PhDeviceResource>()
      .type_meta(PhMeta::Category, "Device")
      .type_meta(PhMeta::AssetIcon, "target")
      .type_meta("label", std::string("FreeD Receiver"))
      .property("port", &PhFreeDReceiverResource::getPort,
                &PhFreeDReceiverResource::setPort)
      .meta(PhMeta::Description, "The UDP port the camera tracker sends to.")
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
            "With the focus ring at its far end: makes this position 1.")
      .readonly_property("status", &PhFreeDReceiverResource::getStatus)
      .meta(PhMeta::Transient, true);
}
