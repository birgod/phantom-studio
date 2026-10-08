#include "PhColorLutResource.hpp"
#include "PhFile.hpp"
#include "PhFilePath.hpp"
#include "PhImage.hpp"
#include "PhImageTextureResource.hpp"
#include "PhReflection.hpp"
#include <PhLog.hpp>

struct PhColorLutResource::Impl {
  std::string sourcePath;
  PhColorLut lut;
  bool loaded = false; // the file has been read, whether or not it was a table
  bool enabled = false;

  // The table as a texture. An image texture that is not an asset: it is made
  // here, shows only this table, and nothing else can refer to it.
  std::shared_ptr<PhImageTextureResource> texture;

  void rebuildTexture() {
    const bool wasEnabled = texture && enabled;
    if (wasEnabled)
      texture->disable();
    texture.reset();
    if (!lut.isValid())
      return;
    texture = std::make_shared<PhImageTextureResource>();
    // A tap never leaves its tile, so the wrap mode is never consulted; clamp
    // is what a table would mean if it were.
    texture->setWrapU(PhTextureResource::WrapMode::ClampToEdge);
    texture->setWrapV(PhTextureResource::WrapMode::ClampToEdge);
    texture->setImage(lut.toImage());
    if (enabled)
      texture->enable();
  }
};

PhColorLutResource::PhColorLutResource() : _impl(std::make_unique<Impl>()) {}
PhColorLutResource::~PhColorLutResource() {
  if (_impl->texture && _impl->enabled)
    _impl->texture->disable();
}

void PhColorLutResource::setSourcePath(const std::string &path) {
  const std::string shortened = PhFilePath::shorten(path);
  if (_impl->sourcePath == shortened)
    return;
  _impl->sourcePath = shortened;
  _impl->loaded = false;
  notifyPropertyChanged("sourcePath");
}

const std::string &PhColorLutResource::getSourcePath() const {
  return _impl->sourcePath;
}

bool PhColorLutResource::loadSource(const std::string &path) {
  setSourcePath(path);
  onLoad();
  return true;
}

void PhColorLutResource::sourceMoved(const std::string &newPath) {
  // The same file under another name: the table read from it still stands.
  _impl->sourcePath = PhFilePath::shorten(newPath);
  notifyPropertyChanged("sourcePath");
}

const PhColorLut &PhColorLutResource::lut() const { return _impl->lut; }

void PhColorLutResource::setLut(PhColorLut lut) {
  _impl->lut = std::move(lut);
  _impl->loaded = true;
  _impl->rebuildTexture();
  incrementVersion();
  notifyPropertyChanged("lutSize");
  notifyPropertyChanged("title");
}

int PhColorLutResource::getLutSize() const { return _impl->lut.size(); }
const std::string &PhColorLutResource::getTitle() const {
  return _impl->lut.title();
}

PhTextureResource *PhColorLutResource::texture() const {
  return _impl->texture.get();
}

void PhColorLutResource::onLoad() {
  if (_impl->loaded || _impl->sourcePath.empty())
    return;
  // Read once per path, whatever comes of it: a file that is not a table is
  // reported here and not again on every frame that asks for the texture.
  _impl->loaded = true;

  PhColorLut lut;
  PhFile file(_impl->sourcePath);
  if (!file.open(PhFile::ReadOnly | PhFile::Text)) {
    PH_LOG_WARN("Could not read {}; the lookup table is empty until its file "
                "is back",
                _impl->sourcePath);
  } else {
    const std::string text = file.readAll();
    std::string error;
    if (!PhColorLut::parseCube(text, lut, &error)) {
      PH_LOG_WARN("{} is not a lookup table this reads: {}", _impl->sourcePath,
                  error);
      lut = PhColorLut();
    }
    setSize(text.size());
  }
  _impl->lut = std::move(lut);
  _impl->rebuildTexture();
  incrementVersion();
  notifyPropertyChanged("lutSize");
  notifyPropertyChanged("title");
}

void PhColorLutResource::onReload() {
  if (_impl->sourcePath.empty())
    return;
  _impl->loaded = false;
  onLoad();
}

void PhColorLutResource::onEnable() {
  _impl->enabled = true;
  onLoad();
  if (_impl->texture)
    _impl->texture->enable();
}

void PhColorLutResource::onDisable() {
  if (_impl->texture)
    _impl->texture->disable();
  _impl->enabled = false;
}

PH_REGISTRATION {
  PhType<PhColorLutResource>("ColorLutResource")
      .module("Resource")
      .type_meta(PhMeta::Category, "Color")
      .type_meta(PhMeta::AssetIcon, "adjustments")
      .type_meta(PhMeta::AssetColor, "#ce9178")
      .constructor<>()
      .base_class<PhResource>()
      .type_meta(PhMeta::Extensions, "cube")
      .property("sourcePath", &PhColorLutResource::getSourcePath,
                &PhColorLutResource::setSourcePath)
      .meta(PhMeta::Widget, "path")
      .meta(PhMeta::PathFilter, "Lookup tables (*.cube)")
      .readonly_property("lutSize", &PhColorLutResource::getLutSize)
      .readonly_property("title", &PhColorLutResource::getTitle);
}
