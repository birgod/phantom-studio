#include "PhScreenComponent2d.hpp"
#include "PhEngine.hpp"
#include "PhOutputServer.hpp"
#include "PhOutputTarget.hpp"
#include "PhReflection.hpp"

struct PhScreenComponent2d::Impl {
  std::string targetType = "window";
  std::string targetName;
  std::string audioBus;
};

PhScreenComponent2d::PhScreenComponent2d() : _impl(std::make_unique<Impl>()) {}
PhScreenComponent2d::~PhScreenComponent2d() = default;

void PhScreenComponent2d::setTargetType(const std::string &type) {
  if (_impl->targetType == type)
    return;
  _impl->targetType = type;
  notifyPropertyChanged("targetType");
}

const std::string &PhScreenComponent2d::getTargetType() const {
  return _impl->targetType;
}

void PhScreenComponent2d::setTargetName(const std::string &name) {
  if (_impl->targetName == name)
    return;
  _impl->targetName = name;
  notifyPropertyChanged("targetName");
}

const std::string &PhScreenComponent2d::getTargetName() const {
  return _impl->targetName;
}

void PhScreenComponent2d::setAudioBus(const std::string &bus) {
  if (_impl->audioBus == bus)
    return;
  _impl->audioBus = bus;
  notifyPropertyChanged("audioBus");
}

const std::string &PhScreenComponent2d::getAudioBus() const {
  return _impl->audioBus;
}

std::string PhScreenComponent2d::getTargetTypeOptions() const {
  std::string options;
  if (auto *server = PhEngine::getInstance().getSubsystem<PhOutputServer>())
    for (const auto &info : server->getTargetTypes())
      options += (options.empty() ? "" : "\n") + info.type;
  return options;
}

PH_REGISTRATION {
  PhType<PhScreenComponent2d>("ScreenComponent2d")
      .module("SceneOutput")
      .constructor<>()
      .base_class<PhCanvasComponent2d>()
      .type_meta(PhMeta::NodePreset, "Screen")
      .type_meta(PhMeta::PresetCategory, "Output")
      // Only offered inside an output scene: a screen in a content scene would
      // put the venue's rig in the programme.
      .type_meta(PhMeta::SceneKind, "Output")
      .type_meta(PhMeta::Unique, true)
      .method("getTargetTypeOptions",
              &PhScreenComponent2d::getTargetTypeOptions)
      .property(
          "targetType",
          [](const PhScreenComponent2d &s) { return s.getTargetType(); },
          [](PhScreenComponent2d &s, const std::string &v) {
            s.setTargetType(v);
          })
      .meta("options_method", "getTargetTypeOptions")
      .property(
          "targetName",
          [](const PhScreenComponent2d &s) { return s.getTargetName(); },
          [](PhScreenComponent2d &s, const std::string &v) {
            s.setTargetName(v);
          })
      .property(
          "audioBus",
          [](const PhScreenComponent2d &s) { return s.getAudioBus(); },
          [](PhScreenComponent2d &s, const std::string &v) {
            s.setAudioBus(v);
          });
}
