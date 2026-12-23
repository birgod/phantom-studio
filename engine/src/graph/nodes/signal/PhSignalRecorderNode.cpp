#include "graph/nodes/signal/PhSignalRecorderNode.hpp"

#include "PhEngine.hpp"
#include "audio/PhAudioClip.hpp"
#include "audio/device/PhAudioServer.hpp"
#include "audio/dsp/PhAudioMath.hpp"
#include "codec/audio/PhWavFile.hpp"
#include "core/PhLog.hpp"
#include "graph/PhGraphMeta.hpp"
#include "graph/PhGraphPort.hpp"
#include "os/PhFile.hpp"
#include "os/PhFilePath.hpp"
#include "reflection/PhReflection.hpp"
#include "resource/audio/PhAudioClipResource.hpp"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <limits>
#include <utility>
#include <vector>

namespace {

// How long the graph may stand still before something is lost.
constexpr int kSecondsHeld = 4;
// A take that is held in memory ends by itself after so long.
constexpr int kLongestClip = 600; // seconds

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

} // namespace

struct PhSignalRecorderNode::Impl {
  std::string path = "project://recording-{}.wav";
  PhRef<PhAudioClipResource> clip;
  double duration = 0.0;
  int channels = 2;
  std::shared_ptr<Tape> tape;
  int tapeRate = 0;
  PhWavFile file;
  // While a clip is recorded, the clip and what there is of it.
  std::shared_ptr<PhAudioClipResource> into;
  std::shared_ptr<std::vector<float>> take;
  // Clips that are to be their files again.
  std::vector<std::weak_ptr<PhAudioClipResource>> replaced;
  uint64_t longest = 0; // in frames
  double lasted = 0.0;  // seconds of the take there is, or was
  uint64_t lastStart = 0;
  uint64_t lastStop = 0;
  uint64_t donePulse = 0;
  uint64_t failedPulse = 0;

  // The tape for the mix as it is, kept from chain to chain while it fits.
  const std::shared_ptr<Tape> &tapeFor(int sampleRate) {
    if (!tape || (!isRecording() &&
                  (tapeRate != sampleRate || tape->channels != channels))) {
      tape = std::make_shared<Tape>(channels, sampleRate);
      tapeRate = sampleRate;
    }
    return tape;
  }

  bool isRecording() const { return file.isOpen() || take; }
  uint64_t frames() const {
    return take ? take->size() / static_cast<size_t>(tape->channels)
                : file.frames();
  }
  bool isFull() const { return frames() >= longest; }

  bool open() {
    if (!tape)
      return false;
    longest =
        duration > 0.0
            ? std::max<uint64_t>(
                  1, static_cast<uint64_t>(std::llround(duration * tapeRate)))
            : std::numeric_limits<uint64_t>::max();
    into = clip.shared();
    if (!into)
      return file.open(PhFile::nameOfTake(path), tape->channels, tapeRate);
    longest = std::min(longest, static_cast<uint64_t>(kLongestClip) * tapeRate);
    take = std::make_shared<std::vector<float>>();
    return true;
  }

  bool write(const float *samples, size_t count) {
    if (!take)
      return file.write(samples, count);
    take->insert(take->end(), samples,
                 samples + count * static_cast<size_t>(tape->channels));
    return true;
  }

  // Whether the file took it all.
  bool drain() {
    const uint64_t end = std::min(tape->written.load(std::memory_order_acquire),
                                  tape->read.load(std::memory_order_relaxed) +
                                      (longest - std::min(longest, frames())));
    uint64_t at = tape->read.load(std::memory_order_relaxed);
    bool good = true;
    while (at < end) {
      const size_t from = at % tape->frames;
      const size_t count = std::min<uint64_t>(end - at, tape->frames - from);
      good = good && write(tape->samples.data() + from * tape->channels, count);
      at += count;
      tape->read.store(at, std::memory_order_release);
    }
    lasted = static_cast<double>(frames()) / tapeRate;
    return good;
  }

  bool finish() {
    tape->running.store(false, std::memory_order_release);
    const bool drained = drain();
    const bool closed = take ? give() : file.close();
    if (const uint64_t lost = tape->lost.exchange(0))
      PH_LOG_WARN("Signal Recorder: {} samples were lost, the graph having "
                  "stood still for too long",
                  lost);
    return drained && closed;
  }

  // The take to the clip. One with nothing in it is none.
  bool give() {
    const auto made = std::exchange(take, nullptr);
    const auto to = std::exchange(into, nullptr);
    if (made->empty())
      return false;
    to->setClip(
        std::make_shared<const PhAudioClip>(made, tape->channels, tapeRate));
    if (!to->sourcePath().empty() &&
        std::ranges::none_of(
            replaced, [&](const auto &each) { return each.lock() == to; }))
      replaced.push_back(to);
    return true;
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
  else if (_impl->tape)
    _impl->tape->running.store(false);
}

const std::string &PhSignalRecorderNode::path() const { return _impl->path; }
void PhSignalRecorderNode::setPath(const std::string &path) {
  const std::string shortened = PhFilePath::shorten(path);
  if (_impl->path == shortened)
    return;
  _impl->path = shortened;
  notifyPropertyChanged("path");
}

PhRef<PhAudioClipResource> PhSignalRecorderNode::clip() const {
  return _impl->clip.shared();
}
void PhSignalRecorderNode::setClip(PhRef<PhAudioClipResource> clip) {
  if (_impl->clip.shared() == clip.shared())
    return;
  _impl->clip = clip.shared();
  notifyPropertyChanged("clip");
}

double PhSignalRecorderNode::duration() const { return _impl->duration; }
void PhSignalRecorderNode::setDuration(double seconds) {
  if (!std::isfinite(seconds))
    return;
  seconds = std::max(seconds, 0.0);
  if (_impl->duration == seconds)
    return;
  _impl->duration = seconds;
  notifyPropertyChanged("duration");
}

int PhSignalRecorderNode::channels() const { return _impl->channels; }
void PhSignalRecorderNode::setChannels(int channels) {
  channels = std::clamp(channels, 1, 64);
  if (_impl->channels == channels)
    return;
  _impl->channels = channels;
  notifyPropertyChanged("channels");
}

bool PhSignalRecorderNode::isRecording() const { return _impl->isRecording(); }

void PhSignalRecorderNode::onStop() {
  if (_impl->file.isOpen())
    _impl->finish();
  // Nobody is left to play this one.
  if (_impl->take) {
    _impl->tape->running.store(false, std::memory_order_release);
    _impl->take.reset();
    _impl->into.reset();
  }
  for (const auto &each : std::exchange(_impl->replaced, {}))
    if (const auto clip = each.lock())
      clip->reload();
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
  if (_impl->isRecording() && (stops || starts))
    say(_impl->finish());
  if (starts) {
    // Until it has been compiled there is no tape, and nothing to hear.
    if (_impl->open()) {
      _impl->tape->read.store(_impl->tape->written.load());
      _impl->tape->lost.store(0);
      _impl->tape->running.store(true, std::memory_order_release);
    } else {
      say(false);
    }
  }
  if (_impl->isRecording()) {
    const bool good = _impl->drain();
    if (!good) {
      _impl->finish();
      say(false);
    } else if (_impl->isFull()) {
      say(_impl->finish());
    }
  }

  findOutput("recording")->setValue(_impl->isRecording());
  findOutput("duration")->setValue(_impl->lasted);
}

std::unique_ptr<PhAudioProcessor>
PhSignalRecorderNode::createProcessor(const PhAudioProcessSetup &setup) const {
  return std::make_unique<RecorderProcessor>(
      _impl->tapeFor(std::max(1, setup.sampleRate)));
}

// What is being recorded goes on as it began; the next take has the channels
// that were asked for meanwhile.
uint64_t PhSignalRecorderNode::processorSignature() const {
  return static_cast<uint64_t>(_impl->isRecording() ? _impl->tape->channels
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
                "Records what comes in to a WAV file, or to an Audio Clip that "
                "is played while the scene is, from start to stop, with or "
                "without anything else wired on.")
      .property("clip", &PhSignalRecorderNode::clip,
                &PhSignalRecorderNode::setClip)
      .meta(PhMeta::Description,
            "An Audio Clip to record to in place of the file, up to ten "
            "minutes. It is the take as soon as that is done, and is not "
            "saved: one of a file is that file again when the scene stops.")
      .property("path", &PhSignalRecorderNode::path,
                &PhSignalRecorderNode::setPath)
      .meta(PhMeta::Widget, "path")
      .meta(PhMeta::PathMode, "save")
      .meta(PhMeta::PathFilter, "Audio (*.wav)")
      .meta(PhMeta::Description,
            "The file. One of that name is replaced; {} in it is the date and "
            "time it was started at, which keeps every take.")
      .property("duration", &PhSignalRecorderNode::duration,
                &PhSignalRecorderNode::setDuration)
      .meta(PhMeta::Description,
            "How long a take is, to the sample: a loop of just two bars. 0 is "
            "until stop.")
      .meta(PhMeta::Unit, "s")
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Step, 0.1)
      .property("channels", &PhSignalRecorderNode::channels,
                &PhSignalRecorderNode::setChannels)
      .meta(PhMeta::Description, "How many channels the recording has.")
      .meta(PhMeta::Min, 1)
      .meta(PhMeta::Max, 64)
      .readOnlyProperty("isRecording", &PhSignalRecorderNode::isRecording)
      .meta(PhMeta::Description, "Whether it is recording now.");
}
