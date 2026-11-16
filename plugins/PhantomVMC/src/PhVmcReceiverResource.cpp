#include "PhVmcReceiverResource.hpp"

#include <PhEngine.hpp>
#include <core/PhFrameStamp.hpp>
#include <core/PhLog.hpp>
#include <network/PhNetworkServer.hpp>
#include <network/PhOsc.hpp>
#include <reflection/PhReflection.hpp>
#include "PhVmcPerformer.hpp"

#include <atomic>
#include <format>
#include <mutex>
#include <thread>

namespace {

constexpr int kDefaultPort = 39539;
constexpr int64_t kQuietNs = 2'000'000'000;

} // namespace

struct PhVmcReceiverResource::Impl {
  PhVmcReceiverResource *owner = nullptr;
  std::atomic<int> port{kDefaultPort};
  PhNetworkServer *injected = nullptr;
  std::shared_ptr<PhSkeletonSensor> sensor =
      std::make_shared<PhSkeletonSensor>("Body");
  std::shared_ptr<PhExpressionSensor> expressions =
      std::make_shared<PhExpressionSensor>("Expressions");
  std::shared_ptr<PhSkeletonSensor> trackers =
      std::make_shared<PhSkeletonSensor>("Trackers");

  std::mutex mutex; // the performer
  PhVmcPerformer performer;
  std::atomic<PhDeviceResource::Clock::rep> lastHeard{0};
  std::atomic<uint64_t> packets{0};
  bool warned = false;

  PhNetworkServer *server = nullptr;
  PhNetworkServer::UdpSubscription subscription = 0;

  void receive(const std::string &data) {
    std::vector<PhOscMessage> messages;
    std::string error;
    const bool ok = phOscDecode(data, messages, &error);
    std::lock_guard lock(mutex);
    if (!ok && !warned) {
      warned = true;
      PH_LOG_WARN("VMC: a packet on port {} is not OSC: {}", port.load(),
                  error);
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
    lastHeard = PhDeviceResource::Clock::now().time_since_epoch().count();
    ++packets;
  }

  bool listen(std::string &why) {
    server = injected
                 ? injected
                 : PhEngine::getInstance().findSubsystem<PhNetworkServer>();
    if (!server) {
      why = "No network.";
      return false;
    }
    {
      std::lock_guard lock(mutex);
      performer.clear();
    }
    lastHeard = 0;
    packets = 0;
    subscription = server->subscribeUdp(
        static_cast<uint16_t>(port.load()),
        [this](const std::string &data, const PhEndpoint &) { receive(data); });
    if (!subscription) {
      why = std::format("Cannot listen on UDP port {}: another program may "
                        "hold it.",
                        port.load());
      return false;
    }
    return true;
  }

  void unlisten() {
    if (server && subscription)
      server->unsubscribeUdp(subscription);
    server = nullptr;
    subscription = 0;
  }
};

namespace {

using Clock = PhDeviceResource::Clock;

// Packets arrive on the network's thread; the performer is heard or not.
class VmcDriver final : public PhDeviceResource::Driver {
public:
  explicit VmcDriver(PhVmcReceiverResource::Impl &impl) : _impl(impl) {}
  ~VmcDriver() override { _impl.unlisten(); }
  bool pump(std::chrono::milliseconds budget) override {
    std::this_thread::sleep_for(budget);
    return true;
  }
  Clock::time_point lastHeard() const override {
    const auto heard = _impl.lastHeard.load();
    return heard ? Clock::time_point(Clock::duration(heard))
                 : Clock::time_point{};
  }
  std::string describe() const override {
    return std::format("UDP port {}", _impl.port.load());
  }

private:
  PhVmcReceiverResource::Impl &_impl;
};

} // namespace

PhVmcReceiverResource::PhVmcReceiverResource()
    : _impl(std::make_shared<Impl>()) {
  _impl->owner = this;
  setSensors({_impl->sensor, _impl->expressions, _impl->trackers});
  _impl->sensor->setToDevice(phSensorOpticalToScene());
  _impl->trackers->setToDevice(phSensorOpticalToScene());
}

PhVmcReceiverResource::~PhVmcReceiverResource() { stopDriver(); }

std::unique_ptr<PhDeviceResource::Driver>
PhVmcReceiverResource::openDriver(std::string &why) {
  if (!_impl->listen(why))
    return nullptr;
  return std::make_unique<VmcDriver>(*_impl);
}

std::chrono::milliseconds PhVmcReceiverResource::silenceTimeout() const {
  return std::chrono::milliseconds(kQuietNs / 1'000'000);
}

int PhVmcReceiverResource::getPort() const { return _impl->port; }
void PhVmcReceiverResource::setPort(int port) {
  if (_impl->port == port)
    return;
  _impl->port = port;
  restartDriver();
  notifyPropertyChanged("port");
}

void PhVmcReceiverResource::calibrate() {
  std::lock_guard lock(_impl->mutex);
  _impl->performer.calibrate();
}

void PhVmcReceiverResource::setNetworkServer(PhNetworkServer *server) {
  _impl->injected = server;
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
            "avatars are not).");
}
