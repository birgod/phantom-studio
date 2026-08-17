#include "PhOutputComponent2d.hpp"
#include "PhEngine.hpp"
#include "PhOutputServer.hpp"
#include "PhOutputTarget.hpp"
#include "PhReflection.hpp"

struct PhOutputComponent2d::Impl {
  bool outputEnabled = true;
  std::string targetType = "window";
  std::string targetName;
  std::string audioBus;
};

PhOutputComponent2d::PhOutputComponent2d() : _impl(std::make_unique<Impl>()) {}
PhOutputComponent2d::~PhOutputComponent2d() = default;

void PhOutputComponent2d::setOutputEnabled(bool enabled) {
  if (_impl->outputEnabled == enabled)
    return;
  _impl->outputEnabled = enabled;
  notifyPropertyChanged("outputEnabled");
}

bool PhOutputComponent2d::isOutputEnabled() const {
  return _impl->outputEnabled;
}

void PhOutputComponent2d::setTargetType(const std::string &type) {
  if (_impl->targetType == type)
    return;
  _impl->targetType = type;
  notifyPropertyChanged("targetType");
}

const std::string &PhOutputComponent2d::getTargetType() const {
  return _impl->targetType;
}

void PhOutputComponent2d::setTargetName(const std::string &name) {
  if (_impl->targetName == name)
    return;
  _impl->targetName = name;
  notifyPropertyChanged("targetName");
}

const std::string &PhOutputComponent2d::getTargetName() const {
  return _impl->targetName;
}

void PhOutputComponent2d::setAudioBus(const std::string &bus) {
  if (_impl->audioBus == bus)
    return;
  _impl->audioBus = bus;
  notifyPropertyChanged("audioBus");
}

const std::string &PhOutputComponent2d::getAudioBus() const {
  return _impl->audioBus;
}

std::string PhOutputComponent2d::getTargetTypeOptions() const {
  std::string options;
  if (auto *server = PhEngine::getInstance().getSubsystem<PhOutputServer>())
    for (const auto &info : server->getTargetTypes())
      options += (options.empty() ? "" : "\n") + info.type;
  return options;
}

PH_REGISTRATION {
  PhType<PhOutputComponent2d>("OutputComponent2d")
      .module("Scene2d")
      .constructor<>()
      .base_class<PhCanvasComponent2d>()
      .type_meta(PhMeta::NodePreset, "Output")
      .type_meta(PhMeta::PresetCategory, "Output")
      .type_meta(PhMeta::Unique, true)
      .method("getTargetTypeOptions",
              &PhOutputComponent2d::getTargetTypeOptions)
      .property(
          "outputEnabled",
          [](const PhOutputComponent2d &o) { return o.isOutputEnabled(); },
          [](PhOutputComponent2d &o, bool v) { o.setOutputEnabled(v); })
      .property(
          "targetType",
          [](const PhOutputComponent2d &o) { return o.getTargetType(); },
          [](PhOutputComponent2d &o, const std::string &v) {
            o.setTargetType(v);
          })
      .meta("options_method", "getTargetTypeOptions")
      .property(
          "targetName",
          [](const PhOutputComponent2d &o) { return o.getTargetName(); },
          [](PhOutputComponent2d &o, const std::string &v) {
            o.setTargetName(v);
          })
      .property(
          "audioBus",
          [](const PhOutputComponent2d &o) { return o.getAudioBus(); },
          [](PhOutputComponent2d &o, const std::string &v) {
            o.setAudioBus(v);
          });
}
