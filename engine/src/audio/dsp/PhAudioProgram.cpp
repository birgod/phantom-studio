#include "audio/dsp/PhAudioProgram.hpp"

#include "audio/dsp/PhAudioChain.hpp"
#include "audio/dsp/PhAudioHandover.hpp"

#include <algorithm>
#include <array>
#include <atomic>

namespace {

// Long enough that a step bends into the sound, short enough not to be heard
// as a fade.
constexpr double kGlideSeconds = 0.005;
// Channels past this change at once.
constexpr int kMaxGlideChannels = 64;

} // namespace

struct PhAudioProgram::Impl {
  PhAudioHandover<PhAudioChain> chain;
  std::atomic<bool> ending{false};
  std::atomic<bool> finished{false};

  // Audio thread only from here on.
  PhAudioChain *playing = nullptr;
  bool ended = false;
  // What it is to the bus. Kept past the end, which glides as it played.
  bool inserted = false;
  // Whether `last` is the frame before the one coming.
  bool sounding = false;
  // The next frame is one the last does not lead to.
  bool jumps = false;
  // Its last frame: what it added to the bus, or left on it.
  std::array<float, kMaxGlideChannels> last{};
  int lastChannels = 0;
  // What is still being let out, and over how many frames of how many.
  std::array<float, kMaxGlideChannels> offset{};
  int left = 0;
  int length = 1;

  void glide(float *io, int channels, int frames, int sampleRate) {
    const int shared = std::min(channels, kMaxGlideChannels);
    if (jumps) {
      jumps = false;
      left = 0;
      if (sounding && lastChannels == channels) {
        for (int c = 0; c < shared; ++c)
          offset[c] = last[c] - io[c];
        length = std::max(1, static_cast<int>(kGlideSeconds * sampleRate));
        left = length;
      }
    }
    const int gliding = std::min(left, frames);
    for (int f = 0; f < gliding; ++f) {
      const float part =
          static_cast<float>(left - f) / static_cast<float>(length);
      for (int c = 0; c < shared; ++c)
        io[static_cast<size_t>(f) * channels + c] += offset[c] * part;
    }
    left -= gliding;

    const float *end = io + static_cast<size_t>(frames - 1) * channels;
    std::copy_n(end, shared, last.begin());
    lastChannels = channels;
    sounding = true;
  }
};

PhAudioProgram::PhAudioProgram() : _impl(std::make_unique<Impl>()) {}

PhAudioProgram::~PhAudioProgram() = default;

void PhAudioProgram::publish(std::unique_ptr<PhAudioChain> chain) {
  _impl->chain.publish(chain ? std::move(chain)
                             : std::make_unique<PhAudioChain>());
}

void PhAudioProgram::end() {
  _impl->chain.collect();
  _impl->ending.store(true, std::memory_order_release);
}

bool PhAudioProgram::isFinished() const {
  return _impl->finished.load(std::memory_order_acquire);
}

bool PhAudioProgram::begin() {
  Impl &impl = *_impl;
  if (impl.ended)
    return impl.inserted;
  if (impl.ending.load(std::memory_order_acquire)) {
    impl.ended = true;
    impl.jumps = true;
    return impl.inserted;
  }

  // The one it replaces is still there: it is handed back on a later block.
  PhAudioChain *previous = impl.playing;
  impl.playing = impl.chain.acquire();
  if (impl.playing == previous || !impl.playing)
    return impl.inserted;
  if (previous)
    impl.playing->takeOver(*previous);
  impl.jumps = previous != nullptr;
  if (const bool inserted = impl.playing->takesInput();
      inserted != impl.inserted) {
    // The last frame of the one is no frame of the other.
    impl.inserted = inserted;
    impl.sounding = false;
  }
  return impl.inserted;
}

bool PhAudioProgram::isInserted() const { return _impl->inserted; }

void PhAudioProgram::process(float *bus, float *scratch, int channels,
                             int frames, int sampleRate,
                             const PhAudioTransport &transport) {
  Impl &impl = *_impl;
  if (!bus || !scratch || channels <= 0 || frames <= 0 || isFinished())
    return;
  const size_t samples = static_cast<size_t>(frames) * channels;

  if (impl.inserted) {
    if (!impl.ended)
      impl.playing->processInterleaved(bus, channels, frames, transport);
    impl.glide(bus, channels, frames, sampleRate);
  } else if (impl.playing) {
    std::fill_n(scratch, samples, 0.0f);
    if (!impl.ended)
      impl.playing->processInterleaved(scratch, channels, frames, transport);
    impl.glide(scratch, channels, frames, sampleRate);
    for (size_t i = 0; i < samples; ++i)
      bus[i] += scratch[i];
  }

  if (impl.ended && impl.left <= 0)
    impl.finished.store(true, std::memory_order_release);
}
