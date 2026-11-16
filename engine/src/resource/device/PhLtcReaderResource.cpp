#include "resource/device/PhLtcReaderResource.hpp"

#include "PhEngine.hpp"
#include "audio/PhLtc.hpp"
#include "audio/device/PhAudioBackend.hpp"
#include "audio/device/PhAudioOutputLink.hpp"
#include "audio/device/PhAudioServer.hpp"
#include "core/PhFrameStamp.hpp"
#include "core/PhLog.hpp"
#include "reflection/PhReflection.hpp"
#include "resource/audio/PhMicrophoneResource.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <deque>
#include <format>
#include <mutex>
#include <thread>

namespace {

// Long enough for a consumer at a low rate to look a second back.
constexpr size_t kHistory = 64;
// Frames in a row before the speed may say 1000/1001 slow.
constexpr size_t kRateWindow = 50;

std::string rateName(const PhTimecode &tc) {
  switch (tc.rate()) {
  case PhFrameRate::Fps_2398:
    return "23.976";
  case PhFrameRate::Fps_2997:
    return tc.isDropFrame() ? "29.97 drop-frame" : "29.97";
  default:
    return std::to_string(tc.nominalFps());
  }
}

} // namespace

struct PhLtcReaderResource::Impl : public PhAudioCallback {
  PhLtcReaderResource *owner = nullptr;

  // Settings.
  mutable std::mutex settingsMutex;
  PhRef<PhMicrophoneResource> input;
  std::atomic<bool> detectRate{true};
  std::atomic<PhTimecodeRate> rate{PhTimecodeRate::Fps_30};
  std::atomic<double> freewheel{0.5};
  std::atomic<double> latency{0.0};

  std::shared_ptr<PhTimecodeSensor> sensor =
      std::make_shared<PhTimecodeSensor>("Timecode", kHistory);

  // ── The device's thread ───────────────────────────────────────────────
  struct Heard {
    PhLtcFrame frame;
    int64_t timeNs = 0;
  };
  static constexpr int kRing = 128;
  std::array<Heard, kRing> ring{};
  std::atomic<int> written{0}; // by the device's thread
  std::atomic<int> taken{0};   // by the publisher
  std::unique_ptr<PhLtcDecoder> decoder;
  double sampleRate = 48000.0;
  std::atomic<int> channel{0};
  // Host time of sample 0.
  double originNs = 0.0;
  bool originSet = false;

  void processAudio(const PhAudioBlock &block) override {
    if (!block.input || block.inputChannels <= 0 || !decoder)
      return;
    const int c = std::clamp(channel.load(), 0, block.inputChannels - 1);
    decoder->write(block.input + c, block.frames, block.inputChannels);
    const double nsPerSample = 1e9 / sampleRate;
    // A block is handed over some time after it was captured, never before:
    // the earliest any block says sample 0 was is the best word on it. It
    // creeps later by 200 ppm, so the two clocks drifting apart is followed,
    // and a block far later than that (a device that stalled and came back)
    // starts it over.
    const double origin =
        static_cast<double>(PhFrameStamp::now()) -
        static_cast<double>(decoder->samplesWritten()) * nsPerSample;
    const double creep = 2e-4 * block.frames * nsPerSample;
    if (!originSet || origin < originNs || origin - originNs > 2e8) {
      originNs = origin;
      originSet = true;
    } else {
      originNs += std::min(origin - originNs, creep);
    }
    PhLtcFrame frame;
    while (decoder->next(frame)) {
      const int at = written.load(std::memory_order_relaxed);
      if (at - taken.load(std::memory_order_acquire) >= kRing)
        continue; // nobody reading: drop it
      Heard &heard = ring[at % kRing];
      heard.frame = frame;
      heard.timeNs = static_cast<int64_t>(
          originNs + frame.startSample * nsPerSample - latency.load() * 1e9);
      written.store(at + 1, std::memory_order_release);
    }
  }

  // ── The publisher ─────────────────────────────────────────────────────
  PhAudioServer *server = nullptr;
  uint64_t sequence = 0;
  bool running = false;
  PhTimecodeFrame last;
  int64_t lastEndNs = 0;
  std::deque<double> starts; // consecutive forward frames, in samples
  int64_t lastLabel = INT64_MIN;
  bool pulledDown = false;

  mutable std::mutex statusMutex;
  std::string timecode;
  double speed = 0.0;
  int64_t lastLook = 0;

  void publish(const Heard &heard) {
    PhTimecode tc = heard.frame.timecode;
    if (detectRate) {
      // 30 and 29.97 non-drop (and 24 and 23.976) differ only in speed: a
      // run of frames at real time decides.
      const int64_t label = tc.toFrameNumber();
      if (!heard.frame.reverse && label == lastLabel + 1)
        starts.push_back(heard.frame.startSample);
      else
        starts.clear();
      lastLabel = label;
      while (starts.size() > kRateWindow)
        starts.pop_front();
      const int nominal = tc.nominalFps();
      if (starts.size() >= kRateWindow / 2 && !tc.isDropFrame() &&
          (nominal == 24 || nominal == 30)) {
        const double fps = static_cast<double>(starts.size() - 1) * sampleRate /
                           (starts.back() - starts.front());
        const double ratio = fps / nominal;
        // Within a tenth of a percent of real time: which side of it.
        if (std::abs(ratio - 0.9995) < 0.0015)
          pulledDown = ratio < 0.9995;
      }
      tc.setRate(phGuessTimecodeRate(nominal, tc.isDropFrame(), pulledDown));
    } else {
      const PhTimecodeRate r = rate;
      tc.setRate(phTimecodeFrameRate(r));
      tc.setDropFrame(phTimecodeDropFrame(r));
    }

    PhTimecodeFrame frame;
    frame.stamp.sequence = ++sequence;
    frame.stamp.hostTimeNs = heard.timeNs;
    frame.timecode = tc;
    const double fps = tc.ratio().toFps();
    frame.speed = heard.frame.lengthSamples > 0.0 && fps > 0.0
                      ? sampleRate / heard.frame.lengthSamples / fps
                      : 1.0;
    if (heard.frame.reverse)
      frame.speed = -frame.speed;
    frame.running = true;
    sensor->publish(frame);
    last = frame;
    lastEndNs = heard.timeNs + static_cast<int64_t>(heard.frame.lengthSamples *
                                                    1e9 / sampleRate);
    running = true;
    {
      std::lock_guard lock(statusMutex);
      timecode = tc.toString();
      speed = frame.speed;
    }
  }

  void stopped() {
    // Where it stopped: the last frame heard, and nothing counted on.
    PhTimecodeFrame frame = last;
    frame.stamp = {};
    frame.stamp.sequence = ++sequence;
    frame.stamp.hostTimeNs = lastEndNs;
    frame.speed = 0.0;
    frame.running = false;
    sensor->publish(frame);
    running = false;
    starts.clear();
    std::lock_guard lock(statusMutex);
    speed = 0.0;
  }

  // A turn of the publisher: what the audio thread decoded goes out, a code
  // that has not been heard for `freewheel` stops, and four times a second the
  // status says what is heard.
  void turn() {
    std::this_thread::sleep_for(std::chrono::milliseconds(2));
    const bool wasRunning = running;
    const int to = written.load(std::memory_order_acquire);
    for (int at = taken.load(); at < to; ++at) {
      publish(ring[at % kRing]);
      taken.store(at + 1, std::memory_order_release);
    }
    if (running != wasRunning)
      lastLook = 0; // a code that starts is said at once
    const int64_t now = PhFrameStamp::now();
    if (running && now - lastEndNs > static_cast<int64_t>(freewheel * 1e9)) {
      stopped();
      lastLook = 0; // say so now
    }
    if (now - lastLook < 250'000'000)
      return;
    lastLook = now;
    PhRef<PhMicrophoneResource> in;
    {
      std::lock_guard lock(settingsMutex);
      in = input;
    }
    PhMicrophoneResource *mic = in.get();
    if (mic)
      channel = mic->getChannel();
    owner->status().report(describe(mic));
  }

  PhDiagnostic describe(PhMicrophoneResource *mic) {
    if (!mic)
      return PhDiagnostic::info("Choose the input that carries the code.");
    const auto info = server->getInput(mic->getId());
    if (!info.open)
      return PhDiagnostic::warning(
          std::format("Waiting for {}'s device.", mic->getName()));
    std::lock_guard lock(statusMutex);
    if (sequence == 0)
      return PhDiagnostic::info(
          std::format("Listening to {} on {}; no code heard yet.",
                      mic->getName(), info.device));
    if (!running)
      return PhDiagnostic::info(std::format("Stopped at {} ({}).",
                                            last.timecode.toString(),
                                            rateName(last.timecode)));
    return PhDiagnostic::ok(std::format("Reading {} at {}, speed {:.2f}.",
                                        timecode, rateName(last.timecode),
                                        speed));
  }

  bool start(std::string &why) {
    server = PhEngine::getInstance().findSubsystem<PhAudioServer>();
    if (!server) {
      why = "No audio.";
      return false;
    }
    PhRef<PhMicrophoneResource> in;
    {
      std::lock_guard lock(settingsMutex);
      in = input;
    }
    sampleRate = server->sampleRate();
    decoder = std::make_unique<PhLtcDecoder>(sampleRate);
    originSet = false;
    written = 0;
    taken = 0;
    running = false;
    lastLabel = INT64_MIN;
    starts.clear();
    lastLook = 0;
    if (PhMicrophoneResource *mic = in.get()) {
      channel = mic->getChannel();
      server->addInputListener(this, mic->getId());
    }
    return true;
  }

  void stop() {
    if (server)
      server->removeInputListener(this); // returns once it is not called
    if (running)
      stopped();
    server = nullptr;
    decoder.reset();
  }
};

namespace {

// Listening to the input, which the audio thread decodes.
class LtcDriver final : public PhDeviceResource::Driver {
public:
  explicit LtcDriver(PhLtcReaderResource::Impl &impl) : _impl(impl) {}
  ~LtcDriver() override { _impl.stop(); }
  bool pump(std::chrono::milliseconds) override {
    _impl.turn();
    return true;
  }
  bool streams() const override { return _impl.running; }

private:
  PhLtcReaderResource::Impl &_impl;
};

} // namespace

PhLtcReaderResource::PhLtcReaderResource() : _impl(std::make_shared<Impl>()) {
  _impl->owner = this;
  setSensors({_impl->sensor});
}

PhLtcReaderResource::~PhLtcReaderResource() { stopDriver(); }

std::unique_ptr<PhDeviceResource::Driver>
PhLtcReaderResource::openDriver(std::string &why) {
  if (!_impl->start(why))
    return nullptr;
  return std::make_unique<LtcDriver>(*_impl);
}

PhRef<PhMicrophoneResource> PhLtcReaderResource::getInput() const {
  std::lock_guard lock(_impl->settingsMutex);
  return _impl->input;
}

void PhLtcReaderResource::setInput(PhRef<PhMicrophoneResource> input) {
  {
    std::lock_guard lock(_impl->settingsMutex);
    if (_impl->input.get() == input.get())
      return;
    _impl->input = input;
  }
  restartDriver();
  notifyPropertyChanged("input");
}

bool PhLtcReaderResource::getDetectRate() const { return _impl->detectRate; }
void PhLtcReaderResource::setDetectRate(bool detect) {
  if (_impl->detectRate == detect)
    return;
  _impl->detectRate = detect;
  notifyPropertyChanged("detectRate");
}

PhTimecodeRate PhLtcReaderResource::getRate() const { return _impl->rate; }
void PhLtcReaderResource::setRate(PhTimecodeRate rate) {
  if (_impl->rate == rate)
    return;
  _impl->rate = rate;
  notifyPropertyChanged("rate");
}

double PhLtcReaderResource::getFreewheel() const { return _impl->freewheel; }
void PhLtcReaderResource::setFreewheel(double seconds) {
  seconds = std::clamp(seconds, 0.05, 10.0);
  if (_impl->freewheel == seconds)
    return;
  _impl->freewheel = seconds;
  notifyPropertyChanged("freewheel");
}

double PhLtcReaderResource::getLatency() const { return _impl->latency; }
void PhLtcReaderResource::setLatency(double seconds) {
  seconds = std::clamp(seconds, 0.0, 1.0);
  if (_impl->latency == seconds)
    return;
  _impl->latency = seconds;
  notifyPropertyChanged("latency");
}

std::string PhLtcReaderResource::getTimecode() const {
  std::lock_guard lock(_impl->statusMutex);
  return _impl->timecode;
}

double PhLtcReaderResource::getSpeed() const {
  std::lock_guard lock(_impl->statusMutex);
  return _impl->speed;
}

PH_REGISTRATION {
  PhType<PhLtcReaderResource>("LtcReaderResource")
      .module("Resource")
      .constructor<>()
      .base_class<PhProcessorResource>()
      .type_meta(PhMeta::Category, "Processing")
      .type_meta(PhMeta::AssetIcon, "clock")
      .type_meta("label", std::string("LTC Reader"))
      .property("input", &PhLtcReaderResource::getInput,
                &PhLtcReaderResource::setInput)
      .meta(PhMeta::NoClaim, true)
      .meta(PhMeta::Description,
            "The audio input the timecode arrives on (its first channel). "
            "Listened to directly, so a Microphone node on the same input "
            "still hears all of it.")
      .property("detectRate", &PhLtcReaderResource::getDetectRate,
                &PhLtcReaderResource::setDetectRate)
      .meta(PhMeta::Description,
            "Take the rate from the code: what its labels count to, and "
            "whether it runs 1000/1001 slow. Off, Rate says.")
      .property("rate", &PhLtcReaderResource::getRate,
                &PhLtcReaderResource::setRate)
      .meta(PhMeta::EditorVisibleWhen, "detectRate")
      .meta(PhMeta::EditorVisibleEquals, false)
      .meta(PhMeta::Description,
            "The code's rate, when it is not detected: a code not run at "
            "real time cannot tell 29.97 from 30 non-drop.")
      .property("freewheel", &PhLtcReaderResource::getFreewheel,
                &PhLtcReaderResource::setFreewheel)
      .meta(PhMeta::Min, 0.05)
      .meta(PhMeta::Max, 10.0)
      .meta(PhMeta::Description,
            "Seconds without a frame before the code counts as stopped. A "
            "dropout shorter than this is counted across.")
      .property("latency", &PhLtcReaderResource::getLatency,
                &PhLtcReaderResource::setLatency)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Max, 1.0)
      .meta(PhMeta::Description,
            "Seconds the input's sound reaches the computer late by: every "
            "frame is taken to have begun this much earlier.")
      .readonly_property("timecode", &PhLtcReaderResource::getTimecode)
      .meta(PhMeta::Transient, true)
      .readonly_property("speed", &PhLtcReaderResource::getSpeed)
      .meta(PhMeta::Transient, true);
}
