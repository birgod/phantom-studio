#pragma once

#include "audio/PhVoiceDetector.hpp"
#include "reflection/PhApi.hpp"
#include "scene/graph/PhGraphNode.hpp"

#include <cstdint>
#include <memory>
#include <string>

// What tells speech from the rest, wired into a Voice Activity node's
// `detector`. The engine has one (Energy Detector); a plugin derives one per
// detector it brings (Silero, in PhantomWhisper) and says what it can be told
// as the node's own properties.
class PH_API PhVoiceDetectorNode : public PhGraphNode {
private:
  float _threshold = 0.5f;
  uint64_t _version = 0;

public:
  PhVoiceDetectorNode();

  // How sure the detector must be that it is speech (0..1).
  float threshold() const { return _threshold; }
  void setThreshold(float threshold);

  // A detector for one stream, as the properties are now; null with `error`
  // saying why. On the graph thread.
  virtual std::unique_ptr<PhVoiceDetector>
  createDetector(std::string &error) const = 0;
  // Goes up whenever what createDetector() makes would change.
  uint64_t version() const { return _version; }

protected:
  void detectorChanged() { ++_version; }
};

PH_API PhVoiceDetectorNode *
phWiredVoiceDetector(const PhGraphNode &node,
                     const std::string &input = "detector");
