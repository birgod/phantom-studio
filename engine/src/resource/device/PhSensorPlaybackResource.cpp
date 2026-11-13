#include "PhSensorPlaybackResource.hpp"
#include "PhFilePath.hpp"
#include "PhReflection.hpp"
#include "PhSensorRecording.hpp"
#include "PhThread.hpp"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <format>
#include <mutex>
#include <thread>

namespace {

using Clock = std::chrono::steady_clock;

constexpr auto kLongestWait = std::chrono::milliseconds(20);
constexpr auto kBetweenReports = std::chrono::seconds(1);
// A take of one instant played over and over would publish without a pause.
constexpr auto kEmptyTakePause = std::chrono::milliseconds(100);

double secondsOf(Clock::duration d) {
  return std::chrono::duration<double>(d).count();
}

} // namespace

struct PhSensorPlaybackResource::Impl {
  PhSensorPlaybackResource *owner = nullptr;

  mutable std::mutex mutex;
  std::string path;
  bool repeat = true;
  std::atomic<float> rate{1.0f};
  float duration = 0.0f;
  std::string recordedDevice;
  std::string status = "Choose a take.";
  std::atomic<float> position{0.0f};

  std::jthread worker;

  void say(const std::string &text) {
    {
      std::lock_guard lock(mutex);
      if (status == text)
        return;
      status = text;
    }
    owner->notifyPropertyChanged("status");
  }

  void run(std::stop_token stop) {
    PhThread::setCurrentThreadName("SensorPlayback");
    std::string file;
    {
      std::lock_guard lock(mutex);
      file = path;
    }
    PhSensorRecordingReader reader;
    std::string error;
    if (file.empty() || !reader.open(PhFilePath::resolve(file), error)) {
      say(file.empty() ? std::string("Choose a take.") : error);
      return;
    }

    // Each recorded sensor's sensor here, and how to read it.
    struct Target {
      std::shared_ptr<PhSensor> sensor;
      std::shared_ptr<const PhSensorRecordingCodec> codec;
    };
    std::vector<Target> targets;
    for (const PhRecordedSensor &recorded : reader.sensors())
      targets.push_back({owner->findSensor(recorded.kind, recorded.name),
                         phSensorRecordingCodec(recorded.kind)});

    const int64_t start = reader.startNs();
    const double length = static_cast<double>(reader.endNs() - start) / 1e9;
    auto lastReport = Clock::now() - kBetweenReports;
    uint64_t played = 0, unread = 0;

    while (!stop.stop_requested()) {
      // Where in the take the clock is: re-anchored when the rate changes.
      double anchorMedia = 0.0;
      auto anchorWall = Clock::now();
      float pace = rate.load();
      const bool ok = reader.read(start, [&](size_t index, int64_t timeNs,
                                             uint64_t sequence,
                                             std::span<const std::byte> data) {
        const double due = static_cast<double>(timeNs - start) / 1e9;
        for (;;) {
          if (stop.stop_requested())
            return false;
          const auto now = Clock::now();
          const float wanted = std::max(rate.load(), 0.01f);
          if (wanted != pace) {
            anchorMedia += secondsOf(now - anchorWall) * pace;
            anchorWall = now;
            pace = wanted;
          }
          const double at = anchorMedia + secondsOf(now - anchorWall) * pace;
          position = static_cast<float>(std::min(at, length));
          if (at >= due)
            break;
          const auto wait = std::chrono::duration_cast<Clock::duration>(
              std::chrono::duration<double>((due - at) / pace));
          std::this_thread::sleep_for(
              std::min<Clock::duration>(wait, kLongestWait));
        }
        const Target &target = targets[index];
        if (target.sensor && target.codec &&
            target.codec->play(*target.sensor, data, sequence))
          ++played;
        else
          ++unread;
        owner->setStreaming(true);
        if (Clock::now() - lastReport >= kBetweenReports) {
          lastReport = Clock::now();
          say(std::format("Playing: {:.1f} of {:.1f} s.", position.load(),
                          length));
        }
        return true;
      });
      if (stop.stop_requested())
        break;
      if (!ok) {
        say("The take could not be read through: see the log.");
        break;
      }
      bool again;
      {
        std::lock_guard lock(mutex);
        again = repeat;
      }
      if (!again) {
        owner->setStreaming(false);
        say(std::format("Played to the end: {:.1f} s.", length));
        while (!stop.stop_requested())
          std::this_thread::sleep_for(kLongestWait);
        break;
      }
      if (length <= 0.0)
        std::this_thread::sleep_for(kEmptyTakePause);
    }
    if (unread)
      say(std::format("{} samples could not be read.", unread));
    owner->setStreaming(false);
    position = 0.0f;
  }

  void startWorker() {
    worker = std::jthread([this](std::stop_token stop) { run(stop); });
  }
  void stopWorker() {
    if (worker.joinable()) {
      worker.request_stop();
      worker.join();
      worker = {};
    }
  }
};

PhSensorPlaybackResource::PhSensorPlaybackResource()
    : _impl(std::make_shared<Impl>()) {
  _impl->owner = this;
}

PhSensorPlaybackResource::~PhSensorPlaybackResource() { _impl->stopWorker(); }

const std::string &PhSensorPlaybackResource::getPath() const {
  return _impl->path;
}
void PhSensorPlaybackResource::setPath(const std::string &path) {
  {
    std::lock_guard lock(_impl->mutex);
    _impl->path = path;
  }
  notifyPropertyChanged("path");
  reload();
}

void PhSensorPlaybackResource::reload() {
  std::string path;
  {
    std::lock_guard lock(_impl->mutex);
    path = _impl->path;
  }
  const bool playing = _impl->worker.joinable();
  _impl->stopWorker();

  PhSensorRecordingReader reader;
  std::string error;
  std::vector<std::shared_ptr<PhSensor>> sensors;
  float duration = 0.0f;
  std::string device;
  std::string status;
  if (path.empty()) {
    status = "Choose a take.";
  } else if (!reader.open(PhFilePath::resolve(path), error)) {
    status = error;
  } else {
    std::string unreadable;
    for (const PhRecordedSensor &recorded : reader.sensors()) {
      auto codec = phSensorRecordingCodec(recorded.kind);
      if (!recorded.readable || !codec) {
        unreadable += (unreadable.empty() ? "" : ", ") + recorded.kind;
        continue;
      }
      auto sensor = codec->makeSensor(recorded.name);
      sensor->setToDevice(recorded.toDevice);
      sensors.push_back(std::move(sensor));
    }
    duration = static_cast<float>(reader.endNs() - reader.startNs()) / 1e9f;
    device = reader.deviceType();
    status = std::format("{} sensors, {:.1f} s.", sensors.size(), duration);
    if (!unreadable.empty())
      status += std::format(" Not played: {} (no format for it).", unreadable);
  }
  setSensors(std::move(sensors));
  {
    std::lock_guard lock(_impl->mutex);
    _impl->duration = duration;
    _impl->recordedDevice = device;
  }
  notifyPropertyChanged("duration");
  notifyPropertyChanged("recordedDevice");
  _impl->say(status);
  if (playing)
    _impl->startWorker();
}

bool PhSensorPlaybackResource::getRepeat() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->repeat;
}
void PhSensorPlaybackResource::setRepeat(bool repeat) {
  {
    std::lock_guard lock(_impl->mutex);
    _impl->repeat = repeat;
  }
  notifyPropertyChanged("repeat");
}

float PhSensorPlaybackResource::getRate() const { return _impl->rate; }
void PhSensorPlaybackResource::setRate(float rate) {
  _impl->rate = std::max(rate, 0.01f);
  notifyPropertyChanged("rate");
}

float PhSensorPlaybackResource::getDuration() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->duration;
}
float PhSensorPlaybackResource::getPosition() const { return _impl->position; }
std::string PhSensorPlaybackResource::getRecordedDevice() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->recordedDevice;
}
std::string PhSensorPlaybackResource::getStatus() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->status;
}

void PhSensorPlaybackResource::onEnable() {
  PhSensorSourceResource::onEnable();
  _impl->startWorker();
}

void PhSensorPlaybackResource::onDisable() {
  _impl->stopWorker();
  PhSensorSourceResource::onDisable();
}

PH_REGISTRATION {
  PhType<PhSensorPlaybackResource>("SensorPlaybackResource")
      .module("Resource")
      .constructor<>()
      .base_class<PhProcessorResource>()
      .type_meta(PhMeta::AssetIcon, "player-play")
      .type_meta("label", std::string("Sensor Playback"))
      .property("path", &PhSensorPlaybackResource::getPath,
                &PhSensorPlaybackResource::setPath)
      .meta(PhMeta::Widget, "path")
      .meta(PhMeta::PathFilter, "MCAP (*.mcap)")
      .meta(PhMeta::Description,
            "The take to play (project:// works): what a Sensor Recorder "
            "wrote, or an MCAP of ROS 2 messages.")
      .property("repeat", &PhSensorPlaybackResource::getRepeat,
                &PhSensorPlaybackResource::setRepeat)
      .meta(PhMeta::Description, "Play again from the start when it ends.")
      .property("rate", &PhSensorPlaybackResource::getRate,
                &PhSensorPlaybackResource::setRate)
      .meta(PhMeta::Min, 0.01f)
      .meta(PhMeta::Step, 0.1f)
      .meta(PhMeta::Description, "How fast it plays: 1 is as recorded.")
      .method("reload", &PhSensorPlaybackResource::reload)
      .meta(PhMeta::AssetAction, "Reload Take")
      .meta(PhMeta::Description, "Read the file again, after it was recorded "
                                 "over.")
      .readonly_property("duration", &PhSensorPlaybackResource::getDuration)
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::Description, "Seconds the take lasts.")
      .readonly_property("position", &PhSensorPlaybackResource::getPosition)
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::EditorVisible, false)
      .readonly_property("recordedDevice",
                         &PhSensorPlaybackResource::getRecordedDevice)
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::Description, "The kind of device it was recorded from.")
      .readonly_property("status", &PhSensorPlaybackResource::getStatus)
      .meta(PhMeta::Transient, true);
}
