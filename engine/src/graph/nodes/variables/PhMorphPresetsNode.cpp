#include "graph/nodes/variables/PhMorphPresetsNode.hpp"

#include "graph/PhGraphPort.hpp"
#include "graph/PhNumericValue.hpp"
#include "graph/run/PhGraphParameterPorts.hpp"
#include "reflection/PhReflection.hpp"
#include "resource/control/PhVariablesPresetResource.hpp"

#include <algorithm>
#include <string>

namespace {

std::string weightPin(size_t index) {
  return "weight" + std::to_string(index + 1);
}

// How much there is of each place at `at` (gradient bands): 1 at the place
// itself, 0 at every other, and in a straight line between two of them.
std::vector<double> sharesAt(const PhVector2f &at,
                             const std::vector<PhVector2f> &places) {
  std::vector<double> shares(places.size(), 1.0);
  double whole = 0.0;
  for (size_t i = 0; i < places.size(); ++i) {
    const double x = static_cast<double>(at.x()) - places[i].x();
    const double y = static_cast<double>(at.y()) - places[i].y();
    for (const PhVector2f &other : places) {
      const double dx = static_cast<double>(other.x()) - places[i].x();
      const double dy = static_cast<double>(other.y()) - places[i].y();
      // Two in one place have as much of it each.
      if (const double length = dx * dx + dy * dy; length > 0.0)
        shares[i] = std::min(shares[i], 1.0 - (x * dx + y * dy) / length);
    }
    shares[i] = std::max(shares[i], 0.0);
    whole += shares[i];
  }
  if (whole > 0.0)
    for (double &share : shares)
      share /= whole;
  return shares;
}

} // namespace

struct PhMorphPresetsNode::Impl {
  std::vector<std::shared_ptr<PhVariablesPresetResource>> presets;
  PhPresetMorphMode mode = PhPresetMorphMode::Position;
  std::vector<PhVector2f> positions;
};

PhMorphPresetsNode::PhMorphPresetsNode() : _impl(std::make_unique<Impl>()) {
  setName("Morph Presets");
  setExecutionPolicy(PhGraphExecutionPolicy::OnInputChanged);
  syncPins();
}

PhMorphPresetsNode::~PhMorphPresetsNode() = default;

std::vector<std::shared_ptr<PhVariablesPresetResource>>
PhMorphPresetsNode::presets() const {
  return _impl->presets;
}
void PhMorphPresetsNode::setPresets(
    const std::vector<std::shared_ptr<PhVariablesPresetResource>> &presets) {
  if (_impl->presets == presets)
    return;
  _impl->presets = presets;
  syncPins();
  notifyPropertyChanged("presets");
}

PhPresetMorphMode PhMorphPresetsNode::mode() const { return _impl->mode; }
void PhMorphPresetsNode::setMode(PhPresetMorphMode mode) {
  if (_impl->mode == mode)
    return;
  _impl->mode = mode;
  syncPins();
  notifyPropertyChanged("mode");
}

std::vector<PhVector2f> PhMorphPresetsNode::positions() const {
  return _impl->positions;
}
void PhMorphPresetsNode::setPositions(
    const std::vector<PhVector2f> &positions) {
  _impl->positions = positions;
  notifyPropertyChanged("positions");
}

void PhMorphPresetsNode::syncPins() {
  std::vector<PhGraphParameter> pins;
  if (_impl->mode == PhPresetMorphMode::Position)
    pins.push_back({.name = "position", .type = "vec2"});
  else
    for (size_t i = 0; i < _impl->presets.size(); ++i)
      pins.push_back({.name = weightPin(i), .type = "number"});
  phSyncParameterPorts(*this, PhGraphPortDirection::Input, pins, {},
                       PhAbsentPin::KeepWired);
}

void PhMorphPresetsNode::process() {
  std::vector<double> amounts;
  if (_impl->mode == PhPresetMorphMode::Position) {
    const auto at = PhNumericValue::from(findInput("position")->value());
    if (!at || at->count() != 2 || !at->isFinite())
      return;
    std::vector<PhVector2f> places = _impl->positions;
    for (size_t i = places.size(); i < _impl->presets.size(); ++i)
      places.emplace_back(static_cast<float>(i), 0.0f);
    places.resize(_impl->presets.size());
    amounts = sharesAt(PhVector2f(static_cast<float>(at->numbers[0]),
                                  static_cast<float>(at->numbers[1])),
                       places);
  } else {
    for (size_t i = 0; i < _impl->presets.size(); ++i) {
      const auto amount =
          PhNumericValue::from(findInput(weightPin(i))->value());
      amounts.push_back(amount && amount->count() == 1 ? amount->numbers[0]
                                                       : 0.0);
    }
  }
  std::vector<PhVariablesPresetResource::Share> shares;
  for (size_t i = 0; i < amounts.size(); ++i)
    shares.emplace_back(_impl->presets[i], amounts[i]);
  PhVariablesPresetResource::mix(shares);
}

PH_REGISTRATION {
  using N = PhMorphPresetsNode;
  PhEnum<PhPresetMorphMode>("PresetMorphMode")
      .module("Graph")
      .value("Position", PhPresetMorphMode::Position)
      .value("Weights", PhPresetMorphMode::Weights);
  PhType<N>("MorphPresetsNode")
      .module("Graph")
      .constructor<>()
      .base<PhGraphNode>()
      .typeMeta(PhMeta::Category, "Variables")
      .typeMeta(PhMeta::Description,
                "Sets the variables to a mix of several Variables Presets, "
                "whenever its inputs change: a crossfader between two looks, "
                "a pad with one in each corner.")
      .property("presets", &N::presets, &N::setPresets)
      .meta(PhMeta::Description, "The Variables Presets that are mixed.")
      .property("mode", &N::mode, &N::setMode)
      .meta(PhMeta::Description,
            "Position: each preset has a place, and the closer the input is "
            "to it the more of it there is. Weights: an input for each says "
            "how much.")
      .property("positions", &N::positions, &N::setPositions)
      .meta(PhMeta::EditorVisibleWhen, "mode")
      .meta(PhMeta::EditorVisibleEquals, PhPresetMorphMode::Position)
      .meta(PhMeta::Description,
            "Where each preset is, in the order of the presets. Those without "
            "are in a row along x, at 0, 1, 2 and on by their numbers.");
}
