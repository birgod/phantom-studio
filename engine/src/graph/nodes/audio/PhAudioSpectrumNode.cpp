#include "graph/nodes/audio/PhAudioSpectrumNode.hpp"

#include "audio/PhAudioBuffer.hpp"
#include "audio/PhAudioSpectrum.hpp"
#include "audio/dsp/PhAudioMath.hpp"
#include "graph/PhChannels.hpp"
#include "graph/PhGraphMeta.hpp"
#include "graph/PhGraphPort.hpp"
#include "reflection/PhReflection.hpp"

#include <algorithm>
#include <atomic>
#include <bit>
#include <cmath>
#include <cstdint>
#include <format>
#include <utility>
#include <vector>

namespace {

constexpr int kMostBands = 512;
constexpr int kMostChannels = 8;
constexpr double kLongest = 0.5; // seconds
// With nothing new for so long it is quiet: the sound was stopped.
constexpr double kQuiet = 0.15;

// The last of what is heard, from the audio thread. One writes, a chain that
// takes over from another after it, and nobody waits: whoever reads sees
// whether what they read was written over meanwhile.
struct Tape {
  std::vector<std::atomic<float>> samples; // interleaved, going round
  size_t frames;
  int channels;
  int sampleRate;
  std::atomic<uint64_t> written{0};

  Tape(int channelCount, int rate)
      : samples(framesFor(rate) * static_cast<size_t>(channelCount)),
        frames(framesFor(rate)), channels(channelCount), sampleRate(rate) {}

  // Twice what is read at most, and as much again while it is.
  static size_t framesFor(int rate) {
    return std::bit_ceil(static_cast<size_t>(rate * kLongest * 2.0) + 1);
  }

  // The last `count` frames there are after `from`.
  std::vector<float> last(size_t count, uint64_t from) const {
    const auto width = static_cast<size_t>(channels);
    std::vector<float> heard;
    for (int attempt = 0; attempt < 4; ++attempt) {
      const uint64_t end = written.load(std::memory_order_acquire);
      const uint64_t begin =
          std::max(from, end - std::min<uint64_t>(end, count));
      heard.clear();
      for (uint64_t at = begin; at < end; ++at)
        for (size_t c = 0; c < width; ++c)
          heard.push_back(samples[(at & (frames - 1)) * width + c].load(
              std::memory_order_relaxed));
      std::atomic_thread_fence(std::memory_order_acquire);
      if (written.load(std::memory_order_relaxed) + count <= begin + frames)
        break;
    }
    return heard;
  }
};

class SpectrumProcessor : public PhAudioProcessor {
private:
  std::shared_ptr<Tape> _tape;

public:
  explicit SpectrumProcessor(std::shared_ptr<Tape> tape)
      : _tape(std::move(tape)) {}

  void process(const PhAudioProcessBlock &block) override {
    Tape &tape = *_tape;
    const uint64_t at = tape.written.load(std::memory_order_relaxed);
    const auto width = static_cast<size_t>(tape.channels);
    for (int c = 0; c < tape.channels; ++c) {
      const float *from = phPinChannel(block, block.inputPort(0), c);
      for (int f = 0; f < block.frames; ++f)
        tape.samples[((at + static_cast<uint64_t>(f)) & (tape.frames - 1)) *
                         width +
                     static_cast<size_t>(c)]
            .store(from ? from[f] : 0.0f, std::memory_order_relaxed);
    }
    tape.written.store(at + static_cast<uint64_t>(block.frames),
                       std::memory_order_release);
  }
};

} // namespace

struct PhAudioSpectrumNode::Impl {
  int bands = 16;
  double lowest = 40.0;
  double highest = 16000.0;
  double window = 0.08;
  PhSpectrumScale scale = PhSpectrumScale::Loudness;
  double floor = -60.0;

  PhAudioSpectrum spectrum;
  std::vector<double> edges;
  std::shared_ptr<const PhChannels::Names> names;

  // Made as the chain is, and kept from one to the next while it fits.
  std::shared_ptr<Tape> tape;
  // How much of it was heard before the start, and up to the last look.
  uint64_t tapeStart = 0;
  uint64_t tapeSeen = 0;
  std::weak_ptr<const PhAudioBuffer> lastBlock;

  // The last of the sound, interleaved.
  std::vector<float> heard;
  int channels = 0;
  int sampleRate = 0;
  double sinceNew = 0.0;
  bool stale = true; // the output is of other settings, or of another sound

  void forget() {
    heard.clear();
    channels = 0;
    sampleRate = 0;
    stale = true;
  }

  size_t windowFrames() const {
    return static_cast<size_t>(std::max(4.0, std::round(window * sampleRate)));
  }

  // What is new, if anything, onto the end of what was heard.
  bool listen(const PhVariant &audio, bool toSignal) {
    if (toSignal) {
      const uint64_t written =
          tape ? tape->written.load(std::memory_order_acquire) : 0;
      if (!tape || written == tapeSeen)
        return false;
      tapeSeen = written;
      channels = tape->channels;
      sampleRate = tape->sampleRate;
      heard = tape->last(windowFrames(), tapeStart);
      return true;
    }
    const auto block = audio.getAs<PhAudioBuffer>();
    if (!block || !block->isValid() || block->sampleRate() <= 0 ||
        block == lastBlock.lock())
      return false;
    lastBlock = block;
    if (block->channels() != channels || block->sampleRate() != sampleRate)
      forget();
    channels = block->channels();
    sampleRate = block->sampleRate();
    heard.insert(heard.end(), block->samples().begin(), block->samples().end());
    const size_t most = static_cast<size_t>(kLongest * sampleRate + 1.0) *
                        static_cast<size_t>(channels);
    if (heard.size() > most)
      heard.erase(heard.begin(),
                  heard.end() - static_cast<std::ptrdiff_t>(most));
    return true;
  }

  void nameBands() {
    const double low = std::min(lowest, highest);
    const double high = std::max({lowest, highest, low * 1.001});
    edges = PhAudioSpectrum::edges(bands, low, high);
    auto made = std::make_shared<PhChannels::Names>();
    for (size_t i = 0; i + 1 < edges.size(); ++i)
      made->push_back(
          std::format("{}Hz", std::lround(std::sqrt(edges[i] * edges[i + 1]))));
    PhChannels::makeUnique(*made);
    names = std::move(made);
  }

  std::vector<double> levels() {
    if (heard.empty())
      return std::vector<double>(names->size(), 0.0);
    // Before there was a sound it was quiet.
    const size_t wanted = windowFrames() * static_cast<size_t>(channels);
    std::vector<float> stretch(wanted, 0.0f);
    const size_t there = std::min(wanted, heard.size());
    std::copy(heard.end() - static_cast<std::ptrdiff_t>(there), heard.end(),
              stretch.end() - static_cast<std::ptrdiff_t>(there));
    std::vector<double> levels =
        spectrum.measure(stretch, channels, sampleRate, edges);
    if (scale == PhSpectrumScale::Loudness)
      for (double &level : levels)
        level = level > 0.0 ? std::clamp(1.0 - 20.0 * std::log10(level) / floor,
                                         0.0, 1.0)
                            : 0.0;
    return levels;
  }
};

PhAudioSpectrumNode::PhAudioSpectrumNode() : _impl(std::make_unique<Impl>()) {
  setName("Audio Spectrum");
  setExecutionPolicy(PhGraphExecutionPolicy::EveryFrame);
  addInput("audio", "audio");
  addSignalInput("signal");
  addOutput("bands", "channels");
  _impl->nameBands();
}

PhAudioSpectrumNode::~PhAudioSpectrumNode() = default;

int PhAudioSpectrumNode::bands() const { return _impl->bands; }
void PhAudioSpectrumNode::setBands(int bands) {
  bands = std::clamp(bands, 1, kMostBands);
  if (_impl->bands == bands)
    return;
  _impl->bands = bands;
  _impl->nameBands();
  _impl->stale = true;
  notifyPropertyChanged("bands");
}

double PhAudioSpectrumNode::lowest() const { return _impl->lowest; }
void PhAudioSpectrumNode::setLowest(double hertz) {
  hertz = std::isfinite(hertz) ? std::clamp(hertz, 1.0, 96000.0) : 1.0;
  if (_impl->lowest == hertz)
    return;
  _impl->lowest = hertz;
  _impl->nameBands();
  _impl->stale = true;
  notifyPropertyChanged("lowest");
}

double PhAudioSpectrumNode::highest() const { return _impl->highest; }
void PhAudioSpectrumNode::setHighest(double hertz) {
  hertz = std::isfinite(hertz) ? std::clamp(hertz, 1.0, 96000.0) : 96000.0;
  if (_impl->highest == hertz)
    return;
  _impl->highest = hertz;
  _impl->nameBands();
  _impl->stale = true;
  notifyPropertyChanged("highest");
}

double PhAudioSpectrumNode::window() const { return _impl->window; }
void PhAudioSpectrumNode::setWindow(double seconds) {
  seconds =
      std::isfinite(seconds) ? std::clamp(seconds, 0.005, kLongest) : kLongest;
  if (_impl->window == seconds)
    return;
  _impl->window = seconds;
  _impl->stale = true;
  notifyPropertyChanged("window");
}

PhSpectrumScale PhAudioSpectrumNode::scale() const { return _impl->scale; }
void PhAudioSpectrumNode::setScale(PhSpectrumScale scale) {
  if (_impl->scale == scale)
    return;
  _impl->scale = scale;
  _impl->stale = true;
  notifyPropertyChanged("scale");
}

double PhAudioSpectrumNode::floorLevel() const { return _impl->floor; }
void PhAudioSpectrumNode::setFloorLevel(double decibels) {
  decibels =
      std::isfinite(decibels) ? std::clamp(decibels, -160.0, -1.0) : -160.0;
  if (_impl->floor == decibels)
    return;
  _impl->floor = decibels;
  _impl->stale = true;
  notifyPropertyChanged("floor");
}

bool PhAudioSpectrumNode::isListener() const {
  return wiredInto("signal") != nullptr;
}

void PhAudioSpectrumNode::process() {
  Impl &s = *_impl;
  if (s.listen(findInput("audio")->value(), isListener())) {
    s.sinceNew = 0.0;
  } else if (s.sinceNew > kQuiet && !s.heard.empty()) {
    s.forget();
  } else if (!s.stale) {
    return;
  }
  s.stale = false;
  findOutput("bands")->setValue(
      PhVariant(std::make_shared<PhChannels>(s.names, s.levels())));
}

std::unique_ptr<PhAudioProcessor>
PhAudioSpectrumNode::createProcessor(const PhAudioProcessSetup &setup) const {
  Impl &s = *_impl;
  const int channels = std::clamp(setup.inputChannels, 1, kMostChannels);
  if (!s.tape || s.tape->channels != channels ||
      s.tape->sampleRate != setup.sampleRate) {
    s.tape = std::make_shared<Tape>(channels, setup.sampleRate);
    s.tapeStart = 0;
    s.tapeSeen = 0;
  }
  return std::make_unique<SpectrumProcessor>(s.tape);
}

void PhAudioSpectrumNode::onStart() {
  Impl &s = *_impl;
  s.forget();
  s.sinceNew = 0.0;
  s.lastBlock.reset();
  s.tapeSeen = s.tape ? s.tape->written.load() : 0;
  s.tapeStart = s.tapeSeen;
}

void PhAudioSpectrumNode::onUpdate(double deltaTime) {
  _impl->sinceNew += std::max(0.0, deltaTime);
}

PH_REGISTRATION {
  PhEnum<PhSpectrumScale>("SpectrumScale")
      .module("Graph")
      .value("Loudness", PhSpectrumScale::Loudness)
      .value("Amplitude", PhSpectrumScale::Amplitude);

  PhType<PhAudioSpectrumNode>("AudioSpectrumNode")
      .module("Graph")
      .constructor<>()
      .base<PhGraphNode>()
      .typeMeta(PhMeta::Category, "Audio")
      .typeMeta(PhMeta::LiveOnly)
      .typeMeta(PhMeta::Description,
                "How loud a sound is from its low notes to its high ones, as "
                "channels named after their frequency. Smooth after it lets "
                "them fall gently.")
      .property("bands", &PhAudioSpectrumNode::bands,
                &PhAudioSpectrumNode::setBands)
      .meta(PhMeta::Min, 1)
      .meta(PhMeta::Max, kMostBands)
      .meta(PhMeta::Description, "How many channels it gives.")
      .property("lowest", &PhAudioSpectrumNode::lowest,
                &PhAudioSpectrumNode::setLowest)
      .meta(PhMeta::Unit, "Hz")
      .meta(PhMeta::Min, 1.0)
      .meta(PhMeta::Max, 96000.0)
      .meta(PhMeta::Description, "Where the first band begins.")
      .property("highest", &PhAudioSpectrumNode::highest,
                &PhAudioSpectrumNode::setHighest)
      .meta(PhMeta::Unit, "Hz")
      .meta(PhMeta::Min, 1.0)
      .meta(PhMeta::Max, 96000.0)
      .meta(PhMeta::Description, "Where the last one ends.")
      .property("window", &PhAudioSpectrumNode::window,
                &PhAudioSpectrumNode::setWindow)
      .meta(PhMeta::Unit, "s")
      .meta(PhMeta::Min, 0.005)
      .meta(PhMeta::Max, kLongest)
      .meta(PhMeta::Step, 0.01)
      .meta(PhMeta::Description,
            "How much of the sound it looks at: longer tells low notes apart, "
            "shorter is quicker to follow.")
      .property("scale", &PhAudioSpectrumNode::scale,
                &PhAudioSpectrumNode::setScale)
      .meta(PhMeta::Description,
            "Loudness is as it is heard, 0 to 1. Amplitude is the level "
            "itself, which is very small for most of a piece of music.")
      .property("floor", &PhAudioSpectrumNode::floorLevel,
                &PhAudioSpectrumNode::setFloorLevel)
      .meta(PhMeta::EditorVisibleWhen, "scale")
      .meta(PhMeta::EditorVisibleEquals, PhSpectrumScale::Loudness)
      .meta(PhMeta::Unit, "dB")
      .meta(PhMeta::Min, -160.0)
      .meta(PhMeta::Max, -1.0)
      .meta(PhMeta::Description, "What is as quiet as this is 0.");
}
