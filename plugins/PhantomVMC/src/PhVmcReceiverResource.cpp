#include "PhVmcReceiverResource.hpp"
#include "PhVmcPerformer.hpp"
#include <PhEngine.hpp>
#include <PhFrameStamp.hpp>
#include <PhLog.hpp>
#include <PhNetworkServer.hpp>
#include <PhOsc.hpp>
#include <PhReflection.hpp>
#include <atomic>
#include <format>
#include <mutex>
#include <set>
#include <thread>

namespace {

constexpr int kDefaultPort = 39539;
constexpr int64_t kQuietNs = 2'000'000'000;

std::mutex gLiveMutex;
std::set<PhVmcReceiverResource *> gLive;

} // namespace

struct PhVmcReceiverResource::Impl {
  PhVmcReceiverResource *owner = nullptr;
  int port = kDefaultPort;
  PhNetworkServer *injected = nullptr;
  std::shared_ptr<PhSkeletonSensor> sensor =
      std::make_shared<PhSkeletonSensor>("Body");
  std::shared_ptr<PhExpressionSensor> expressions =
      std::make_shared<PhExpressionSensor>("Expressions");
  std::shared_ptr<PhSkeletonSensor> trackers =
      std::make_shared<PhSkeletonSensor>("Trackers");

  std::mutex mutex; // the performer
  PhVmcPerformer performer;
  std::atomic<int64_t> lastPacketNs{0};
  std::atomic<uint64_t> packets{0};
  bool warned = false;

  PhNetworkServer *server = nullptr;
  PhNetworkServer::UdpSubscription subscription = 0;
  std::jthread watchdog;

  mutable std::mutex statusMutex;
  std::string status = "Not in use.";
  void report(std::string text) {
    std::lock_guard lock(statusMutex);
    status = std::move(text);
  }

  void receive(const std::string &data) {
    std::vector<PhOscMessage> messages;
    std::string error;
    const bool ok = phOscDecode(data, messages, &error);
    std::lock_guard lock(mutex);
    if (!ok && !warned) {
      warned = true;
      PH_LOG_WARN("VMC: a packet on port {} is not OSC: {}", port, error);
    }
    bool moved = false;
    for (const auto &message : messages)
      moved = performer.apply(message) || moved;
    if (moved && performer.hasBody())
      sensor->publish(performer.frame());
    if (auto weights = performer.takeExpressions()) {
      PhExpressionFrame frame;
      frame.weights = std::move(*weights);
      expressions->publish(std::move(frame));
    }
    if (auto devices = performer.takeTrackers())
      trackers->publish(std::move(*devices));
    lastPacketNs = PhFrameStamp::now();
    ++packets;
  }

  void start() {
    stop();
    server = injected ? injected
                      : PhEngine::getInstance().getSubsystem<PhNetworkServer>();
    if (!server) {
      report("No network.");
      return;
    }
    {
      std::lock_guard lock(mutex);
      performer.clear();
    }
    lastPacketNs = 0;
    packets = 0;
    subscription = server->subscribeUdp(
        static_cast<uint16_t>(port),
        [this](const std::string &data, const PhEndpoint &) { receive(data); });
    if (!subscription) {
      report(std::format("Cannot listen on UDP port {}: another program may "
                         "hold it.",
                         port));
      PH_LOG_WARN("VMC: cannot listen on UDP port {}", port);
      return;
    }
    report(std::format("Listening on UDP port {}; nothing heard yet.", port));
    watchdog = std::jthread([this](std::stop_token stop) {
      bool streaming = false;
      while (!stop.stop_requested()) {
        std::this_thread::sleep_for(std::chrono::milliseconds(250));
        const int64_t last = lastPacketNs;
        const bool now = last != 0 && PhFrameStamp::now() - last < kQuietNs;
        if (now != streaming) {
          streaming = now;
          owner->setStreaming(now);
          report(now ? std::format("Receiving on UDP port {}.", port)
                     : std::format("Listening on UDP port {}; the performer "
                                   "has gone quiet.",
                                   port));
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

PhVmcReceiverResource::PhVmcReceiverResource()
    : _impl(std::make_shared<Impl>()) {
  _impl->owner = this;
  setSensors({_impl->sensor, _impl->expressions, _impl->trackers});
  _impl->sensor->setToDevice(phSensorOpticalToScene());
  _impl->trackers->setToDevice(phSensorOpticalToScene());
  std::lock_guard lock(gLiveMutex);
  gLive.insert(this);
}

PhVmcReceiverResource::~PhVmcReceiverResource() {
  {
    std::lock_guard lock(gLiveMutex);
    gLive.erase(this);
  }
  _impl->stop();
}

int PhVmcReceiverResource::getPort() const { return _impl->port; }
void PhVmcReceiverResource::setPort(int port) {
  if (_impl->port == port)
    return;
  _impl->port = port;
  if (_impl->subscription)
    _impl->start();
  notifyPropertyChanged("port");
}

void PhVmcReceiverResource::calibrate() {
  std::lock_guard lock(_impl->mutex);
  _impl->performer.calibrate();
}

std::string PhVmcReceiverResource::getStatus() const {
  std::lock_guard lock(_impl->statusMutex);
  return _impl->status;
}

void PhVmcReceiverResource::setNetworkServer(PhNetworkServer *server) {
  _impl->injected = server;
}

void PhVmcReceiverResource::stopAll() {
  std::lock_guard lock(gLiveMutex);
  for (auto *receiver : gLive)
    receiver->_impl->stop();
}

void PhVmcReceiverResource::onEnable() { _impl->start(); }

void PhVmcReceiverResource::onDisable() {
  _impl->stop();
  _impl->report("Not in use.");
}

PH_REGISTRATION {
  PhType<PhVmcReceiverResource>("VmcReceiverResource")
      .module("VMC")
      .constructor<>()
      .base_class<PhDeviceResource>()
      .type_meta(PhMeta::Category, "Device")
      .type_meta(PhMeta::AssetIcon, "walk")
      .type_meta("label", std::string("VMC Receiver"))
      .property("port", &PhVmcReceiverResource::getPort,
                &PhVmcReceiverResource::setPort)
      .meta(PhMeta::Description,
            "The UDP port the performer app sends to: 39539 unless it was set "
            "otherwise.")
      .method("calibrate", &PhVmcReceiverResource::calibrate)
      .meta(PhMeta::Description,
            "With the avatar standing in a T-pose: makes that its rest. Only "
            "needed for an avatar whose bones are turned at rest (VRM 0.x "
            "avatars are not).")
      .readonly_property("status", &PhVmcReceiverResource::getStatus)
      .meta(PhMeta::Transient, true);
}
