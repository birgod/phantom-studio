#pragma once

#include "core/PhDiagnostic.hpp"
#include "graph/PhSignalSettingsNode.hpp"
#include "reflection/PhApi.hpp"

#include <memory>

// Between pictures and sound.

// A picture read as a sound is: `x` and `y` say where, from 0 to 1 across it
// and down it, for every sample. Under a Phasor at `x` each row is a waveform,
// and `y` goes from one to the next; under two slow ones it is what a finger
// feels that goes over it. The next picture of a video is heard at once.
class PH_API PhSignalImageNode : public PhSignalSettingsNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhSignalImageNode();
  ~PhSignalImageNode() override;

  // Where, with nothing wired; what is, is added.
  float x() const { return setting(0); }
  void setX(float x) { setSetting(0, x, -1.0f, 1.0f, "x"); }
  float y() const { return setting(1); }
  void setY(float y) { setSetting(1, y, -1.0f, 1.0f, "y"); }
  // The right edge is followed by the left; off, it ends there.
  bool wrap() const { return setting(2) != 0.0f; }
  void setWrap(bool wrap) {
    setSetting(2, wrap ? 1.0f : 0.0f, 0.0f, 1.0f, "wrap");
  }
  // What lies between the pixels, rather than steps from one to the next.
  bool smooth() const { return setting(3) != 0.0f; }
  void setSmooth(bool smooth) {
    setSetting(3, smooth ? 1.0f : 0.0f, 0.0f, 1.0f, "smooth");
  }
  // From -1 to 1, as a sound is, rather than from 0. A picture of floats has
  // its numbers as they are.
  bool bipolar() const { return setting(4) != 0.0f; }
  void setBipolar(bool bipolar) {
    setSetting(4, bipolar ? 1.0f : 0.0f, 0.0f, 1.0f, "bipolar");
  }

  // Whether it has a picture it can read.
  PhDiagnostic status() const;

  void process() override;

  int outputPortChannels(int output, std::span<const int> inputs,
                         int deviceChannels) const override;
  std::unique_ptr<PhAudioProcessor>
  createProcessor(const PhAudioProcessSetup &setup) const override;

protected:
  void onStop() override;
};

// Sound drawn into a picture: `in` is how bright, and `x` and `y` are where,
// from 0 to 1 across it and down it. With nothing at `x` the pen goes across by
// itself, and with nothing at `y` a row further each time it has been across.
// So a sound alone fills the picture row by row; a Phasor at `x` puts a turn of
// its waveform into each; and two sounds at `x` and `y` draw a figure.
//
// The graph has the picture once a frame.
class PH_API PhSignalToImageNode : public PhSignalSettingsNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  static constexpr int kLargest = 2048;

  PhSignalToImageNode();
  ~PhSignalToImageNode() override;

  int imageWidth() const;
  void setImageWidth(int width);
  int imageHeight() const;
  void setImageHeight(int height);
  // The numbers as they are, for what reads them, rather than for looking at.
  bool precise() const { return setting(3) != 0.0f; }
  void setPrecise(bool precise);

  // How long once across is, with nothing at `x`; 0 is a pixel a sample.
  float duration() const { return setting(0); }
  void setDuration(float seconds) {
    setSetting(0, seconds, 0.0f, 3600.0f, "duration");
  }
  // -1 is black, 0 grey and 1 white, rather than 0 black.
  bool bipolar() const { return setting(1) != 0.0f; }
  void setBipolar(bool bipolar) {
    setSetting(1, bipolar ? 1.0f : 0.0f, 0.0f, 1.0f, "bipolar");
  }
  // A line from each point to the next.
  bool fill() const { return setting(2) != 0.0f; }
  void setFill(bool fill) {
    setSetting(2, fill ? 1.0f : 0.0f, 0.0f, 1.0f, "fill");
  }
  // How long what was drawn takes to be gone, two thirds of it; 0 stays.
  float fade() const;
  void setFade(float seconds);
  // The newest row is always the lowest, and the others move up.
  bool scroll() const;
  void setScroll(bool scroll);

  void process() override;

  std::unique_ptr<PhAudioProcessor>
  createProcessor(const PhAudioProcessSetup &setup) const override;
  bool isListener() const override { return true; }
  uint64_t processorSignature() const override;

protected:
  void onStart() override;
};
