#pragma once

#include "graph/PhSignalGraphNode.hpp"
#include "reflection/PhApi.hpp"

#include <memory>
#include <string>

// Records what comes in to a WAV file, from `start` to `stop`. It listens: it
// records with nothing else wired on.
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
  void onStop() override;
};
