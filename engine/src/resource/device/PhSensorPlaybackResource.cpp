#include "resource/device/PhSensorPlaybackResource.hpp"

#include "asset/PhAssetMeta.hpp"
#include "device/sensor/PhSensorRecording.hpp"
#include "device/sensor/PhSensorWorkers.hpp"
#include "os/PhFilePath.hpp"
#include "os/PhThread.hpp"
#include "reflection/PhReflection.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <deque>
#include <format>
#include <future>
#include <mutex>
#include <thread>

namespace {

using Clock = std::chrono::steady_clock;

// Samples read before they are due, of those that take no time.
constexpr size_t kMostAhead = 256;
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
  std::atomic<uint32_t> firstRound{0};
  float duration = 0.0f;
  std::string recordedDevice;
  std::atomic<float> position{0.0f};

  PhStatus &statusReporter() const { return owner->statusReporter(); }

  void run(std::stop_token stop) {
    std::string file;
    {
      std::lock_guard lock(mutex);
      file = path;
    }
    PhSensorRecordingReader reader;
    std::string error;
    if (file.empty() || !reader.open(PhFilePath::resolve(file), error)) {
      if (file.empty())
        statusReporter().info("Choose a take.");
      else
        statusReporter().error(error);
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
    const auto rest = [&] {
      for (const Target &target : targets)
        if (target.sensor && target.codec)
          target.codec->rest(*target.sensor);
    };

    // What was read and is not due yet. Pictures and clouds take longer to read
    // than there is between two of them: several are worked on at a time.
    struct Ahead {
      size_t target = 0;
      double due = 0.0; // seconds into the take
      uint64_t sequence = 0;
      std::vector<std::byte> data;
      std::future<PhSensorRecordingCodec::Publish> heavy;
      bool isReady() const {
        return !heavy.valid() || heavy.wait_for(std::chrono::seconds(0)) ==
                                     std::future_status::ready;
      }
    };
    PhSensorWorkers workers;

    for (uint32_t round = firstRound; !stop.stop_requested(); ++round) {
      // Where in the take the clock is: re-anchored when the rate changes.
      double anchorMedia = 0.0;
      auto anchorWall = Clock::now();
      float pace = rate.load();
      const auto now = [&] {
        const auto wall = Clock::now();
        const float wanted = std::max(rate.load(), 0.01f);
        if (wanted != pace) {
          anchorMedia += secondsOf(wall - anchorWall) * pace;
          anchorWall = wall;
          pace = wanted;
        }
        return anchorMedia + secondsOf(wall - anchorWall) * pace;
      };
      // Until the take is `due` seconds in; false when it is to stop.
      const auto waitUntil = [&](double due) {
        for (;;) {
          if (stop.stop_requested())
            return false;
          const double at = now();
          position = static_cast<float>(std::min(at, length));
          if (at >= due)
            return true;
          const auto wait = std::chrono::duration_cast<Clock::duration>(
              std::chrono::duration<double>((due - at) / pace));
          std::this_thread::sleep_for(
              std::min<Clock::duration>(wait, kLongestWait));
        }
      };
      std::deque<Ahead> ahead;
      size_t heavy = 0;
      // Plays the first of them when it is due; false when it is to stop.
      const auto playNext = [&] {
        if (!waitUntil(ahead.front().due))
          return false;
        Ahead next = std::move(ahead.front());
        ahead.pop_front();
        const Target &target = targets[next.target];
        bool isRead = false;
        if (next.heavy.valid()) {
          --heavy;
          const auto publish = next.heavy.get();
          isRead = publish != nullptr;
          if (isRead)
            publish(*target.sensor);
        } else if (target.sensor && target.codec) {
          isRead = target.codec->play(*target.sensor, next.data, next.sequence,
                                      round);
        }
        ++(isRead ? played : unread);
        owner->setStreaming(true);
        if (Clock::now() - lastReport >= kBetweenReports) {
          lastReport = Clock::now();
          statusReporter().ok(std::format("Playing: {:.1f} of {:.1f} s.",
                                          position.load(), length));
        }
        return true;
      };
      const bool ok = reader.read(start, [&](size_t index, int64_t timeNs,
                                             uint64_t sequence,
                                             std::span<const std::byte> data) {
        const Target &target = targets[index];
        Ahead next;
        next.target = index;
        next.due = static_cast<double>(timeNs - start) / 1e9;
        next.sequence = sequence;
        next.data.assign(data.begin(), data.end());
        if (target.sensor && target.codec && target.codec->isHeavy()) {
          next.heavy = workers.start(
              [codec = target.codec, data = std::move(next.data), sequence,
               round] { return codec->read(data, sequence, round); });
          ++heavy;
        }
        ahead.push_back(std::move(next));
        // One that is due and still being read is not waited for while others
        // could be begun.
        while (!ahead.empty() &&
               (ahead.size() >= kMostAhead || heavy >= workers.most() ||
                (ahead.front().due <= now() && ahead.front().isReady())))
          if (!playNext())
            return false;
        return !stop.stop_requested();
      });
      while (!ahead.empty() && playNext()) {
      }
      if (stop.stop_requested())
        break;
      if (!ok) {
        statusReporter().error(
            "The take could not be read through: see the log.");
        break;
      }
      // It may go on for a while after the last that was heard.
      if (!waitUntil(length))
        break;
      rest();
      bool again;
      {
        std::lock_guard lock(mutex);
        again = repeat;
      }
      if (!again) {
        owner->setStreaming(false);
        statusReporter().info(
            std::format("Played to the end: {:.1f} s.", length));
        while (!stop.stop_requested())
          std::this_thread::sleep_for(kLongestWait);
        break;
      }
      if (length <= 0.0)
        std::this_thread::sleep_for(kEmptyTakePause);
    }
    if (unread)
      statusReporter().warning(
          std::format("{} samples could not be read.", unread));
    rest();
    owner->setStreaming(false);
    position = 0.0f;
  }
};

PhSensorPlaybackResource::PhSensorPlaybackResource()
    : _impl(std::make_shared<Impl>()) {
  _impl->owner = this;
}

PhSensorPlaybackResource::~PhSensorPlaybackResource() { stopWorker(); }

void PhSensorPlaybackResource::play() {
  startWorker("SensorPlayback",
              [impl = _impl.get()](std::stop_token stop) { impl->run(stop); });
}

const std::string &PhSensorPlaybackResource::path() const {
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
  const bool playing = isEnabled();
  stopWorker();

  PhSensorRecordingReader reader;
  std::string error;
  std::vector<std::shared_ptr<PhSensor>> sensors;
  float duration = 0.0f;
  std::string device;
  PhDiagnostic said;
  if (path.empty()) {
    said = PhDiagnostic::info("Choose a take.");
  } else if (!reader.open(PhFilePath::resolve(path), error)) {
    said = PhDiagnostic::error(error);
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
    said = PhDiagnostic::info(
        std::format("{} sensors, {:.1f} s.", sensors.size(), duration));
    if (!unreadable.empty()) {
      said.severity = PhSeverity::Warning;
      said.message +=
          std::format(" Not played: {} (no format for it).", unreadable);
    }
  }
  setSensors(std::move(sensors));
  {
    std::lock_guard lock(_impl->mutex);
    _impl->duration = duration;
    _impl->recordedDevice = device;
  }
  notifyPropertyChanged("duration");
  notifyPropertyChanged("recordedDevice");
  statusReporter().report(said);
  if (playing)
    play();
}

bool PhSensorPlaybackResource::repeat() const {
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

float PhSensorPlaybackResource::rate() const { return _impl->rate; }
void PhSensorPlaybackResource::setRate(float rate) {
  _impl->rate = std::max(rate, 0.01f);
  notifyPropertyChanged("rate");
}

void PhSensorPlaybackResource::setFirstRound(uint32_t round) {
  _impl->firstRound = round;
}

float PhSensorPlaybackResource::duration() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->duration;
}
float PhSensorPlaybackResource::position() const { return _impl->position; }
std::string PhSensorPlaybackResource::recordedDevice() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->recordedDevice;
}
void PhSensorPlaybackResource::onEnable() { play(); }

void PhSensorPlaybackResource::onDisable() { stopWorker(); }

PH_REGISTRATION {
  PhType<PhSensorPlaybackResource>("SensorPlaybackResource")
      .module("Resource")
      .constructor<>()
      .base<PhProcessorResource>()
      .typeMeta(PhMeta::AssetIcon, "player-play")
      .typeMeta(PhMeta::Label, "Sensor Playback")
      .property("path", &PhSensorPlaybackResource::path,
                &PhSensorPlaybackResource::setPath)
      .meta(PhMeta::Widget, "path")
      .meta(PhMeta::PathFilter, "MCAP (*.mcap)")
      .meta(PhMeta::Description,
            "The take to play (project:// works): what a Sensor Recorder "
            "wrote, or an MCAP of ROS 2 messages.")
      .property("repeat", &PhSensorPlaybackResource::repeat,
                &PhSensorPlaybackResource::setRepeat)
      .meta(PhMeta::Description, "Play again from the start when it ends.")
      .property("rate", &PhSensorPlaybackResource::rate,
                &PhSensorPlaybackResource::setRate)
      .meta(PhMeta::Min, 0.01)
      .meta(PhMeta::Step, 0.1)
      .meta(PhMeta::Description, "How fast it plays: 1 is as recorded.")
      .method("reload", &PhSensorPlaybackResource::reload)
      .meta(PhMeta::AssetAction, "Reload Take")
      .meta(PhMeta::Description, "Read the file again, after it was recorded "
                                 "over.")
      .readOnlyProperty("duration", &PhSensorPlaybackResource::duration)
      .meta(PhMeta::Transient)
      .meta(PhMeta::Description, "Seconds the take lasts.")
      .readOnlyProperty("position", &PhSensorPlaybackResource::position)
      .meta(PhMeta::Transient)
      .meta(PhMeta::EditorVisible, false)
      .readOnlyProperty("recordedDevice",
                        &PhSensorPlaybackResource::recordedDevice)
      .meta(PhMeta::Transient)
      .meta(PhMeta::Description, "The kind of device it was recorded from.");
}
