#pragma once

#include "core/PhDiagnostic.hpp"
#include "core/PhRef.hpp"
#include "graph/PhSignalSettingsNode.hpp"
#include "reflection/PhApi.hpp"

#include <memory>
#include <span>

class PhAudioClipResource;

// A clip as an oscillator: it is cut into rows, each of them is one turn of a
// waveform, and `rowPosition` goes from the first to the last. Moved while it
// sounds, the tone changes its colour and not its pitch.
//
// `fm` and `pm` are as an Oscillator's. With a signal at `phase` it does not
// turn by itself: 0 is the beginning of a row and 1 its end. Rows may also be
// as long as the beats of a loop, one for each step of a slow Phasor.
class PH_API PhSignalWavetableNode : public PhSignalSettingsNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhSignalWavetableNode();
  ~PhSignalWavetableNode() override;

  PhRef<PhAudioClipResource> clip() const;
  void setClip(PhRef<PhAudioClipResource> clip);
  // How long a row is, in samples; 0 cuts what there is into so many `rows`.
  int rowLength() const;
  void setRowLength(int samples);
  int rows() const;
  void setRows(int count);
  // The part of the clip that is cut, in seconds; an end of 0 is its own.
  float start() const;
  void setStart(float seconds);
  float end() const;
  void setEnd(float seconds);

  float frequency() const { return setting(0); }
  void setFrequency(float hertz) {
    setSetting(0, hertz, -48000.0f, 48000.0f, "frequency");
  }
  // 0 is the first row and 1 the last. What comes in there is added.
  float rowPosition() const { return setting(1); }
  void setRowPosition(float position) {
    setSetting(1, position, 0.0f, 1.0f, "rowPosition");
  }
  // Between two rows it is between what they are.
  bool blend() const { return setting(2) != 0.0f; }
  void setBlend(bool blend) {
    setSetting(2, blend ? 1.0f : 0.0f, 0.0f, 1.0f, "blend");
  }
  float amplitude() const { return setting(3); }
  void setAmplitude(float amplitude) {
    setSetting(3, amplitude, 0.0f, 100.0f, "amplitude");
  }

  // Into how many rows it is cut.
  PhDiagnostic status() const;

  std::unique_ptr<PhAudioProcessor>
  createProcessor(const PhAudioProcessSetup &setup) const override;
  int outputPortChannels(int output, std::span<const int> inputs,
                         int deviceChannels) const override;
  uint64_t processorSignature() const override;
};
