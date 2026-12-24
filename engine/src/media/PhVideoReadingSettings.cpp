#include "media/PhVideoReadingSettings.hpp"

#include "core/PhLightCurve.hpp"
#include "render/PhPictureColorSpace.hpp"

#include <format>
#include <mutex>
#include <utility>

struct PhVideoReadingSettings::Impl {
  Words words;

  mutable std::mutex mutex; // of the two below
  std::string colorSpace;
  PhVideoLevels levels = PhVideoLevels::Auto;

  const std::shared_ptr<PhVideoReading> reading =
      std::make_shared<PhVideoReading>();
  // One change of `reading` at a time, so that neither setting puts back what
  // the other changed.
  std::mutex readMutex;
  std::string readColorSpace;
  PhColorManagement readManagement;
  PhStatus status;

  void set(std::shared_ptr<const PhLightCurve> light, PhVideoLevels to) {
    PhVideoReading::Choice choice;
    choice.levels = to;
    if (light && to == PhVideoLevels::Full) {
      const PhVideoReading::Choice now = reading->get();
      choice.lightOfExpanded =
          now.light == light && now.lightOfExpanded
              ? now.lightOfExpanded
              : std::make_shared<PhLightCurve>(light->ofExpanded());
    }
    choice.light = std::move(light);
    reading->set(std::move(choice));
  }
};

PhVideoReadingSettings::PhVideoReadingSettings(Words words)
    : _impl(std::make_unique<Impl>()) {
  _impl->status.info(words.none);
  _impl->words = std::move(words);
}

PhVideoReadingSettings::~PhVideoReadingSettings() = default;

bool PhVideoReadingSettings::setColorSpace(const std::string &name) {
  const std::lock_guard lock(_impl->mutex);
  if (_impl->colorSpace == name)
    return false;
  _impl->colorSpace = name;
  return true;
}

std::string PhVideoReadingSettings::colorSpace() const {
  const std::lock_guard lock(_impl->mutex);
  return _impl->colorSpace;
}

bool PhVideoReadingSettings::setLevels(PhVideoLevels to) {
  {
    const std::lock_guard lock(_impl->mutex);
    if (_impl->levels == to)
      return false;
    _impl->levels = to;
  }
  const std::lock_guard lock(_impl->readMutex);
  _impl->set(_impl->reading->get().light, levels());
  return true;
}

PhVideoLevels PhVideoReadingSettings::levels() const {
  const std::lock_guard lock(_impl->mutex);
  return _impl->levels;
}

bool PhVideoReadingSettings::read() {
  const std::lock_guard lock(_impl->readMutex);
  const std::string space = colorSpace();
  if (space == _impl->readColorSpace &&
      (space.empty() || _impl->readManagement == phColorManagement()))
    return false;
  PhLightCurveRead read = phReadLightCurve(space);
  _impl->readColorSpace = space;
  _impl->readManagement = std::move(read.management);
  bool changed = false;
  if (space.empty())
    changed = _impl->status.info(_impl->words.none);
  else if (read.curve)
    changed = _impl->status.ok(
        std::format("From {}, by {}.", space, _impl->readManagement.provider));
  else
    changed = _impl->status.warning(read.problem + " " + _impl->words.refused);
  _impl->set(std::move(read.curve), levels());
  return changed;
}

PhDiagnostic PhVideoReadingSettings::status() const {
  return _impl->status.get();
}

const std::shared_ptr<PhVideoReading> &PhVideoReadingSettings::reading() const {
  return _impl->reading;
}
