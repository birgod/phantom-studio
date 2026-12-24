#pragma once

#include "core/PhRef.hpp"
#include "graph/PhSignalGraphNode.hpp"
#include "reflection/PhApi.hpp"

#include <memory>
#include <string>

class PhAudioClipResource;

// Records what comes in to a WAV file, or to an Audio Clip that is played while
// the scene is, from `start` to `stop`. It listens: it records with nothing
// else wired on.
//
// It may remember what came in just before (`before`): a take then begins so
// much earlier, and `capture` writes that alone, which nobody had to start.
//
// A clip is only this run's: one of a file is that file again when the scene
// stops.
//
// ⚠️ A file of that name is replaced. {} in the path is the time it was started
// at, which keeps every take.
class PH_API PhSignalRecorderNode : public PhSignalGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhSignalRecorderNode();
  ~PhSignalRecorderNode() override;

  const std::string &path() const;
  void setPath(const std::string &path);
  // In place of the file. It is the take once that is done; until then whoever
  // plays it plays the one before.
  PhRef<PhAudioClipResource> clip() const;
  void setClip(PhRef<PhAudioClipResource> clip);
  // How long a take is, to the sample; 0 is until `stop`.
  double duration() const;
  void setDuration(double seconds);
  // Seconds of what came before `start` that are in a take as well, on top of
  // its duration.
  double before() const;
  void setBefore(double seconds);
  // How many channels the file has. One that comes in is recorded on all.
  int channels() const;
  void setChannels(int channels);
  bool isRecording() const;

  void process() override;

  std::unique_ptr<PhAudioProcessor>
  createProcessor(const PhAudioProcessSetup &setup) const override;
  bool isListener() const override { return true; }
  uint64_t processorSignature() const override;

protected:
  void onStart() override;
  void onStop() override;
};
