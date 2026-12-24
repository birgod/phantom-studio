#include "audio/PhAudioListening.hpp"

#include "audio/PhAudioBuffer.hpp"
#include "audio/dsp/PhAudioMath.hpp"

#include <algorithm>
#include <atomic>
#include <bit>
#include <cmath>
#include <cstdint>
#include <utility>

namespace {

constexpr int kMostChannels = 8;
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
  // How much further the mix is than this.
  std::atomic<int64_t> ahead{0};

  Tape(int channelCount, int rate, double longest)
      : samples(framesFor(rate, longest) * static_cast<size_t>(channelCount)),
        frames(framesFor(rate, longest)), channels(channelCount),
        sampleRate(rate) {}

  // Twice what is read at most, and as much again while it is.
  static size_t framesFor(int rate, double longest) {
    return std::bit_ceil(static_cast<size_t>(rate * longest * 2.0) + 1);
  }

  // Up to `count` of the last frames there are after `from`, onto the end of
  // `heard`; returns how many were written in all by then.
  uint64_t read(size_t count, uint64_t from, std::vector<float> &heard) const {
    const auto width = static_cast<size_t>(channels);
    const size_t had = heard.size();
    uint64_t end = from;
    for (int attempt = 0; attempt < 4; ++attempt) {
      end = written.load(std::memory_order_acquire);
      const uint64_t begin =
          std::max(from, end - std::min<uint64_t>(end, count));
      heard.resize(had);
      for (uint64_t at = begin; at < end; ++at)
        for (size_t c = 0; c < width; ++c)
          heard.push_back(samples[(at & (frames - 1)) * width + c].load(
              std::memory_order_relaxed));
      std::atomic_thread_fence(std::memory_order_acquire);
      if (written.load(std::memory_order_relaxed) + count <= begin + frames)
        break;
    }
    return end;
  }
};

class TapeProcessor : public PhAudioProcessor {
private:
  std::shared_ptr<Tape> _tape;

public:
  explicit TapeProcessor(std::shared_ptr<Tape> tape) : _tape(std::move(tape)) {}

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
    tape.ahead.store(block.transport.frame - static_cast<int64_t>(at),
                     std::memory_order_relaxed);
    tape.written.store(at + static_cast<uint64_t>(block.frames),
                       std::memory_order_release);
  }
};

} // namespace

struct PhAudioListening::Impl {
  double longest = 0.5;

  // Made as the chain is, and kept from one to the next while it fits.
  std::shared_ptr<Tape> tape;
  uint64_t seen = 0; // of the tape
  std::weak_ptr<const PhAudioBuffer> lastBlock;

  std::vector<float> heard;
  size_t fresh = 0;
  std::optional<int64_t> end; // on the mix clock
  int channels = 0;
  int sampleRate = 0;
  double sinceNew = 0.0;

  void forget() {
    heard.clear();
    fresh = 0;
    end.reset();
    channels = 0;
    sampleRate = 0;
  }
  // Of another kind than what there was, it is another sound.
  void begin(int width, int rate) {
    if (width != channels || rate != sampleRate)
      forget();
    channels = width;
    sampleRate = rate;
  }
  size_t most() const {
    return static_cast<size_t>(longest * sampleRate + 1.0);
  }

  bool take(const PhVariant &audio, bool toSignal) {
    fresh = 0;
    size_t had = 0;
    if (toSignal) {
      if (!tape || tape->written.load(std::memory_order_acquire) == seen)
        return false;
      begin(tape->channels, tape->sampleRate);
      had = heard.size();
      seen = tape->read(most(), seen, heard);
      end = static_cast<int64_t>(seen) +
            tape->ahead.load(std::memory_order_relaxed);
    } else {
      const auto block = audio.getAs<PhAudioBuffer>();
      if (!block || !block->isValid() || block->sampleRate() <= 0 ||
          block == lastBlock.lock())
        return false;
      lastBlock = block;
      begin(block->channels(), block->sampleRate());
      end.reset();
      had = heard.size();
      heard.insert(heard.end(), block->samples().begin(),
                   block->samples().end());
    }
    const auto width = static_cast<size_t>(channels);
    fresh = std::min((heard.size() - had) / width, most());
    if (heard.size() > most() * width)
      heard.erase(heard.begin(),
                  heard.end() - static_cast<std::ptrdiff_t>(most() * width));
    return true;
  }
};

PhAudioListening::PhAudioListening(double longest)
    : _impl(std::make_unique<Impl>()) {
  _impl->longest = longest;
}
PhAudioListening::~PhAudioListening() = default;

void PhAudioListening::start() {
  _impl->forget();
  _impl->sinceNew = 0.0;
  _impl->lastBlock.reset();
  // What was heard before the start is another run's.
  _impl->seen = _impl->tape ? _impl->tape->written.load() : 0;
}

void PhAudioListening::pass(double deltaTime) {
  _impl->sinceNew += std::max(0.0, deltaTime);
}

bool PhAudioListening::listen(const PhVariant &audio, bool toSignal) {
  if (_impl->take(audio, toSignal)) {
    _impl->sinceNew = 0.0;
    return true;
  }
  if (_impl->sinceNew <= kQuiet || _impl->heard.empty())
    return false;
  _impl->forget();
  return true;
}

const std::vector<float> &PhAudioListening::heard() const {
  return _impl->heard;
}
size_t PhAudioListening::fresh() const { return _impl->fresh; }
std::optional<int64_t> PhAudioListening::endFrame() const { return _impl->end; }
int PhAudioListening::channels() const { return _impl->channels; }
int PhAudioListening::sampleRate() const { return _impl->sampleRate; }

std::vector<float> PhAudioListening::mono(size_t frames) const {
  const auto width = static_cast<size_t>(std::max(1, _impl->channels));
  const size_t there = _impl->heard.size() / width;
  frames = std::min(frames, there);
  std::vector<float> one(frames, 0.0f);
  for (size_t f = 0; f < frames; ++f) {
    for (size_t c = 0; c < width; ++c) {
      const float x = _impl->heard[(there - frames + f) * width + c];
      one[f] += std::isfinite(x) ? x : 0.0f;
    }
    one[f] /= static_cast<float>(width);
  }
  return one;
}

std::unique_ptr<PhAudioProcessor>
PhAudioListening::createProcessor(const PhAudioProcessSetup &setup) const {
  Impl &s = *_impl;
  const int channels = std::clamp(setup.inputChannels, 1, kMostChannels);
  if (!s.tape || s.tape->channels != channels ||
      s.tape->sampleRate != setup.sampleRate) {
    s.tape = std::make_shared<Tape>(channels, setup.sampleRate, s.longest);
    s.seen = 0;
  }
  return std::make_unique<TapeProcessor>(s.tape);
}
