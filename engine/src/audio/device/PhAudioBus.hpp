#pragma once

#include "PhApi.hpp"
#include <atomic>
#include <cstddef>
#include <memory>
#include <string>
#include <vector>

class PhAudioChain;
class PhAudioSource;

// A place to read one mix from, after it has been mixed.
//
// A bus is rendered once per block no matter how many things want it, because
// its sources are pull-based: reading a source twice consumes it twice. So the
// render writes into every attached tap, and each consumer drains its own at
// its own pace.
//
// Lock-free and single-producer/single-consumer: the audio thread writes, one
// consumer thread reads. A consumer that falls behind loses the oldest audio
// rather than blocking the audio thread, which is the only acceptable failure
// here -- a device that waits produces a dropout.
class PH_API PhAudioTap {
public:
  // `seconds` of headroom at the mix format. A network sender wants more than
  // a card does.
  PhAudioTap(int sampleRate, int channels, double seconds = 0.5);

  int sampleRate() const { return _sampleRate; }
  int channels() const { return _channels; }

  // Audio thread. Interleaved frames; drops the oldest when full.
  void write(const float *frames, int frameCount);

  // Consumer thread. Fills `out` with up to `frameCount` frames and returns how
  // many were available; the rest is left untouched.
  int read(float *out, int frameCount);

  // Frames currently buffered.
  int available() const;

private:
  int _sampleRate = 48000;
  int _channels = 2;
  std::vector<float> _ring; // frames * channels
  size_t _frames = 0;
  std::atomic<size_t> _writePos{0};
  std::atomic<size_t> _readPos{0};
};

// One mix: the sources assigned to it, an optional processor chain over their
// sum, and whether the result also reaches the speakers.
//
// Buses exist so that what leaves the machine and what the operator hears can
// differ -- a stream carries the programme while the desk monitors something
// else -- and so that a mix can be rendered at all without a playback device
// open, which is what a card-clocked output (SDI) requires.
class PH_API PhAudioBus {
public:
  explicit PhAudioBus(std::string name);
  ~PhAudioBus();

  PhAudioBus(const PhAudioBus &) = delete;
  PhAudioBus &operator=(const PhAudioBus &) = delete;

  const std::string &name() const { return _name; }

  void setGain(float gain) { _gain = gain; }
  float gain() const { return _gain; }

  // Whether this bus's output is also summed into the master mix (i.e. heard).
  // False for a bus that only feeds an output. The master bus ignores this.
  void setToMaster(bool toMaster) { _toMaster = toMaster; }
  bool toMaster() const { return _toMaster; }

  // Processor chain run over this bus's sum, before it goes anywhere. Built
  // whole and handed over; the running one is never edited. Shared because the
  // mix snapshot the audio thread is using keeps the old one alive until it is
  // done with it.
  void setChain(std::unique_ptr<PhAudioChain> chain);
  const std::shared_ptr<PhAudioChain> &chain() const { return _chain; }

  // Sources and taps stay owned by their callers and must outlive the bus's use
  // of them. Control thread only; the audio thread sees the published snapshot.
  void addSource(PhAudioSource *source);
  void removeSource(PhAudioSource *source);
  const std::vector<PhAudioSource *> &sources() const { return _sources; }

  void addTap(PhAudioTap *tap);
  void removeTap(PhAudioTap *tap);
  const std::vector<PhAudioTap *> &taps() const { return _taps; }

private:
  std::string _name;
  float _gain = 1.0f;
  bool _toMaster = true;
  std::shared_ptr<PhAudioChain> _chain;
  std::vector<PhAudioSource *> _sources; // control thread
  std::vector<PhAudioTap *> _taps;       // control thread
};
