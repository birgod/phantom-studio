#pragma once

#include "core/PhRef.hpp"
#include "core/PhTransportProvider.hpp"
#include "graph/PhSignalSettingsNode.hpp"
#include "reflection/PhApi.hpp"

#include <memory>

class PhAudioClipResource;

// An audio clip played into the patch, at any speed, backwards too, round a
// part of it if wanted. It is told what to do as an Audio Player is, and
// started by one pulse with others it starts on the same sample.
//
// What comes in at `modulation` is added to the speed. With something wired to
// `scrub` it is not played but read: 0 is the start of the clip and 1 its end,
// so a Phasor there makes the clip a waveform.
//
// A note at `notes` plays it from the beginning of its part, on the note's own
// sample and as hard as the note is: a drum of a sequencer.
class PH_API PhSignalClipPlayerNode : public PhSignalSettingsNode,
                                      public PhTransportProvider {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhSignalClipPlayerNode();
  ~PhSignalClipPlayerNode() override;

  PhRef<PhAudioClipResource> clip() const;
  void setClip(PhRef<PhAudioClipResource> clip);

  // 1 is as it was recorded, 2 twice as fast, below 0 backwards.
  float rate() const { return setting(0); }
  void setRate(float rate) { setSetting(0, rate, -64.0f, 64.0f, "rate"); }
  float volume() const { return setting(1); }
  void setVolume(float volume) {
    setSetting(1, volume, 0.0f, 100.0f, "volume");
  }
  bool loop() const { return setting(2) != 0.0f; }
  void setLoop(bool loop) {
    setSetting(2, loop ? 1.0f : 0.0f, 0.0f, 1.0f, "loop");
  }
  // The part that is played, in seconds; an end of 0 is the clip's own.
  float loopStart() const { return setting(3); }
  void setLoopStart(float seconds) {
    setSetting(3, seconds, 0.0f, 1e6f, "loopStart");
  }
  float loopEnd() const { return setting(4); }
  void setLoopEnd(float seconds) {
    setSetting(4, seconds, 0.0f, 1e6f, "loopEnd");
  }
  // Another speed at the same pitch, and another pitch at the same speed.
  bool keepPitch() const { return setting(6) != 0.0f; }
  void setKeepPitch(bool keep) {
    setSetting(6, keep ? 1.0f : 0.0f, 0.0f, 1.0f, "keepPitch");
  }
  float pitch() const { return setting(7); }
  void setPitch(float semitones) {
    setSetting(7, semitones, -48.0f, 48.0f, "pitch");
  }
  // How fast what was recorded is: it then goes with the music. 0 does not.
  float tempo() const { return setting(8); }
  void setTempo(float beatsPerMinute) {
    setSetting(8, beatsPerMinute, 0.0f, 1000.0f, "tempo");
  }
  // Goes on without a sound: the pin of that name.
  bool mute() const { return setting(5) != 0.0f; }
  void setMute(bool mute) {
    setSetting(5, mute ? 1.0f : 0.0f, 0.0f, 1.0f, "mute");
  }
  bool playOnStart() const;
  void setPlayOnStart(bool playOnStart);
  // The line of the music a pulse waits for (PhGraphTransportControl).
  const std::string &quantize() const;
  void setQuantize(const std::string &quantize);
  std::string quantizeOptions() const;

  void process() override;
  PhTransport *transport() override;

  std::unique_ptr<PhAudioProcessor>
  createProcessor(const PhAudioProcessSetup &setup) const override;
  int outputChannels(int inputChannels, int deviceChannels) const override;
  uint64_t processorSignature() const override;

protected:
  void onStart() override;
  void onStop() override;
};
