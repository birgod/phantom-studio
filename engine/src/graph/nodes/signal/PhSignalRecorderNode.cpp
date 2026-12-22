#include "graph/nodes/signal/PhSignalRecorderNode.hpp"

#include "PhEngine.hpp"
#include "audio/device/PhAudioServer.hpp"
#include "audio/dsp/PhAudioMath.hpp"
#include "codec/audio/PhWavFile.hpp"
#include "core/PhDateTime.hpp"
#include "core/PhLog.hpp"
#include "graph/PhGraphMeta.hpp"
#include "graph/PhGraphPort.hpp"
#include "os/PhFile.hpp"
#include "os/PhFilePath.hpp"
#include "reflection/PhReflection.hpp"

#include <algorithm>
#include <atomic>
#include <format>
#include <vector>

namespace {

// How long the graph may stand still before something is lost.
constexpr int kSecondsHeld = 4;

// What was recorded, on its way from the audio thread to the file. One writes
// and one reads: a chain that takes over from another runs after it, never
// beside it.
struct Tape {
  std::vector<float> samples; // interleaved
  size_t frames = 0;
  int channels = 0;
  std::atomic<uint64_t> written{0};
  std::atomic<uint64_t> read{0};
  std::atomic<uint64_t> lost{0};
  std::atomic<bool> running{false};

  Tape(int channelCount, int sampleRate)
      : samples(static_cast<size_t>(channelCount) * sampleRate * kSecondsHeld),
        frames(static_cast<size_t>(sampleRate) * kSecondsHeld),
        channels(channelCount) {}
};

class RecorderProcessor : public PhAudioProcessor {
private:
  std::shared_ptr<Tape> _tape;

public:
  explicit RecorderProcessor(std::shared_ptr<Tape> tape)
      : _tape(std::move(tape)) {}

  void process(const PhAudioProcessBlock &block) override {
    Tape &tape = *_tape;
    if (!tape.running.load(std::memory_order_acquire))
      return;
    const uint64_t at = tape.written.load(std::memory_order_relaxed);
    const uint64_t room =
        tape.frames - (at - tape.read.load(std::memory_order_acquire));
    const int frames = static_cast<int>(std::min<uint64_t>(room, block.frames));
    const PhAudioPort in = block.inputPort(0);
    for (int c = 0; c < tape.channels; ++c) {
      const float *from = phPinChannel(block, in, c);
      for (int f = 0; f < frames; ++f)
        tape.samples[((at + f) % tape.frames) * tape.channels + c] =
            from ? from[f] : 0.0f;
    }
    tape.written.store(at + frames, std::memory_order_release);
    if (frames < block.frames)
      tape.lost.fetch_add(static_cast<uint64_t>(block.frames - frames),
                          std::memory_order_relaxed);
  }
};

// The path with the time it is now in place of {}, and a number after it should
// that be a take of the same second.
std::string named(const std::string &path) {
  const size_t hole = path.find("{}");
  if (hole == std::string::npos)
    return path;
  const PhDateTime now = PhDateTime::now();
  const std::string time =
      std::format("{:04}{:02}{:02}-{:02}{:02}{:02}", now.year(), now.month(),
                  now.day(), now.hour(), now.minute(), now.second());
  for (int take = 1;; ++take) {
    std::string name = path;
    name.replace(hole, 2, take > 1 ? std::format("{}-{}", time, take) : time);
    if (!PhFile::exists(name))
      return name;
  }
}

} // namespace

struct PhSignalRecorderNode::Impl {
  std::string path = "project://recording-{}.wav";
  int channels = 2;
  std::shared_ptr<Tape> tape;
  int tapeRate = 0;
  PhWavFile file;
  uint64_t lastStart = 0;
  uint64_t lastStop = 0;
  uint64_t donePulse = 0;
  uint64_t failedPulse = 0;

  // The tape for the mix as it is, kept from chain to chain while it fits.
  const std::shared_ptr<Tape> &tapeFor(int sampleRate) {
    if (!tape || (!file.isOpen() &&
                  (tapeRate != sampleRate || tape->channels != channels))) {
      tape = std::make_shared<Tape>(channels, sampleRate);
      tapeRate = sampleRate;
    }
    return tape;
  }

  // Whether the file took it all.
  bool drain() {
    const uint64_t end = tape->written.load(std::memory_order_acquire);
    uint64_t at = tape->read.load(std::memory_order_relaxed);
    bool good = true;
    while (at < end) {
      const size_t from = at % tape->frames;
      const size_t count = std::min<uint64_t>(end - at, tape->frames - from);
      good = good &&
             file.write(tape->samples.data() + from * tape->channels, count);
      at += count;
      tape->read.store(at, std::memory_order_release);
    }
    return good;
  }

  bool finish() {
    tape->running.store(false, std::memory_order_release);
    const bool drained = drain();
    const bool closed = file.close();
    if (const uint64_t lost = tape->lost.exchange(0))
      PH_LOG_WARN("Signal Recorder: {} samples were lost, the graph having "
                  "stood still for too long",
                  lost);
    return drained && closed;
  }
};

PhSignalRecorderNode::PhSignalRecorderNode() : _impl(std::make_unique<Impl>()) {
  setName("Signal Recorder");
  setExecutionPolicy(PhGraphExecutionPolicy::EveryFrame);
  addExecInput("start");
  addExecInput("stop");
  addSignalInput("in");
  addOutput("recording", "bool");
  addOutput("duration", "number");
  addExecOutput("done");
  addExecOutput("failed");
}

PhSignalRecorderNode::~PhSignalRecorderNode() {
  if (_impl->file.isOpen())
    _impl->finish();
}

const std::string &PhSignalRecorderNode::path() const { return _impl->path; }
void PhSignalRecorderNode::setPath(const std::string &path) {
  const std::string shortened = PhFilePath::shorten(path);
  if (_impl->path == shortened)
    return;
  _impl->path = shortened;
  notifyPropertyChanged("path");
}

int PhSignalRecorderNode::channels() const { return _impl->channels; }
void PhSignalRecorderNode::setChannels(int channels) {
  channels = std::clamp(channels, 1, 64);
  if (_impl->channels == channels)
    return;
  _impl->channels = channels;
  notifyPropertyChanged("channels");
}

bool PhSignalRecorderNode::isRecording() const { return _impl->file.isOpen(); }

void PhSignalRecorderNode::onStop() {
  if (_impl->file.isOpen())
    _impl->finish();
}

void PhSignalRecorderNode::process() {
  const auto pulsed = [this](const char *name, uint64_t &last) {
    const uint64_t revision = findInput(name)->revision();
    if (revision == 0 || revision == last)
      return false;
    last = revision;
    return true;
  };
  const auto say = [this](bool good) {
    if (good)
      findOutput("done")->setValue(++_impl->donePulse);
    else
      findOutput("failed")->setValue(++_impl->failedPulse);
  };

  const bool stops = pulsed("stop", _impl->lastStop);
  const bool starts = pulsed("start", _impl->lastStart);
  if (_impl->file.isOpen() && (stops || starts))
    say(_impl->finish());
  if (starts) {
    // Until it has been compiled there is no tape, and nothing to hear.
    if (_impl->tape &&
        _impl->file.open(named(_impl->path), _impl->tape->channels,
                         _impl->tapeRate)) {
      _impl->tape->read.store(_impl->tape->written.load());
      _impl->tape->lost.store(0);
      _impl->tape->running.store(true, std::memory_order_release);
    } else {
      say(false);
    }
  }
  if (_impl->file.isOpen() && !_impl->drain()) {
    _impl->finish();
    say(false);
  }

  findOutput("recording")->setValue(_impl->file.isOpen());
  if (_impl->tapeRate > 0)
    findOutput("duration")
        ->setValue(static_cast<double>(_impl->file.frames()) / _impl->tapeRate);
}

std::unique_ptr<PhAudioProcessor>
PhSignalRecorderNode::createProcessor(const PhAudioProcessSetup &setup) const {
  return std::make_unique<RecorderProcessor>(
      _impl->tapeFor(std::max(1, setup.sampleRate)));
}

// What is being recorded goes on as it began; the next take has the channels
// that were asked for meanwhile.
uint64_t PhSignalRecorderNode::processorSignature() const {
  return static_cast<uint64_t>(_impl->file.isOpen() ? _impl->tape->channels
                                                    : _impl->channels);
}

PH_REGISTRATION {
  PhType<PhSignalRecorderNode>("SignalRecorderNode")
      .module("Graph")
      .constructor<>()
      .base<PhGraphNode>()
      .typeMeta(PhMeta::Category, "Signal")
      .typeMeta(PhMeta::LiveOnly)
      .typeMeta(PhMeta::Description,
                "Records what comes in to a WAV file, from start to stop, with "
                "or without anything else wired on.")
      .property("path", &PhSignalRecorderNode::path,
                &PhSignalRecorderNode::setPath)
      .meta(PhMeta::Widget, "path")
      .meta(PhMeta::PathMode, "save")
      .meta(PhMeta::PathFilter, "Audio (*.wav)")
      .meta(PhMeta::Description,
            "The file. One of that name is replaced; {} in it is the date and "
            "time it was started at, which keeps every take.")
      .property("channels", &PhSignalRecorderNode::channels,
                &PhSignalRecorderNode::setChannels)
      .meta(PhMeta::Description, "How many channels the file has.")
      .meta(PhMeta::Min, 1)
      .meta(PhMeta::Max, 64)
      .readOnlyProperty("isRecording", &PhSignalRecorderNode::isRecording)
      .meta(PhMeta::Description, "Whether it is recording now.");
}
