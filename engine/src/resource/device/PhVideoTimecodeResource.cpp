#include "PhVideoTimecodeResource.hpp"
#include "PhFrameStamp.hpp"
#include "PhLog.hpp"
#include "PhMediaPlayback.hpp"
#include "PhReflection.hpp"
#include "PhThread.hpp"
#include "PhVideoFrame.hpp"
#include <algorithm>
#include <atomic>
#include <cmath>
#include <format>
#include <mutex>
#include <thread>

namespace {

constexpr size_t kHistory = 64;
// Frames without a timecode before the source is said to carry none.
constexpr int kBareFrames = 30;

// Half a rate: where a 50 or 60 frame signal counts its labels.
PhFrameRate halfOf(PhFrameRate rate) {
  switch (rate) {
  case PhFrameRate::Fps_4795:
    return PhFrameRate::Fps_2398;
  case PhFrameRate::Fps_48:
    return PhFrameRate::Fps_24;
  case PhFrameRate::Fps_50:
    return PhFrameRate::Fps_25;
  case PhFrameRate::Fps_5994:
    return PhFrameRate::Fps_2997;
  case PhFrameRate::Fps_60:
    return PhFrameRate::Fps_30;
  case PhFrameRate::Fps_9590:
    return PhFrameRate::Fps_4795;
  case PhFrameRate::Fps_96:
    return PhFrameRate::Fps_48;
  case PhFrameRate::Fps_100:
    return PhFrameRate::Fps_50;
  case PhFrameRate::Fps_11988:
    return PhFrameRate::Fps_5994;
  case PhFrameRate::Fps_120:
    return PhFrameRate::Fps_60;
  default:
    return rate;
  }
}

std::string rateName(const PhTimecode &tc) {
  switch (tc.rate()) {
  case PhFrameRate::Fps_2398:
    return "23.976";
  case PhFrameRate::Fps_2997:
    return tc.isDropFrame() ? "29.97 drop-frame" : "29.97";
  case PhFrameRate::Fps_5994:
    return tc.isDropFrame() ? "59.94 drop-frame" : "59.94";
  default:
    return std::to_string(tc.nominalFps());
  }
}

} // namespace

struct PhVideoTimecodeResource::Impl {
  PhVideoTimecodeResource *owner = nullptr;
  std::shared_ptr<PhTimecodeSensor> sensor =
      std::make_shared<PhTimecodeSensor>("Timecode", kHistory);

  // Settings, and the input. The playback's calls are made under the mutex:
  // the settings come from the editor, the frames are taken on the worker.
  mutable std::mutex mutex;
  PhMediaPlayback playback;
  std::atomic<bool> detectRate{true};
  std::atomic<PhTimecodeRate> rate{PhTimecodeRate::Fps_30};
  std::atomic<double> freewheel{0.5};

  std::jthread worker;

  mutable std::mutex statusMutex;
  std::string status = "Not in use.";
  std::string timecode;
  void report(std::string text) {
    {
      std::lock_guard lock(statusMutex);
      if (status == text)
        return;
      status = std::move(text);
    }
    owner->notifyPropertyChanged("status");
  }

  // ── Worker state ────────────────────────────────────────────────────────
  uint64_t sequence = 0;
  bool running = false;
  PhTimecodeFrame last;
  int64_t lastChangeNs = 0;
  int64_t lastFrameNs = 0;
  // Labels a pair of frames: what the last whole second said.
  bool pairs = false;
  int secondMax = -1;
  int second = -1;
  bool secondWhole = false;

  void forget() {
    running = false;
    last = {};
    lastChangeNs = lastFrameNs = 0;
    pairs = false;
    secondMax = second = -1;
    secondWhole = false;
  }

  void stopped(int64_t now) {
    PhTimecodeFrame frame = last;
    frame.stamp = {};
    frame.stamp.sequence = ++sequence;
    frame.stamp.hostTimeNs = now;
    frame.speed = 0.0;
    frame.running = false;
    sensor->publish(frame);
    last = frame;
    running = false;
  }

  void take(PhTimecode tc, int64_t timeNs) {
    // A signal faster than 30 whose labels never pass half its rate in a
    // second counts a label a pair of frames. Judged on a second seen from
    // its first label, so one a locate cut short says nothing.
    const int nominal = tc.nominalFps();
    if (nominal > 30) {
      if (tc.seconds() != second) {
        if (second >= 0 && secondWhole)
          pairs = secondMax < nominal / 2;
        second = tc.seconds();
        secondMax = tc.frames();
        secondWhole = tc.frames() == 0;
      } else {
        secondMax = std::max(secondMax, tc.frames());
      }
      if (tc.frames() >= nominal / 2)
        pairs = false; // a label past half: one a frame
      if (pairs) {
        tc.setRate(halfOf(tc.rate()));
        if (tc.rate() == PhFrameRate::Fps_Custom)
          tc.setCustomFps(tc.customFps() / 2.0f);
      }
    }
    if (!detectRate) {
      const PhTimecodeRate r = rate;
      tc.setRate(phTimecodeFrameRate(r));
      tc.setDropFrame(phTimecodeDropFrame(r));
    }
    if (!tc.isValid())
      return;

    const bool known =
        last.stamp.sequence > 0 && last.timecode.rate() == tc.rate();
    const int64_t moved = known ? tc.framesSince(last.timecode) : 1;
    if (moved == 0) {
      // Standing on one label: a paused source. Stopped once it has stood
      // for two of its frames.
      if (running && timeNs - lastChangeNs >
                         static_cast<int64_t>(2e9 / tc.ratio().toFps()))
        stopped(timeNs);
      return;
    }
    // How far the labels moved against the time: 1 playing. A jump further
    // than four times real time is a locate, taken to play on.
    double speed = 1.0;
    const double fps = tc.ratio().toFps();
    if (known && running && timeNs > lastChangeNs && fps > 0.0) {
      speed =
          static_cast<double>(moved) / ((timeNs - lastChangeNs) * 1e-9 * fps);
      if (std::abs(speed) > 4.0)
        speed = 1.0;
    }
    PhTimecodeFrame frame;
    frame.stamp.sequence = ++sequence;
    frame.stamp.hostTimeNs = timeNs;
    frame.timecode = tc;
    frame.speed = speed;
    frame.running = true;
    sensor->publish(frame);
    last = frame;
    lastChangeNs = timeNs;
    running = true;
    std::lock_guard lock(statusMutex);
    timecode = tc.toString();
  }

  void run(std::stop_token stop) {
    PhThread::setCurrentThreadName("Video Timecode");
    const PhResource *lastSource = nullptr;
    uint64_t seen = 0;
    int bare = 0;
    while (!stop.stop_requested()) {
      PhVideoFrame frame;
      uint64_t count = 0;
      const PhResource *from = nullptr;
      std::string name;
      {
        std::lock_guard lock(mutex);
        auto source = playback.getSource();
        from = source.get();
        if (from) {
          // Acquire first, then compare (PhMediaPlayback::acquire).
          frame = playback.acquire();
          count = playback.frameCount();
          name = from->getName();
        }
      }
      const int64_t now = PhFrameStamp::now();
      if (!from) {
        report("Choose the input: a capture card's or an NDI stream's.");
        if (running)
          stopped(now);
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
        continue;
      }
      if (from != lastSource) {
        lastSource = from;
        seen = 0;
        bare = 0;
        if (running)
          stopped(now);
        forget();
      }
      if (count != seen && frame.isValid()) {
        seen = count;
        lastFrameNs = now;
        if (frame.timecode) {
          bare = 0;
          take(*frame.timecode,
               frame.captureTimeNs > 0 ? frame.captureTimeNs : now);
        } else {
          ++bare;
        }
      }
      if (running && now - std::max(lastFrameNs, lastChangeNs) >
                         static_cast<int64_t>(freewheel * 1e9))
        stopped(now);
      if (running != owner->isStreaming())
        owner->setStreaming(running);

      if (lastFrameNs == 0)
        report(std::format("Waiting for pictures from {}.", name));
      else if (bare >= kBareFrames)
        report(std::format("{}'s pictures carry no timecode.", name));
      else if (sequence == 0)
        report(std::format("Reading {}; no timecode yet.", name));
      else if (!running)
        report(std::format("Stopped at {} ({}).", last.timecode.toString(),
                           rateName(last.timecode)));
      else
        report(std::format("Reading {} at {} from {}.",
                           last.timecode.toString(), rateName(last.timecode),
                           name));
      std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
  }

  void start() {
    stopWorker();
    forget();
    worker = std::jthread([this](std::stop_token s) { run(s); });
  }
  void stopWorker() {
    if (worker.joinable()) {
      worker.request_stop();
      worker.join();
    }
    if (running)
      stopped(PhFrameStamp::now());
    owner->setStreaming(false);
  }
};

PhVideoTimecodeResource::PhVideoTimecodeResource()
    : _impl(std::make_shared<Impl>()) {
  _impl->owner = this;
  setSensors({_impl->sensor});
}

PhVideoTimecodeResource::~PhVideoTimecodeResource() {
  _impl->stopWorker();
  std::lock_guard lock(_impl->mutex);
  _impl->playback.setActive(false);
}

PhRef<PhResource> PhVideoTimecodeResource::getSource() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->playback.getSource();
}

void PhVideoTimecodeResource::setSource(PhRef<PhResource> source) {
  if (source.get() == this)
    return;
  bool changed;
  {
    std::lock_guard lock(_impl->mutex);
    changed = _impl->playback.setSource(std::move(source));
  }
  if (changed)
    notifyPropertyChanged("source");
}

std::string PhVideoTimecodeResource::sourceChoices() const {
  // Every source but this one.
  std::string choices;
  const std::string all = PhMediaPlayback::sourceChoices();
  const std::string own = getId() + '\t';
  size_t start = 0;
  while (start < all.size()) {
    size_t end = all.find('\n', start);
    if (end == std::string::npos)
      end = all.size();
    const std::string line = all.substr(start, end - start);
    if (!line.starts_with(own))
      choices += (choices.empty() ? "" : "\n") + line;
    start = end + 1;
  }
  return choices;
}

bool PhVideoTimecodeResource::getDetectRate() const {
  return _impl->detectRate;
}
void PhVideoTimecodeResource::setDetectRate(bool detect) {
  if (_impl->detectRate == detect)
    return;
  _impl->detectRate = detect;
  notifyPropertyChanged("detectRate");
}

PhTimecodeRate PhVideoTimecodeResource::getRate() const { return _impl->rate; }
void PhVideoTimecodeResource::setRate(PhTimecodeRate rate) {
  if (_impl->rate == rate)
    return;
  _impl->rate = rate;
  notifyPropertyChanged("rate");
}

double PhVideoTimecodeResource::getFreewheel() const {
  return _impl->freewheel;
}
void PhVideoTimecodeResource::setFreewheel(double seconds) {
  seconds = std::clamp(seconds, 0.05, 10.0);
  if (_impl->freewheel == seconds)
    return;
  _impl->freewheel = seconds;
  notifyPropertyChanged("freewheel");
}

std::string PhVideoTimecodeResource::getTimecode() const {
  std::lock_guard lock(_impl->statusMutex);
  return _impl->timecode;
}

std::string PhVideoTimecodeResource::getStatus() const {
  std::lock_guard lock(_impl->statusMutex);
  return _impl->status;
}

void PhVideoTimecodeResource::onEnable() {
  {
    // What starts a live input.
    std::lock_guard lock(_impl->mutex);
    _impl->playback.setActive(true);
  }
  _impl->start();
}

void PhVideoTimecodeResource::onDisable() {
  _impl->stopWorker();
  {
    std::lock_guard lock(_impl->mutex);
    _impl->playback.setActive(false);
  }
  _impl->report("Not in use.");
}

PH_REGISTRATION {
  PhType<PhVideoTimecodeResource>("VideoTimecodeResource")
      .module("Resource")
      .constructor<>()
      .base_class<PhProcessorResource>()
      .type_meta(PhMeta::Category, "Processing")
      .type_meta(PhMeta::AssetIcon, "clock")
      .type_meta("label", std::string("Video Timecode"))
      .method("sourceChoices", &PhVideoTimecodeResource::sourceChoices)
      .meta(PhMeta::ReadOnly, true)
      .property("source", &PhVideoTimecodeResource::getSource,
                &PhVideoTimecodeResource::setSource)
      .meta(PhMeta::NoClaim, true)
      .meta("options_method", "sourceChoices")
      .meta(PhMeta::Description,
            "The input whose frames carry the timecode: a capture card's (RP "
            "188, VITC) or an NDI stream's.")
      .property("detectRate", &PhVideoTimecodeResource::getDetectRate,
                &PhVideoTimecodeResource::setDetectRate)
      .meta(PhMeta::Description,
            "Take the rate from the signal (a 50 or 60 frame signal counting "
            "a label a pair of frames is read at half). Off, Rate says -- "
            "for an NDI stream at 29.97 counted non-drop, which NDI does not "
            "tell.")
      .property("rate", &PhVideoTimecodeResource::getRate,
                &PhVideoTimecodeResource::setRate)
      .meta(PhMeta::EditorVisibleWhen, "detectRate")
      .meta(PhMeta::EditorVisibleEquals, false)
      .meta(PhMeta::Description, "The timecode's rate, when not detected.")
      .property("freewheel", &PhVideoTimecodeResource::getFreewheel,
                &PhVideoTimecodeResource::setFreewheel)
      .meta(PhMeta::Min, 0.05)
      .meta(PhMeta::Max, 10.0)
      .meta(PhMeta::Description,
            "Seconds without a frame before the code counts as stopped.")
      .readonly_property("timecode", &PhVideoTimecodeResource::getTimecode)
      .meta(PhMeta::Transient, true)
      .readonly_property("status", &PhVideoTimecodeResource::getStatus)
      .meta(PhMeta::Transient, true);
}
