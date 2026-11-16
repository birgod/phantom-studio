#pragma once

#include "reflection/PhApi.hpp"
#include "scene/PhFrameRate.hpp"

#include <cstdint>
#include <string>

// SMPTE ST 12 timecode: a frame's label, HH:MM:SS:FF, at a frame rate.
//
// A label is not a time. At 29.97 non-drop the label 01:00:00:00 is reached
// 3.6 s after an hour of real time; drop-frame skips labels (two a minute,
// except every tenth minute) so that it stays with the clock. So the label and
// the frame it names are kept apart: toFrameNumber() counts frames from
// 00:00:00:00, and toSeconds() is that count at the exact rate.
//
// The day wraps: 23:59:59:29 is followed by 00:00:00:00, and every frame
// number is taken modulo a day.
class PH_API PhTimecode {
public:
  PhTimecode() = default;
  PhTimecode(int hours, int minutes, int seconds, int frames,
             PhFrameRate rate = PhFrameRate::Fps_30, bool dropFrame = false);

  // ── The label ─────────────────────────────────────────────────────────────
  int hours() const { return _hours; }
  int minutes() const { return _minutes; }
  int seconds() const { return _seconds; }
  int frames() const { return _frames; }
  void setHours(int hours) { _hours = hours; }
  void setMinutes(int minutes) { _minutes = minutes; }
  void setSeconds(int seconds) { _seconds = seconds; }
  void setFrames(int frames) { _frames = frames; }

  PhFrameRate rate() const { return _rate; }
  void setRate(PhFrameRate rate) { _rate = rate; }
  // Fps_Custom's rate.
  float customFps() const { return _customFps; }
  void setCustomFps(float fps) { _customFps = fps; }
  // Only 29.97 and 59.94 drop labels; anywhere else the flag is ignored.
  bool dropFrame() const { return _dropFrame; }
  void setDropFrame(bool dropFrame) { _dropFrame = dropFrame; }
  bool isDropFrame() const; // the flag, where the rate has drop-frame

  // The 32 user bits LTC and VITC carry beside the label, first group in the
  // low nibble.
  uint32_t userBits() const { return _userBits; }
  void setUserBits(uint32_t bits) { _userBits = bits; }

  // ── The rate ──────────────────────────────────────────────────────────────
  // Frames counted in a second of the label: 30 at 29.97, 24 at 23.976.
  int nominalFps() const;
  // The exact rate the frames run at.
  PhFrameRatio ratio() const;
  // Labels skipped at the start of each minute but every tenth: 2 at 29.97,
  // 4 at 59.94, 0 without drop-frame.
  int droppedLabels() const;
  int64_t framesPerDay() const;

  // ── Counting ──────────────────────────────────────────────────────────────
  // A label that names a frame: every field in range, and not one drop-frame
  // skips.
  bool isValid() const;
  // Frames since 00:00:00:00.
  int64_t toFrameNumber() const;
  static PhTimecode fromFrameNumber(int64_t frame,
                                    PhFrameRate rate = PhFrameRate::Fps_30,
                                    bool dropFrame = false,
                                    float customFps = 30.0f);
  // Seconds since 00:00:00:00 at the exact rate.
  double toSeconds() const;
  // The frame that is showing at `seconds`.
  static PhTimecode fromSeconds(double seconds,
                                PhFrameRate rate = PhFrameRate::Fps_30,
                                bool dropFrame = false,
                                float customFps = 30.0f);
  // This many frames on (back, when negative), across the day.
  PhTimecode plusFrames(int64_t frames) const;
  // Frames from `other` to this, the short way round the day.
  int64_t framesSince(const PhTimecode &other) const;

  // ── Text ──────────────────────────────────────────────────────────────────
  // "01:00:00:00"; drop-frame "01:00:00;00".
  std::string toString() const;
  // Reads "HH:MM:SS:FF". A ';' or '.' before the frames says drop-frame (it
  // stays as `dropFrame` says otherwise); fewer fields fill from the right
  // ("10:00" is ten seconds), and spaces are ignored. Invalid
  // (isValid() == false) when it is not a label at this rate.
  static PhTimecode fromString(const std::string &text,
                               PhFrameRate rate = PhFrameRate::Fps_30,
                               bool dropFrame = false);

  // Same label at the same rate (user bits aside).
  bool operator==(const PhTimecode &other) const;
  bool operator!=(const PhTimecode &other) const { return !(*this == other); }

private:
  int _hours = 0;
  int _minutes = 0;
  int _seconds = 0;
  int _frames = 0;
  PhFrameRate _rate = PhFrameRate::Fps_30;
  float _customFps = 30.0f;
  bool _dropFrame = false;
  uint32_t _userBits = 0;
};

// Which rate a label counted to `nominalFps` a second runs at, given whether
// it drops labels and whether it was measured running 1000/1001 slow: the
// guess a reader makes of what LTC says, where 30 and 29.97 non-drop differ
// only in speed.
PH_API PhFrameRate phGuessTimecodeRate(int nominalFps, bool dropFrame,
                                       bool pulledDown);

// The rates a timecode signal is sent at, rate and drop-frame as one choice:
// what LTC and Art-Net carry (SMPTE ST 12-1 has nothing faster in LTC).
enum class PhTimecodeRate {
  Fps_2398,
  Fps_24,
  Fps_25,
  Fps_2997_Drop,
  Fps_2997,
  Fps_30,
};
PH_API PhFrameRate phTimecodeFrameRate(PhTimecodeRate rate);
PH_API bool phTimecodeDropFrame(PhTimecodeRate rate);
// The nearest choice for a rate: 59.94 is sent as 29.97, 50 as 25.
PH_API PhTimecodeRate phTimecodeRateOf(PhFrameRate rate, bool dropFrame);
