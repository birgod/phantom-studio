#include "PhArtNetTimecodeResource.hpp"
#include "PhArrivalClock.hpp"
#include "PhArtNet.hpp"
#include "PhEngine.hpp"
#include "PhFrameStamp.hpp"
#include "PhLog.hpp"
#include "PhNetworkServer.hpp"
#include "PhReflection.hpp"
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
  int port = kArtNetPort;
  std::atomic<int> stream{-1};
  std::atomic<double> freewheel{0.5};
  PhNetworkServer *injected = nullptr;
  std::shared_ptr<PhTimecodeSensor> sensor =
      std::make_shared<PhTimecodeSensor>("Timecode", kHistory);

  std::mutex mutex; // the stream below
  PhArrivalClock clock;
  bool running = false;
  PhTimecodeFrame last;
  int64_t lastChangeNs = 0; // when the label last moved
  int64_t lastPacketNs = 0;
  uint64_t sequence = 0;
  std::string timecode;

  PhNetworkServer *server = nullptr;
  PhNetworkServer::UdpSubscription subscription = 0;
  std::jthread watchdog;

  mutable std::mutex statusMutex;
  std::string status = "Not in use.";
  void report(std::string text) {
    {
      std::lock_guard lock(statusMutex);
      if (status == text)
        return;
      status = std::move(text);
    }
    owner->notifyPropertyChanged("status");
  }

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
      if (running && now - lastChangeNs >
                         static_cast<int64_t>(2e9 / tc.ratio().toFps()))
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

  std::string describe() {
    std::lock_guard lock(mutex);
    if (sequence == 0)
      return std::format("Listening on UDP port {}; no timecode yet.", port);
    if (!running)
      return std::format("Stopped at {}.", last.timecode.toString());
    return std::format("Receiving {} (stream {}).", timecode,
                       stream.load() < 0 ? std::string("any")
                                         : std::to_string(stream.load()));
  }

  void start() {
    stop();
    server = injected ? injected
                      : PhEngine::getInstance().getSubsystem<PhNetworkServer>();
    if (!server) {
      report("No network.");
      return;
    }
    subscription = server->subscribeUdp(
        static_cast<uint16_t>(port),
        [this](const std::string &data, const PhEndpoint &) { receive(data); });
    if (!subscription) {
      report(std::format("Cannot listen on UDP port {}: another program may "
                         "hold it.",
                         port));
      PH_LOG_WARN("Art-Net Timecode: cannot listen on UDP port {}", port);
      return;
    }
    report(describe());
    watchdog = std::jthread([this](std::stop_token stopping) {
      while (!stopping.stop_requested()) {
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
        const int64_t now = PhFrameStamp::now();
        bool streaming;
        {
          std::lock_guard lock(mutex);
          if (running &&
              now - lastPacketNs > static_cast<int64_t>(freewheel * 1e9))
            stop(now);
          streaming = running;
        }
        if (streaming != owner->isStreaming())
          owner->setStreaming(streaming);
        report(describe());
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

PhArtNetTimecodeResource::PhArtNetTimecodeResource()
    : _impl(std::make_shared<Impl>()) {
  _impl->owner = this;
  setSensors({_impl->sensor});
}

PhArtNetTimecodeResource::~PhArtNetTimecodeResource() { _impl->stop(); }

int PhArtNetTimecodeResource::getPort() const { return _impl->port; }
void PhArtNetTimecodeResource::setPort(int port) {
  if (_impl->port == port)
    return;
  _impl->port = port;
  if (_impl->subscription)
    _impl->start();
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

std::string PhArtNetTimecodeResource::getStatus() const {
  std::lock_guard lock(_impl->statusMutex);
  return _impl->status;
}

void PhArtNetTimecodeResource::setNetworkServer(PhNetworkServer *server) {
  _impl->injected = server;
}

void PhArtNetTimecodeResource::onEnable() { _impl->start(); }

void PhArtNetTimecodeResource::onDisable() {
  _impl->stop();
  _impl->report("Not in use.");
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
      .meta(PhMeta::Transient, true)
      .readonly_property("status", &PhArtNetTimecodeResource::getStatus)
      .meta(PhMeta::Transient, true);
}
