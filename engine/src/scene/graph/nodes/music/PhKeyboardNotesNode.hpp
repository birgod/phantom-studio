#pragma once

#include "graph/PhSignalGraphNode.hpp"
#include "reflection/PhApi.hpp"

#include <memory>
#include <string>

// What is played on a Keyboard control, as notes for the sound: from the
// keyboard's thread to the mix, with no frame of the picture between.
class PH_API PhKeyboardNotesNode : public PhSignalGraphNode {
private:
  std::string _targetId;

public:
  PhKeyboardNotesNode();
  ~PhKeyboardNotesNode() override;

  // The layer the keyboard is on, or the keyboard itself.
  const std::string &targetId() const { return _targetId; }
  void setTargetId(const std::string &id);

  std::unique_ptr<PhAudioProcessor>
  createProcessor(const PhAudioProcessSetup &setup) const override;
  uint64_t processorSignature() const override;
};
