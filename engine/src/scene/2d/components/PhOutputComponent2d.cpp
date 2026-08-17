#include "PhOutputComponent2d.hpp"
#include "PhEngine.hpp"
#include "PhNode2d.hpp"
#include "PhOutputServer.hpp"
#include "PhOutputTarget.hpp"
#include "PhReflection.hpp"
#include <cmath>

struct PhOutputComponent2d::Impl {
  bool outputEnabled = false;
  std::string targetType = "window";
  std::string targetName;
  std::string audioBus;
  Format format = Format::RGBA8;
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

void PhOutputComponent2d::setResolution(const PhVector2i &resolution) {
  if (auto *node = getNode(); node && resolution.x() > 0 && resolution.y() > 0)
    node->setSize({static_cast<float>(resolution.x()),
                   static_cast<float>(resolution.y())});
}

PhVector2i PhOutputComponent2d::getResolution() const {
  auto *node = getNode();
  if (!node)
    return {0, 0};
  // Rounded, not truncated: a surface dragged to 1919.6 is one someone meant
  // to be 1920, and reporting 1919 would make the number look wrong.
  return {static_cast<int>(std::lround(node->size().x())),
          static_cast<int>(std::lround(node->size().y()))};
}

void PhOutputComponent2d::setFormat(Format format) {
  if (_impl->format == format)
    return;
  _impl->format = format;
  // The surface has to be rebuilt in the new layout; onStop drops it and the
  // next render makes it again.
  onStop();
  notifyPropertyChanged("format");
}

PhOutputComponent2d::Format PhOutputComponent2d::getFormat() const {
  return _impl->format;
}

PhGpuTextureFormat PhOutputComponent2d::surfaceFormat() const {
  return _impl->format == Format::BGRA8 ? PhGpuTextureFormat::BGRA8
                                        : PhGpuTextureFormat::RGBA8;
}

PhVector2f PhOutputComponent2d::preferredNodeSize() const {
  if (auto *server = PhEngine::getInstance().getSubsystem<PhOutputServer>())
    for (const auto &info : server->getTargetTypes())
      if (info.type == _impl->targetType)
        return {static_cast<float>(info.defaultWidth),
                static_cast<float>(info.defaultHeight)};
  return PhCanvasComponent2d::preferredNodeSize();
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
          })
      // The node's size under the name an output wants for it. Transient: the
      // node serializes its own size, and writing it twice would let the two
      // copies disagree about which is true.
      .property(
          "resolution",
          [](const PhOutputComponent2d &o) { return o.getResolution(); },
          [](PhOutputComponent2d &o, const PhVector2i &v) {
            o.setResolution(v);
          })
      .meta(PhMeta::Transient, true)
      .begin_enum<PhOutputComponent2d::Format>("OutputFormat2d")
      .value("RGBA8", PhOutputComponent2d::Format::RGBA8)
      .value("BGRA8", PhOutputComponent2d::Format::BGRA8)
      .end_enum()
      .property(
          "format",
          [](const PhOutputComponent2d &o) {
            return static_cast<int>(o.getFormat());
          },
          [](PhOutputComponent2d &o, int v) {
            o.setFormat(static_cast<PhOutputComponent2d::Format>(v));
          })
      .meta(PhMeta::Enum, "OutputFormat2d");
}
