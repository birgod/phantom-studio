#include "resource/control/PhVariablesPresetResource.hpp"

#include "asset/PhAssetMeta.hpp"
#include "core/PhObjectMeta.hpp"
#include "graph/PhNumericValue.hpp"
#include "reflection/PhReflection.hpp"
#include "resource/control/PhVariablesResource.hpp"

#include <algorithm>
#include <cmath>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <stdexcept>

namespace {

using Members = std::map<std::string, PhVariant>;

// The mean of what the presets have for one variable, by their shares.
PhVariant mixed(const std::string &name, bool mixes,
                const std::vector<PhVariablesPresetResource::Share> &shares) {
  PhVariant strongest;
  double largest = 0.0;
  std::optional<PhNumericValue> sum;
  double whole = 0.0;
  for (const auto &[preset, share] : shares) {
    const PhVariant value = preset->value(name);
    if (!value.isValid())
      continue;
    if (share > largest) {
      largest = share;
      strongest = value;
    }
    const auto numbers =
        mixes ? PhNumericValue::from(value) : std::optional<PhNumericValue>();
    if (!numbers || (sum && !sum->isLike(*numbers)))
      continue;
    if (!sum) {
      sum = numbers;
      std::ranges::fill(sum->all(), 0.0);
    }
    for (size_t i = 0; i < sum->count(); ++i)
      sum->numbers[i] += share * numbers->numbers[i];
    whole += share;
  }
  if (!sum)
    return strongest;
  for (double &number : sum->all())
    number /= whole;
  return sum->toVariant();
}

} // namespace

struct PhVariablesPresetResource::Impl {
  mutable std::mutex mutex;
  PhRef<PhVariablesResource> variables;
  Members values;
  std::vector<std::string> excluded;

  struct Snapshot {
    std::shared_ptr<PhVariablesResource> variables;
    Members values;
    std::vector<std::string> excluded;

    bool leaves(const std::string &name) const {
      return std::ranges::find(excluded, name) != excluded.end();
    }
    PhVariant valueOf(const std::string &name) const {
      if (!variables || leaves(name))
        return {};
      if (const auto it = values.find(name); it != values.end())
        if (auto value = variables->accepted(name, it->second); value.isValid())
          return value;
      return variables->startValue(name);
    }
  };
  // Of its own, to ask the Variables asset with no mutex held.
  Snapshot snapshot() const {
    std::lock_guard lock(mutex);
    return {variables.shared(), values, excluded};
  }
};

PhVariablesPresetResource::PhVariablesPresetResource()
    : _impl(std::make_unique<Impl>()) {}

PhVariablesPresetResource::~PhVariablesPresetResource() = default;

PhRef<PhVariablesResource> PhVariablesPresetResource::variables() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->variables.shared();
}
void PhVariablesPresetResource::setVariables(
    PhRef<PhVariablesResource> variables) {
  {
    std::lock_guard lock(_impl->mutex);
    if (_impl->variables.shared() == variables.shared())
      return;
    _impl->variables = variables.shared();
  }
  notifyPropertyChanged("variables");
}

PhVariant PhVariablesPresetResource::values() const {
  std::lock_guard lock(_impl->mutex);
  return PhVariant(std::make_shared<Members>(_impl->values));
}
void PhVariablesPresetResource::setValues(const PhVariant &values) {
  const auto given = values.getAs<Members>();
  {
    std::lock_guard lock(_impl->mutex);
    _impl->values = given ? *given : Members();
  }
  notifyPropertyChanged("values");
}

std::vector<std::string> PhVariablesPresetResource::excluded() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->excluded;
}
void PhVariablesPresetResource::setExcluded(
    const std::vector<std::string> &names) {
  {
    std::lock_guard lock(_impl->mutex);
    if (_impl->excluded == names)
      return;
    _impl->excluded = names;
  }
  notifyPropertyChanged("excluded");
}

PhVariant PhVariablesPresetResource::parameters() const {
  auto described = std::make_shared<std::vector<PhVariant>>();
  const auto mine = _impl->snapshot();
  if (mine.variables) {
    const auto starts = mine.variables->startValues().getAs<Members>();
    const auto all =
        mine.variables->parameters().getAs<std::vector<PhVariant>>();
    if (all && starts)
      for (const PhVariant &each : *all) {
        const auto parameter = each.getAs<Members>();
        if (!parameter || !parameter->contains("name"))
          continue;
        const std::string name = parameter->at("name").toString();
        if (mine.leaves(name))
          continue;
        auto own = std::make_shared<Members>(*parameter);
        if (const auto start = starts->find(name); start != starts->end())
          (*own)["default"] = start->second;
        described->emplace_back(std::move(own));
      }
  }
  return PhVariant(std::move(described));
}

std::vector<std::string> PhVariablesPresetResource::names() const {
  const auto mine = _impl->snapshot();
  std::vector<std::string> names =
      mine.variables ? mine.variables->names() : std::vector<std::string>();
  std::erase_if(names, [&](const auto &name) { return mine.leaves(name); });
  return names;
}

PhVariant PhVariablesPresetResource::value(const std::string &name) const {
  return _impl->snapshot().valueOf(name);
}

PhVariant PhVariablesPresetResource::captured() const {
  const auto mine = _impl->snapshot();
  if (!mine.variables)
    return PhVariant(std::make_shared<Members>(mine.values));
  const auto now = mine.variables->current().getAs<Members>();
  auto all = std::make_shared<Members>(now ? *now : Members());
  std::erase_if(*all,
                [&](const auto &each) { return mine.leaves(each.first); });
  return PhVariant(std::move(all));
}

void PhVariablesPresetResource::store() { setValues(captured()); }

void PhVariablesPresetResource::goTo(double seconds,
                                     PhTweenEasing easing) const {
  const auto mine = _impl->snapshot();
  if (!mine.variables)
    throw std::invalid_argument(name() +
                                " is of no variables: choose a Variables "
                                "asset in it");
  auto all = std::make_shared<Members>();
  for (const std::string &each : mine.variables->names())
    if (!mine.leaves(each))
      (*all)[each] = mine.valueOf(each);
  mine.variables->fadeAll(PhVariant(std::move(all)), seconds, easing);
}

void PhVariablesPresetResource::goToNow() const { goTo(); }

void PhVariablesPresetResource::mix(const std::vector<Share> &shares) {
  // Presets of several Variables assets each say something about their own.
  std::map<std::shared_ptr<PhVariablesResource>, std::vector<Share>> parts;
  for (const Share &each : shares)
    if (each.first && std::isfinite(each.second) && each.second > 0.0)
      if (auto variables = each.first->variables().shared())
        parts[std::move(variables)].push_back(each);
  for (const auto &[variables, part] : parts) {
    auto all = std::make_shared<Members>();
    for (const std::string &name : variables->names())
      if (PhVariant value = mixed(name, variables->mixes(name), part);
          value.isValid())
        (*all)[name] = std::move(value);
    variables->setCurrent(PhVariant(std::move(all)));
  }
}

PH_REGISTRATION {
  using R = PhVariablesPresetResource;
  PhType<R>("VariablesPresetResource")
      .module("Resource")
      .constructor<>()
      .base<PhResource>()
      .typeMeta(PhMeta::Category, "Control")
      .typeMeta(PhMeta::AssetIcon, "adjustments")
      .typeMeta(PhMeta::Label, "Variables Preset")
      .typeMeta(PhMeta::Description,
                "What the variables of a Variables asset are at one point of "
                "a show. A graph goes to it with Go To Preset, and mixes "
                "several with Morph Presets.")
      .property("variables", &R::variables, &R::setVariables)
      .meta(PhMeta::Description, "The Variables asset it is of.")
      .property("values", &R::values, &R::setValues)
      .meta(PhMeta::Widget, "parameters")
      .meta(PhMeta::WidgetSource, "parameters")
      .meta(PhMeta::Description,
            "What each variable is here, by their names, where it is not what "
            "it starts with. A vector or a colour is a list of numbers.")
      .property("excluded", &R::excluded, &R::setExcluded)
      .meta(PhMeta::Description,
            "The names of the variables it leaves as they are.")
      .readOnlyProperty("parameters", &R::parameters)
      .meta(PhMeta::EditorVisible, false)
      .meta(PhMeta::Transient)
      .meta(PhMeta::Description,
            "The variables it has a value for: a list of {name, type, "
            "description, default, min, max}.")
      .method("value", &R::value)
      .params({"name"})
      .meta(PhMeta::ReadOnly)
      .meta(PhMeta::Description,
            "What it has for a variable; nothing for one it leaves alone.")
      .method("store", &R::store)
      .meta(PhMeta::AssetAction, "Store")
      .meta(PhMeta::Description,
            "Take what the variables are now for its values.")
      .method("goToNow", &R::goToNow)
      .meta(PhMeta::AssetAction, "Go To")
      .meta(PhMeta::Description, "Set the variables to what it has, at once.")
      .method("goTo", &R::goTo)
      .params({"seconds", "easing"})
      .defaults({PhVariant(0.0),
                 PhVariant(static_cast<int64_t>(PhTweenEasing::SmoothStep))})
      .meta(PhMeta::Description,
            "Set the variables to what it has, getting there in so many "
            "seconds.");
}
