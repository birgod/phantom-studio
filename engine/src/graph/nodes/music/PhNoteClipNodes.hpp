#pragma once

#include "core/PhRef.hpp"
#include "graph/PhSignalSettingsNode.hpp"
#include "reflection/PhApi.hpp"

#include <memory>
#include <string>

class PhNoteClipResource;

// Plays the notes of a MIDI file, in time with the musical clock: where the
// clock is, there it is in the file. So it starts, stops and goes as fast as
// everything else that keeps time.
class PH_API PhNoteClipPlayerNode : public PhSignalSettingsNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhNoteClipPlayerNode();
  ~PhNoteClipPlayerNode() override;

  PhRef<PhNoteClipResource> clip() const;
  void setClip(PhRef<PhNoteClipResource> clip);
  // Round and round, in whole bars.
  bool loop() const { return setting(0) != 0.0f; }
  void setLoop(bool loop) {
    setSetting(0, loop ? 1.0f : 0.0f, 0.0f, 1.0f, "loop");
  }
  // Where in the music it begins: "8 bars".
  const std::string &startsAt() const;
  void setStartsAt(const std::string &length);
  std::string startsAtOptions() const;
  // Only one of them, counted from 1; 0 is all.
  int track() const;
  void setTrack(int track);
  int channel() const;
  void setChannel(int channel);
  // The music goes as fast as the file says, and has its bars.
  bool leadsTempo() const;
  void setLeadsTempo(bool leads);

  void process() override;

  std::unique_ptr<PhAudioProcessor>
  createProcessor(const PhAudioProcessSetup &setup) const override;
  uint64_t processorSignature() const override;
};

// Writes what is played to a MIDI file, from `start` to `stop`. With the music
// playing, a bar of the file is a bar of the music.
//
// `capture` writes what was played just before, whether or not it was being
// recorded: back to where nothing was heard for kRest seconds, and no further
// than `keeps`.
//
// ⚠️ A file of that name is replaced. {} in the path is the time it was started
// at, which keeps every take.
class PH_API PhNoteRecorderNode : public PhSignalSettingsNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhNoteRecorderNode();
  ~PhNoteRecorderNode() override;

  const std::string &path() const;
  void setPath(const std::string &path);
  bool isRecording() const;
  // Seconds that are remembered for `capture`; 0 is nothing.
  double keeps() const;
  void setKeeps(double seconds);
  static constexpr double kRest = 20.0;

  void process() override;

  std::unique_ptr<PhAudioProcessor>
  createProcessor(const PhAudioProcessSetup &setup) const override;
  bool isListener() const override { return true; }

protected:
  void onStart() override;
  void onStop() override;
};
