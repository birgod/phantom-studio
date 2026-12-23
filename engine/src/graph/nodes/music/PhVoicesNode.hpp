#pragma once

#include "audio/dsp/PhAudioParameters.hpp"
#include "audio/dsp/PhAudioVoices.hpp"
#include "core/PhDiagnostic.hpp"
#include "graph/PhStartableNode.hpp"
#include "reflection/PhApi.hpp"

#include <atomic>
#include <cstdint>
#include <memory>

// An instrument that plays chords: what is in it plays one note, and is there
// once for each that sounds. Its pins are what the Graph Input and Output in it
// declare, as a Group's are, `notes (events)` and `out (signal)` to begin with.
//
// Its nodes are drawn, set and stepped once: a knob turned in it turns in every
// voice. Only the sound of them is made many times over
// (PhAudioVoicesProcessor).
class PH_API PhVoicesNode : public PhStartableNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  static constexpr int kMostVoices = 64;

  PhVoicesNode();
  ~PhVoicesNode() override;

  int voices() const;
  void setVoices(int count);
  PhVoiceStealing stealing() const;
  void setStealing(PhVoiceStealing stealing);
  // Whether the pedals do what a piano's do: sustain (controller 64),
  // sostenuto (66) and soft (67).
  bool pedal() const;
  void setPedal(bool pedal);
  // The longest silence in the sound of a note that has ended: after it, the
  // voice rests.
  float tail() const;
  void setTail(float seconds);
  // Every voice on channels of its own, rather than all of them mixed.
  bool isApart() const;
  void setApart(bool apart);

  // How many run now.
  int playing() const;
  // Why it could not sound as it is.
  PhDiagnostic status() const;

  // For the chain builder. What changes the signature is built anew; the rest
  // are numbers it reads.
  uint64_t voicesSignature() const;
  std::shared_ptr<const PhAudioParameters> voicesParameters() const;
  std::shared_ptr<std::atomic<int>> playingCount() const;

  const PhGraphSignature &signature() const override { return ownSignature(); }
  void process() override {}
  void rebindInterface() override;
  void contentsDeclared() override;

protected:
  bool playsDriven() const override { return true; }
  std::vector<std::string_view> runInputs() const override { return {}; }
  std::vector<std::string_view> runOutputs() const override { return {}; }
};
