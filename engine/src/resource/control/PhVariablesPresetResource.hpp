#pragma once

#include "core/PhRef.hpp"
#include "math/PhTween.hpp"
#include "reflection/PhApi.hpp"
#include "reflection/PhVariant.hpp"
#include "resource/PhResource.hpp"

#include <memory>
#include <string>
#include <utility>
#include <vector>

class PhVariablesResource;

// What the variables of a Variables asset are at one point of a show: a look, a
// scene's levels. Gone to at once or over a time (Go To Preset), or mixed with
// others (Morph Presets).
//
// It has a value for each variable but those of `excluded`, which it leaves
// alone: what they start with, where `values` says nothing else.
//
// Read from any thread.
class PH_API PhVariablesPresetResource : public PhResource {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhVariablesPresetResource();
  ~PhVariablesPresetResource() override;

  PhRef<PhVariablesResource> variables() const;
  void setVariables(PhRef<PhVariablesResource> variables);
  // An object by the variables' names, as PhVariablesResource::values.
  PhVariant values() const;
  void setValues(const PhVariant &values);
  std::vector<std::string> excluded() const;
  void setExcluded(const std::vector<std::string> &names);

  // The variables it has a value for, as PhVariablesResource::parameters.
  PhVariant parameters() const;
  std::vector<std::string> names() const;
  // What it has for one; nothing for one it leaves alone.
  PhVariant value(const std::string &name) const;

  // `values` as the variables are now.
  PhVariant captured() const;
  void store();
  // Sets the variables to what it has, getting there in `seconds`. Throws
  // std::invalid_argument when it is of no Variables asset.
  void goTo(double seconds = 0.0,
            PhTweenEasing easing = PhTweenEasing::SmoothStep) const;
  void goToNow() const;

  // One of those mixed, and how much of it.
  using Share =
      std::pair<std::shared_ptr<const PhVariablesPresetResource>, double>;
  // Sets the variables to a mix of presets. The numbers of each are the mean of
  // what the presets that have it say, by their shares; what does not mix (a
  // text, one that switches) is what the one with the largest share says. With
  // no share above 0 nothing is set.
  static void mix(const std::vector<Share> &shares);
};
