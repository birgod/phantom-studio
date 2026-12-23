#include "PhDmxGdtfResource.hpp"

#include <asset/PhAssetMeta.hpp>
#include <core/PhLog.hpp>
#include <core/PhSnapshot.hpp>
#include <os/PhFilePath.hpp>
#include <reflection/PhReflection.hpp>

#include <utility>

struct PhDmxGdtfResource::Impl {
  // What was read, or why it could not be.
  struct Read {
    std::shared_ptr<const PhGdtfFixture> fixture =
        std::make_shared<const PhGdtfFixture>();
    std::string why;
  };
  std::string sourcePath;
  std::string readPath;
  PhSnapshot<Read> read{std::make_shared<const Read>()};
};

PhDmxGdtfResource::PhDmxGdtfResource() : _impl(std::make_unique<Impl>()) {}
PhDmxGdtfResource::~PhDmxGdtfResource() = default;

const std::string &PhDmxGdtfResource::sourcePath() const {
  return _impl->sourcePath;
}
void PhDmxGdtfResource::setSourcePath(const std::string &path) {
  const std::string shortened = PhFilePath::shorten(path);
  if (_impl->sourcePath == shortened)
    return;
  _impl->sourcePath = shortened;
  markDirty();
  notifyPropertyChanged("sourcePath");
}

bool PhDmxGdtfResource::loadSource(const std::string &path) {
  setSourcePath(path);
  onLoad();
  clearDirty();
  return true; // it is that file's, also while that is not there
}
void PhDmxGdtfResource::sourceMoved(const std::string &newPath) {
  setSourcePath(newPath);
}

void PhDmxGdtfResource::onLoad() {
  _impl->readPath = _impl->sourcePath;
  auto read = std::make_shared<Impl::Read>();
  if (!_impl->sourcePath.empty()) {
    auto fixture = std::make_shared<PhGdtfFixture>();
    if (phReadGdtf(_impl->sourcePath, *fixture, read->why))
      read->fixture = std::move(fixture);
    else
      PH_LOG_WARN("GDTF: cannot use {}: {}", _impl->sourcePath, read->why);
  }
  _impl->read.set(std::move(read));
  for (const char *property : {"manufacturer", "fixtureName", "channels"})
    notifyPropertyChanged(property);
}
void PhDmxGdtfResource::onReload() { onLoad(); }
void PhDmxGdtfResource::onEdited() {
  if (_impl->sourcePath != _impl->readPath)
    onLoad();
}

std::shared_ptr<const PhGdtfFixture> PhDmxGdtfResource::fixture() const {
  return _impl->read.get()->fixture;
}
std::string PhDmxGdtfResource::manufacturer() const {
  return fixture()->manufacturer;
}
std::string PhDmxGdtfResource::fixtureName() const { return fixture()->name; }

std::string PhDmxGdtfResource::channels() const {
  const auto read = _impl->read.get();
  if (!read->why.empty())
    return "Cannot be used: " + read->why + ".";
  std::string text;
  for (const PhGdtfMode &mode : read->fixture->modes)
    text += phGdtfInWords(mode);
  return text;
}

std::string PhDmxGdtfResource::modeOptions() const {
  std::string options;
  for (const PhGdtfMode &mode : fixture()->modes)
    options += (options.empty() ? "" : "\n") + mode.name;
  return options;
}

PH_REGISTRATION {
  using R = PhDmxGdtfResource;
  PhType<R>("DmxGdtfResource")
      .module("DMX")
      .constructor<>()
      .base<PhResource>()
      .typeMeta(PhMeta::Category, "Device")
      .typeMeta(PhMeta::Extensions, "gdtf")
      .typeMeta(PhMeta::AssetIcon, "bulb")
      .typeMeta(PhMeta::Label, "GDTF Fixture")
      .typeMeta(PhMeta::Description,
                "A light as its maker describes it: the modes and channels a "
                "DMX Output takes from it.")
      .property("sourcePath", &R::sourcePath, &R::setSourcePath)
      .meta(PhMeta::Widget, "path")
      .meta(PhMeta::PathFilter, "GDTF (*.gdtf)")
      .readOnlyProperty("manufacturer", &R::manufacturer)
      .meta(PhMeta::Transient)
      .readOnlyProperty("fixtureName", &R::fixtureName)
      .meta(PhMeta::Transient)
      .readOnlyProperty("channels", &R::channels)
      .meta(PhMeta::Widget, "multiline")
      .meta(PhMeta::Transient)
      .meta(PhMeta::Description,
            "The channels of each mode, and the level, 0 to 1, from which a "
            "range of one means something.")
      .method("modeOptions", &R::modeOptions)
      .meta(PhMeta::ReadOnly);
}
