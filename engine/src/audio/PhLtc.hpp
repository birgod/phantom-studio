#pragma once

#include "audio/device/PhAudioSource.hpp"
#include "core/PhTimecode.hpp"
#include "reflection/PhApi.hpp"

#include <array>
#include <cstdint>
#include <mutex>

class PhAudioServer;

// Linear timecode (SMPTE ST 12-1): a timecode written as sound.
//
// Each frame is 80 bits in biphase mark -- every bit cell begins with a
// transition and a 1 has another in its middle -- so the signal carries its
// own clock and reads the same at any speed, upside down, and backwards.
// Bits 0..63 hold the label (BCD) and 32 user bits; 64..79 are the sync word
// 0011111111111101, which also says which way the tape is running.
//
// Written here rather than taken from libltc (LGPL): the whole of it is a
// bit layout and a zero-crossing counter.

// One frame's 64 data bits, bit 0 (first sent) in the lowest place. The
// polarity bit is set so that every frame starts with the same edge.
PH_API uint64_t phLtcPack(const PhTimecode &timecode, bool colorFrame = false,
                          bool clockFlag = false);
// The label, user bits and flags in a frame's data bits. The rate is not in
// the bits: it comes back as `rate`, with drop-frame from the frame's flag.
// False when a digit is out of range.
PH_API bool phLtcUnpack(uint64_t data, PhTimecode &timecode,
                        PhFrameRate rate = PhFrameRate::Fps_30,
                        bool *colorFrame = nullptr, bool *clockFlag = nullptr);

// A frame read off the signal.
struct PhLtcFrame {
  PhTimecode timecode;  // its rate is the decoder's guess (nominalFps)
  bool reverse = false; // the signal was running backwards
  bool colorFrame = false;
  bool clockFlag = false; // the user bits are a clock's (BGF1)
  // Where the frame begins in the stream, in samples from the first one
  // written: the leading edge of bit 0 -- running backwards, the end of the
  // last bit to arrive. Fractional (the crossing is interpolated).
  double startSample = 0.0;
  // How many samples the frame took: the speed it was played at.
  double lengthSamples = 0.0;
};

// Reads LTC from a stream of samples. Realtime-safe: write() neither blocks
// nor allocates, so it can run in an audio callback.
//
// The bit period is followed as it changes, so a varispeed or a scrub reads
// (from about a tenth of real time to several times it), and a gap in the
// signal is waited out. The rate is what the labels count to: until a second
// has rolled over it is the nearest of 24 / 25 / 30 to the speed heard.
class PH_API PhLtcDecoder {
public:
  explicit PhLtcDecoder(double sampleRate);

  // Mono samples, `stride` apart (to read one channel of an interleaved block).
  void write(const float *samples, int count, int stride = 1);
  // The next frame read, oldest first. False when there is none.
  bool next(PhLtcFrame &frame);

  // Frames a second the labels count to (24, 25, 30), 0 before any frame.
  int nominalFps() const;
  // Samples written so far.
  int64_t samplesWritten() const { return _sample; }
  // Frames that failed (a digit out of range), since reset().
  int rejected() const { return _rejected; }
  void reset();

private:
  void transition(double at);
  void bit(int value, double start, double end);
  void frameEnded(bool reverse, double end);

  double _sampleRate;
  int64_t _sample = 0;

  // Conditioning.
  float _dc = 0.0f;
  float _envelope = 0.0f;
  float _previous = 0.0f;
  bool _high = false;
  double _lastCrossing = 0.0;
  bool _armed = false; // seen one transition

  // Biphase.
  double _lastTransition = 0.0;
  double _period = 0.0; // samples a bit
  bool _halfPending = false;
  double _halfStart = 0.0;
  bool _gap = false; // the last interval was a gap
  int _sameRun = 0;
  int _lastBit = -1;

  // The last 80 bits, oldest first, with when each began.
  std::array<uint8_t, 80> _bits{};
  std::array<double, 80> _starts{};
  int _count = 0;

  // Rate.
  int _maxFrame = -1;
  int _lastFrameLabel = -1;
  int _lastSecond = -1;
  int _nominal = 0;
  int _rejected = 0;

  static constexpr int kQueue = 32;
  std::array<PhLtcFrame, kQueue> _queue{};
  int _head = 0;
  int _size = 0;
};

// Writes LTC. Stateless in time: the signal at a position (in frames since
// 00:00:00:00, fractional) is the same however it got there, so a jump, a
// change of speed or running backwards needs nothing special -- every frame
// starts on the same edge, so any frame may follow any other.
class PH_API PhLtcEncoder {
public:
  explicit PhLtcEncoder(double sampleRate);

  void setRate(PhFrameRate rate, bool dropFrame, float customFps = 30.0f);
  PhFrameRate rate() const { return _rate; }
  bool dropFrame() const { return _dropFrame; }
  // Peak amplitude, linear.
  void setLevel(float level) { _level = level; }
  float level() const { return _level; }
  // 10 to 90 % of an edge. SMPTE asks 40 us +- 10.
  void setRiseTime(double seconds);
  void setUserBits(uint32_t bits) { _userBits = bits; }

  // `count` samples (mono, `stride` apart), the first at frame position
  // `position`, each `step` frames after the one before (1/samples-a-frame at
  // real time; negative runs backwards).
  void render(float *out, int count, double position, double step,
              int stride = 1);

  // Samples one frame takes at real time.
  double samplesPerFrame() const;

private:
  struct Cells {
    int64_t frame = INT64_MIN;
    std::array<int8_t, 160> level{}; // each half bit
  };
  const Cells &cellsOf(int64_t frame);

  double _sampleRate;
  PhFrameRate _rate = PhFrameRate::Fps_30;
  bool _dropFrame = false;
  float _customFps = 30.0f;
  float _level = 0.5f;
  double _edgeWidth = 0.0; // samples
  uint32_t _userBits = 0;
  std::array<Cells, 2> _cells;
  int _nextCells = 0;
};

/**
 * @brief LTC as a sound in the mix
 *
 * Generated in the mix thread on the mix clock, so a frame begins on the
 * sample it should. Where the code is comes from follow(): frame `position`
 * at mix frame `mixFrame`, moving at `speed` (1 = real time). The caller --
 * the LTC Generator node -- says this again whenever what it follows moves
 * otherwise than the source would have counted on its own (a locate, a
 * change of speed, drift past half a frame), and from then the code counts
 * on by itself. Stopped, it is silent: a stopped tape machine sends nothing.
 */
class PH_API PhLtcSource : public PhAudioSource {
public:
  // `clock` gives the mix frame; null counts the frames read instead (tests).
  PhLtcSource(double sampleRate, const PhAudioServer *clock);

  void setRate(PhFrameRate rate, bool dropFrame, float customFps = 30.0f);
  void setLevel(float level);
  void setUserBits(uint32_t bits);
  void follow(int64_t mixFrame, double position, double speed, bool running);
  // Where the code is at `mixFrame`, by the last follow(). Frames.
  double positionAt(int64_t mixFrame) const;
  bool running() const;

  int read(float *out, int frames, int channels) override;

private:
  struct Anchor {
    int64_t mixFrame = 0;
    double position = 0.0;
    double speed = 0.0;
    bool running = false;
    PhFrameRate rate = PhFrameRate::Fps_30;
    bool dropFrame = false;
    float customFps = 30.0f;
    float level = 0.3f;
    uint32_t userBits = 0;
  };
  void store(const Anchor &anchor);

  const PhAudioServer *_clock;
  double _sampleRate;
  int64_t _counted = 0; // without a clock
  // Written by the caller, read by the mix thread, which never waits for it:
  // busy, it goes on with what it read last.
  mutable std::mutex _mutex;
  Anchor _anchor;
  Anchor _seen;          // mix thread
  PhLtcEncoder _encoder; // mix thread
  std::array<float, 1024> _mono{};
};
