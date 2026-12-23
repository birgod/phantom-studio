#include "audio/dsp/PhAudioConvolver.hpp"

#include "audio/dsp/PhAudioFft.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <complex>
#include <cstddef>

namespace {

constexpr int kHead = 128;
constexpr std::array<int, 2> kPieces = {128, 1024};

using Bin = std::complex<float>;

// A stretch of the recording in pieces of one length, each a spectrum. What
// comes in in one piece is heard from the next on, so it begins a piece in.
struct Stretch {
  int piece = 0;
  int count = 0;
  std::vector<std::vector<Bin>> spectra; // by channel, one after the other

  size_t bins() const { return static_cast<size_t>(piece) + 1; }
};

} // namespace

struct PhAudioConvolver::Kernel {
  int channels = 0;
  std::vector<std::vector<float>> head; // by channel, the last sample first
  std::array<Stretch, kPieces.size()> stretches;
};

std::shared_ptr<const PhAudioConvolver::Kernel>
PhAudioConvolver::make(const std::vector<float> &samples, int channels) {
  const size_t frames =
      channels > 0 ? samples.size() / static_cast<size_t>(channels) : 0;
  if (frames == 0)
    return nullptr;
  auto kernel = std::make_shared<Kernel>();
  kernel->channels = channels;
  const auto at = [&](size_t frame, int channel) {
    const float x = frame < frames
                        ? samples[frame * static_cast<size_t>(channels) +
                                  static_cast<size_t>(channel)]
                        : 0.0f;
    return std::isfinite(x) ? x : 0.0f;
  };
  for (int c = 0; c < channels; ++c) {
    std::vector<float> head(kHead);
    for (int i = 0; i < kHead; ++i)
      head[static_cast<size_t>(kHead - 1 - i)] = at(static_cast<size_t>(i), c);
    kernel->head.push_back(std::move(head));
  }

  for (size_t s = 0; s < kPieces.size(); ++s) {
    Stretch &stretch = kernel->stretches[s];
    stretch.piece = kPieces[s];
    const auto piece = static_cast<size_t>(stretch.piece);
    const size_t begin = piece;
    const size_t end =
        s + 1 < kPieces.size()
            ? std::min(frames, static_cast<size_t>(kPieces[s + 1]))
            : frames;
    if (end <= begin)
      continue;
    stretch.count = static_cast<int>((end - begin + piece - 1) / piece);
    PhAudioFft fft(stretch.piece * 2);
    std::vector<float> sound(piece * 2);
    for (int c = 0; c < channels; ++c) {
      std::vector<Bin> spectra(stretch.bins() *
                               static_cast<size_t>(stretch.count));
      for (size_t p = 0; p < static_cast<size_t>(stretch.count); ++p) {
        std::ranges::fill(sound, 0.0f);
        for (size_t i = 0; i < piece && begin + p * piece + i < end; ++i)
          sound[i] = at(begin + p * piece + i, c);
        fft.forward(sound.data(), spectra.data() + p * stretch.bins());
      }
      stretch.spectra.push_back(std::move(spectra));
    }
  }
  return kernel;
}

int PhAudioConvolver::channelsOf(const Kernel &kernel) {
  return kernel.channels;
}

namespace {

// What one channel has heard, for one stretch.
struct Past {
  std::vector<float> sound;  // the piece before, and the one that comes in
  std::vector<Bin> spectra;  // of the last pieces, going round
  std::vector<float> coming; // what is heard while the next piece comes in
  int at = 0;                // in the piece
  int newest = 0;
};

struct Ear {
  std::vector<float> last; // of kHead - 1 frames and a block
  std::array<Past, kPieces.size()> pasts;
};

constexpr int kBlock = 256; // of the head at a time

} // namespace

struct PhAudioConvolver::Impl {
  std::shared_ptr<const Kernel> kernel;
  std::vector<Ear> ears;
  std::vector<std::unique_ptr<PhAudioFft>> ffts;
  std::vector<Bin> sum;
  std::vector<float> turned;

  // A piece is whole: what it and those before it come to in the next.
  void turn(const Stretch &stretch, const std::vector<Bin> &with, Past &past,
            PhAudioFft &fft) {
    const size_t bins = stretch.bins();
    const auto piece = static_cast<size_t>(stretch.piece);
    past.newest = (past.newest + 1) % stretch.count;
    fft.forward(past.sound.data(),
                past.spectra.data() + static_cast<size_t>(past.newest) * bins);
    std::fill_n(sum.begin(), bins, Bin());
    // As plain numbers: that is what a compiler does several of at once.
    auto *into = reinterpret_cast<float *>(sum.data());
    for (int p = 0; p < stretch.count; ++p) {
      const int then = (past.newest - p + stretch.count) % stretch.count;
      const auto *a = reinterpret_cast<const float *>(
          past.spectra.data() + static_cast<size_t>(then) * bins);
      const auto *b = reinterpret_cast<const float *>(
          with.data() + static_cast<size_t>(p) * bins);
      for (size_t k = 0; k < bins * 2; k += 2) {
        into[k] += a[k] * b[k] - a[k + 1] * b[k + 1];
        into[k + 1] += a[k] * b[k + 1] + a[k + 1] * b[k];
      }
    }
    fft.inverse(sum.data(), turned.data());
    // The first half has gone round; the second is right.
    std::copy_n(turned.begin() + static_cast<std::ptrdiff_t>(piece), piece,
                past.coming.begin());
    std::copy_n(past.sound.begin() + static_cast<std::ptrdiff_t>(piece), piece,
                past.sound.begin());
  }
};

PhAudioConvolver::PhAudioConvolver() : _impl(std::make_unique<Impl>()) {}
PhAudioConvolver::~PhAudioConvolver() = default;

void PhAudioConvolver::prepare(std::shared_ptr<const Kernel> kernel,
                               int channels) {
  Impl &s = *_impl;
  s.kernel = std::move(kernel);
  s.ears.assign(static_cast<size_t>(std::max(0, channels)), {});
  s.ffts.clear();
  for (const int piece : kPieces)
    s.ffts.push_back(std::make_unique<PhAudioFft>(piece * 2));
  s.sum.assign(static_cast<size_t>(kPieces.back()) + 1, {});
  s.turned.assign(static_cast<size_t>(kPieces.back()) * 2, 0.0f);
  if (!s.kernel)
    return;
  for (Ear &ear : s.ears) {
    ear.last.assign(kHead - 1 + kBlock, 0.0f);
    for (size_t i = 0; i < kPieces.size(); ++i) {
      const Stretch &stretch = s.kernel->stretches[i];
      if (stretch.count == 0)
        continue;
      Past &past = ear.pasts[i];
      past.sound.assign(static_cast<size_t>(stretch.piece) * 2, 0.0f);
      past.spectra.assign(stretch.bins() * static_cast<size_t>(stretch.count),
                          {});
      past.coming.assign(static_cast<size_t>(stretch.piece), 0.0f);
    }
  }
}

void PhAudioConvolver::reset() {
  for (Ear &ear : _impl->ears) {
    std::ranges::fill(ear.last, 0.0f);
    for (Past &past : ear.pasts) {
      std::ranges::fill(past.sound, 0.0f);
      std::ranges::fill(past.spectra, Bin());
      std::ranges::fill(past.coming, 0.0f);
    }
  }
}

void PhAudioConvolver::takeOver(PhAudioConvolver &previous) {
  if (previous._impl->kernel == _impl->kernel &&
      previous._impl->ears.size() == _impl->ears.size())
    _impl->ears.swap(previous._impl->ears);
}

void PhAudioConvolver::process(int channel, const float *input, float *output,
                               int frames) {
  Impl &s = *_impl;
  if (!s.kernel || channel < 0 || channel >= static_cast<int>(s.ears.size())) {
    std::fill_n(output, frames, 0.0f);
    return;
  }
  const auto of =
      static_cast<size_t>(std::min(channel, s.kernel->channels - 1));
  Ear &ear = s.ears[static_cast<size_t>(channel)];
  const float *head = s.kernel->head[of].data();

  for (int done = 0; done < frames;) {
    const int count = std::min(frames - done, kBlock);
    float *now = ear.last.data() + kHead - 1;
    for (int f = 0; f < count; ++f) {
      const float x = input ? input[done + f] : 0.0f;
      now[f] = std::isfinite(x) ? x : 0.0f;
    }
    // By sample of the recording rather than of the sound: several at once.
    float *out = output + done;
    std::fill_n(out, count, 0.0f);
    for (int i = 0; i < kHead; ++i) {
      const float by = head[i];
      const float *from = ear.last.data() + i;
      for (int f = 0; f < count; ++f)
        out[f] += from[f] * by;
    }

    for (size_t i = 0; i < kPieces.size(); ++i) {
      const Stretch &stretch = s.kernel->stretches[i];
      if (stretch.count == 0)
        continue;
      Past &past = ear.pasts[i];
      for (int f = 0; f < count;) {
        const int part = std::min(count - f, stretch.piece - past.at);
        const auto at = static_cast<size_t>(past.at);
        for (int n = 0; n < part; ++n) {
          out[f + n] += past.coming[at + static_cast<size_t>(n)];
          past.sound[static_cast<size_t>(stretch.piece) + at +
                     static_cast<size_t>(n)] = now[f + n];
        }
        f += part;
        past.at += part;
        if (past.at == stretch.piece) {
          past.at = 0;
          s.turn(stretch, stretch.spectra[of], past, *s.ffts[i]);
        }
      }
    }
    std::copy_n(ear.last.begin() + count, kHead - 1, ear.last.begin());
    done += count;
  }
}
