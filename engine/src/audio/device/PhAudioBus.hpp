#pragma once

#include "reflection/PhApi.hpp"

#include <array>
#include <atomic>
#include <cstddef>
#include <memory>
#include <string>
#include <vector>

class PhAudioChain;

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

  // Audio thread. Interleaved frames, `channels` wide; drops the oldest when
  // full. A mix of another width than the tap's is placed channel for channel:
  // what the tap has beyond it is silence, and what the mix has beyond the tap
  // is not carried. A consumer sized its stream once, when it attached, and
  // the bus may be given a different width afterwards.
  void write(const float *frames, int frameCount, int channels);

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

// How loud each channel of a mix is right now.
//
// Written a block at a time by whatever renders the mix and read by anything
// that wants to show it -- a settings page, a tool asked whether sound is
// coming out. The peak falls back on its own between blocks, so a reader does
// not have to reset it and two readers do not take each other's readings.
class PH_API PhAudioMeter {
public:
  // More than this many channels are mixed but not metered.
  static constexpr int kMaxChannels = 64;

  // Audio thread. Interleaved frames, `channels` wide.
  void measure(const float *frames, int frameCount, int channels,
               int sampleRate);

  // Any thread. The linear peak of the first `channels` channels.
  std::vector<float> levels(int channels) const;

  // Nothing is being rendered any more, so nothing would bring the peaks down.
  void clear();

private:
  std::array<std::atomic<float>, kMaxChannels> _peak{};
};

// What a project says about one bus. The mixer has the master mix and exactly
// the buses declared this way (PhAudioServer::setBusLayout); a source or an
// output names one of them, and a name nobody declared is the master mix.
struct PH_API PhAudioBusConfig {
  std::string name;
  // How wide the mix is. 0 follows the master mix, which follows the device.
  int channels = 0;
  float gain = 1.0f;
  // Whether it is also summed into the master mix, i.e. heard at the desk.
  bool toMaster = true;

  bool operator==(const PhAudioBusConfig &) const = default;
};

// One bus sent to the output device: its channels, in order, onto the device's
// channels starting at `channel`.
//
// This is where a mix meets hardware. A bus says how wide it is and nothing
// about speakers; a route says which of the interface's outputs carry it. What
// falls past the device's last channel is not sent -- the project was patched
// for an interface this machine does not have, which is a state to show rather
// than an error.
struct PH_API PhAudioRoute {
  // The bus, by name. Empty is the master mix.
  std::string bus;
  // The device channel the bus's first channel lands on, counted from 0.
  int channel = 0;
  float gain = 1.0f;
  // Which output's device, by name. Empty is the main output. Last, because
  // most routes go there and say nothing.
  std::string output;

  bool operator==(const PhAudioRoute &) const = default;
};

// One mix: an optional processor chain over the sum of what is assigned to it,
// and whether the result also reaches the speakers.
//
// Buses exist so that what leaves the machine and what the operator hears can
// differ -- a stream carries the programme while the desk monitors something
// else -- and so that a mix can be rendered at all without a playback device
// open, which is what a card-clocked output (SDI) requires.
//
// A bus does not list its sources or its taps. Those name a bus, and
// PhAudioServer resolves the names each time the mix is published -- so a bus
// declared after its sources asked for it still gets them, and one that is
// removed hands them back to the master mix without anybody moving them.
class PH_API PhAudioBus {
public:
  explicit PhAudioBus(std::string name);
  ~PhAudioBus();

  PhAudioBus(const PhAudioBus &) = delete;
  PhAudioBus &operator=(const PhAudioBus &) = delete;

  const std::string &name() const { return _name; }

  // How many channels the mix has. 0 follows the master mix. Sources are read
  // at this width and the chain runs at it; the master mix ignores it, because
  // its width is the device's.
  void setChannels(int channels) { _channels = channels > 0 ? channels : 0; }
  int channels() const { return _channels; }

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

  // What the bus produced, after its chain and gain. Shared for the reason the
  // chain is: the mix that is being rendered writes it.
  const std::shared_ptr<PhAudioMeter> &meter() const { return _meter; }

private:
  std::string _name;
  int _channels = 0;
  float _gain = 1.0f;
  bool _toMaster = true;
  std::shared_ptr<PhAudioChain> _chain;
  std::shared_ptr<PhAudioMeter> _meter = std::make_shared<PhAudioMeter>();
};
