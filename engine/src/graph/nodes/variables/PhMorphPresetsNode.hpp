#pragma once

#include "graph/PhGraphNode.hpp"
#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"

#include <memory>
#include <vector>

class PhVariablesPresetResource;

// What says how much of each preset there is.
enum class PhPresetMorphMode {
  // Each preset has a place, and the closer `position` is to it the more of it
  // there is: all of it there, half of each half way between two.
  Position,
  // An input for each: "weight1", "weight2" and on.
  Weights,
};

// Sets the variables to a mix of several Variables Presets, whenever its inputs
// change: a crossfader between two looks, a pad with a look in each corner.
// Between those changes it sets nothing, so that others may.
class PH_API PhMorphPresetsNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhMorphPresetsNode();
  ~PhMorphPresetsNode() override;

  std::vector<std::shared_ptr<PhVariablesPresetResource>> presets() const;
  void setPresets(
      const std::vector<std::shared_ptr<PhVariablesPresetResource>> &presets);
  PhPresetMorphMode mode() const;
  void setMode(PhPresetMorphMode mode);
  // In the order of the presets. One without is in the row 0, 1, 2 ... along
  // x, by its number.
  std::vector<PhVector2f> positions() const;
  void setPositions(const std::vector<PhVector2f> &positions);

  void process() override;

private:
  void syncPins();
};
