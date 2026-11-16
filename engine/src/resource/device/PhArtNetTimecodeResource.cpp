#include "resource/device/PhArtNetTimecodeResource.hpp"

#include "PhEngine.hpp"
#include "core/PhArrivalClock.hpp"
#include "core/PhFrameStamp.hpp"
#include "core/PhLog.hpp"
#include "network/PhArtNet.hpp"
#include "network/PhNetworkServer.hpp"
#include "reflection/PhReflection.hpp"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <format>
#include <mutex>
#include <thread>

namespace {
constexpr size_t kHistory = 64;
} // namespace

struct PhArtNetTimecodeResource::Impl {
  PhArtNetTimecodeResource *owner = nullptr;
  std::atomic<int> port{kArtNetPort};
  std::atomic<int> stream{-1};
  std::atomic<double> freewheel{0.5};
  PhNetworkServer *injected = nullptr;
  std::shared_ptr<PhTimecodeSensor> sensor =
      std::make_shared<PhTimecodeSensor>("Timecode", kHistory);

  mutable std::mutex mutex; // the stream below
  PhArrivalClock clock;
  bool running = false;
  PhTimecodeFrame last;
  int64_t lastChangeNs = 0; // when the label last moved
  int64_t lastPacketNs = 0;
  uint64_t sequence = 0;
  std::string timecode;

  PhNetworkServer *server = nullptr;
  PhNetworkServer::UdpSubscription subscription = 0;

  void receive(const std::string &data) {
    const auto packet = phArtNetParseTimecode(data);
    if (!packet)
      return;
    const int wanted = stream;
    if (wanted >= 0 && packet->stream != wanted)
      return;
    const int64_t now = PhFrameStamp::now();
    std::lock_guard lock(mutex);
    const PhTimecode &tc = packet->timecode;
    const int64_t moved =
        last.stamp.sequence > 0 ? tc.framesSince(last.timecode) : 1;
    const int64_t at = clock.note(now);
    lastPacketNs = now;
    if (moved == 0) {
      // The same label again: a console paused, still sending. Stopped once
      // it has stood for two frames.
      if (running &&
          now - lastChangeNs > static_cast<int64_t>(2e9 / tc.ratio().toFps()))
        stop(now);
      return;
    }
    lastChangeNs = now;
    PhTimecodeFrame frame;
    frame.stamp.sequence = ++sequence;
    frame.stamp.hostTimeNs = at;
    frame.timecode = tc;
    // A step of one either way is playing; anything more a locate, taken to
    // play on forwards.
    frame.speed = moved == -1 ? -1.0 : 1.0;
    frame.running = true;
    sensor->publish(frame);
    last = frame;
    running = true;
    timecode = tc.toString();
  }

  void stop(int64_t now) {
    PhTimecodeFrame frame = last;
    frame.stamp = {};
    frame.stamp.sequence = ++sequence;
    frame.stamp.hostTimeNs = now;
    frame.speed = 0.0;
    frame.running = false;
    sensor->publish(frame);
    last = frame;
    running = false;
    clock.reset();
  }

  PhDiagnostic describe() {
    std::lock_guard lock(mutex);
    if (sequence == 0)
      return PhDiagnostic::info(std::format(
          "Listening on UDP port {}; no timecode yet.", port.load()));
    if (!running)
      return PhDiagnostic::info(
          std::format("Stopped at {}.", last.timecode.toString()));
    return PhDiagnostic::ok(std::format("Receiving {} (stream {}).", timecode,
                                        stream.load() < 0
                                            ? std::string("any")
                                            : std::to_string(stream.load())));
  }

  // Listening, or why not.
  bool listen(std::string &why) {
    server = injected
                 ? injected
                 : PhEngine::getInstance().findSubsystem<PhNetworkServer>();
    if (!server) {
      why = "No network.";
      return false;
    }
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

// Packets arrive on the network's thread; a turn here, every 20 ms, stops a
// code that has not been heard for `freewheel` and says what is heard.
class ArtNetDriver final : public PhDeviceResource::Driver {
public:
  ArtNetDriver(PhArtNetTimecodeResource::Impl &impl, PhStatus &status)
      : _impl(impl), _status(status) {}
  ~ArtNetDriver() override { _impl.unlisten(); }

  std::string describe() const override {
    return std::format("UDP port {}", _impl.port.load());
  }
  bool streams() const override {
    std::lock_guard lock(_impl.mutex);
    return _impl.running;
  }
  bool pump(std::chrono::milliseconds) override {
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    const int64_t now = PhFrameStamp::now();
    {
      std::lock_guard lock(_impl.mutex);
      if (_impl.running && now - _impl.lastPacketNs >
                               static_cast<int64_t>(_impl.freewheel * 1e9))
        _impl.stop(now);
    }
    _status.report(_impl.describe());
    return true;
  }

private:
  PhArtNetTimecodeResource::Impl &_impl;
  PhStatus &_status;
};

} // namespace

PhArtNetTimecodeResource::PhArtNetTimecodeResource()
    : _impl(std::make_shared<Impl>()) {
  _impl->owner = this;
  setSensors({_impl->sensor});
}

PhArtNetTimecodeResource::~PhArtNetTimecodeResource() { stopDriver(); }

std::unique_ptr<PhDeviceResource::Driver>
PhArtNetTimecodeResource::openDriver(std::string &why) {
  if (!_impl->listen(why))
    return nullptr;
  return std::make_unique<ArtNetDriver>(*_impl, status());
}

int PhArtNetTimecodeResource::getPort() const { return _impl->port; }
void PhArtNetTimecodeResource::setPort(int port) {
  if (_impl->port == port)
    return;
  _impl->port = port;
  restartDriver();
  notifyPropertyChanged("port");
}

int PhArtNetTimecodeResource::getStream() const { return _impl->stream; }
void PhArtNetTimecodeResource::setStream(int stream) {
  stream = std::clamp(stream, -1, 255);
  if (_impl->stream == stream)
    return;
  _impl->stream = stream;
  notifyPropertyChanged("stream");
}

double PhArtNetTimecodeResource::getFreewheel() const {
  return _impl->freewheel;
}
void PhArtNetTimecodeResource::setFreewheel(double seconds) {
  seconds = std::clamp(seconds, 0.05, 10.0);
  if (_impl->freewheel == seconds)
    return;
  _impl->freewheel = seconds;
  notifyPropertyChanged("freewheel");
}

std::string PhArtNetTimecodeResource::getTimecode() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->timecode;
}

void PhArtNetTimecodeResource::setNetworkServer(PhNetworkServer *server) {
  _impl->injected = server;
}

PH_REGISTRATION {
  PhType<PhArtNetTimecodeResource>("ArtNetTimecodeResource")
      .module("Resource")
      .constructor<>()
      .base_class<PhDeviceResource>()
      .type_meta(PhMeta::Category, "Device")
      .type_meta(PhMeta::AssetIcon, "clock")
      .type_meta("label", std::string("Art-Net Timecode"))
      .property("port", &PhArtNetTimecodeResource::getPort,
                &PhArtNetTimecodeResource::setPort)
      .meta(PhMeta::Description, "The UDP port: Art-Net's is 6454.")
      .property("stream", &PhArtNetTimecodeResource::getStream,
                &PhArtNetTimecodeResource::setStream)
      .meta(PhMeta::Min, -1)
      .meta(PhMeta::Max, 255)
      .meta(PhMeta::Description,
            "Which timecode to follow when several are sent on the network. "
            "-1: any.")
      .property("freewheel", &PhArtNetTimecodeResource::getFreewheel,
                &PhArtNetTimecodeResource::setFreewheel)
      .meta(PhMeta::Min, 0.05)
      .meta(PhMeta::Max, 10.0)
      .meta(PhMeta::Description,
            "Seconds without a packet before the code counts as stopped.")
      .readonly_property("timecode", &PhArtNetTimecodeResource::getTimecode)
      .meta(PhMeta::Transient, true);
}
