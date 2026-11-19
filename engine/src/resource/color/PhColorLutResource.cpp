#include "resource/color/PhColorLutResource.hpp"

#include "core/PhImage.hpp"
#include "core/PhLog.hpp"
#include "core/PhSnapshot.hpp"
#include "os/PhFile.hpp"
#include "os/PhFilePath.hpp"
#include "reflection/PhReflection.hpp"
#include "resource/texture/PhImageTextureResource.hpp"

#include <atomic>
#include <mutex>

PhColorLutTable::~PhColorLutTable() {
  if (texture && textureEnabled)
    texture->disable();
}

struct PhColorLutResource::Impl {
  // Written on the engine's thread; a loading thread reads a copy.
  mutable std::mutex pathMutex;
  std::string sourcePath;
  PhSnapshot<PhColorLutTable> table{std::make_shared<const PhColorLutTable>()};
  // The table is the file's, as read: it can be let go and read again.
  std::atomic<bool> tableFromSource{false};
  // Whether the resource is enabled, and so the table's texture should be:
  // one lock for the two, so a table made while it is being disabled is not
  // left holding a GPU copy.
  std::mutex enableMutex;
  bool enabled = false;

  std::string path() const {
    std::lock_guard lock(pathMutex);
    return sourcePath;
  }

  void publish(PhColorLut lut) {
    auto next = std::make_shared<PhColorLutTable>();
    next->lut = std::move(lut);
    if (next->lut.isValid()) {
      // A tap never leaves its tile, so the wrap mode is never consulted;
      // clamp is what a table would mean if it were. An image texture that is
      // not an asset: it shows only this table, and nothing else refers to it.
      auto texture =
          std::make_shared<PhImageTextureResource>(PhTextureWrap::ClampToEdge);
      texture->setImage(next->lut.toImage());
      next->texture = std::move(texture);
    }
    std::lock_guard lock(enableMutex);
    if (enabled)
      enableTexture(*next);
    table.set(std::move(next));
  }

  static void enableTexture(const PhColorLutTable &table) {
    if (table.texture && !table.textureEnabled.exchange(true))
      table.texture->enable();
  }
};

PhColorLutResource::PhColorLutResource() : _impl(std::make_unique<Impl>()) {}
PhColorLutResource::~PhColorLutResource() = default;

void PhColorLutResource::setSourcePath(const std::string &path) {
  const std::string shortened = PhFilePath::shorten(path);
  {
    std::lock_guard lock(_impl->pathMutex);
    if (_impl->sourcePath == shortened)
      return;
    _impl->sourcePath = shortened;
  }
  notifyPropertyChanged("sourcePath");
  // A loaded one reads the new file; what draws keeps the old table till then.
  edited();
}

const std::string &PhColorLutResource::getSourcePath() const {
  return _impl->sourcePath;
}

bool PhColorLutResource::loadSource(const std::string &path) {
  setSourcePath(path);
  return true;
}

void PhColorLutResource::sourceMoved(const std::string &newPath) {
  // The same file under another name: the table read from it still stands.
  {
    std::lock_guard lock(_impl->pathMutex);
    _impl->sourcePath = PhFilePath::shorten(newPath);
  }
  notifyPropertyChanged("sourcePath");
}

std::shared_ptr<const PhColorLutTable> PhColorLutResource::table() const {
  return _impl->table.get();
}

void PhColorLutResource::setLut(PhColorLut lut) {
  _impl->publish(std::move(lut));
  _impl->tableFromSource = false;
  incrementVersion();
  notifyPropertyChanged("lutSize");
  notifyPropertyChanged("title");
}

int PhColorLutResource::getLutSize() const {
  return _impl->table.get()->lut.size();
}
std::string PhColorLutResource::getTitle() const {
  return _impl->table.get()->lut.title();
}

bool PhColorLutResource::loadsInBackground() const {
  return !_impl->path().empty();
}

void PhColorLutResource::onLoad() {
  const std::string path = _impl->path();
  if (path.empty())
    return;
  PhColorLut lut;
  PhFile file(path);
  if (!file.open(PhFile::ReadOnly | PhFile::Text)) {
    PH_LOG_WARN("Could not read {}; the lookup table is empty until its file "
                "is back",
                path);
  } else {
    const std::string text = file.readAll();
    std::string error;
    if (!PhColorLut::parseCube(text, lut, &error)) {
      PH_LOG_WARN("{} is not a lookup table this reads: {}", path, error);
      lut = PhColorLut();
    }
  }
  setLut(std::move(lut));
  _impl->tableFromSource = true;
}

size_t PhColorLutResource::contentBytes() const {
  const auto table = _impl->table.get();
  if (!table->lut.isValid())
    return 0;
  const size_t entries = static_cast<size_t>(table->lut.size()) *
                         table->lut.size() * table->lut.size();
  // The table's floats and its picture's (RGBA float).
  return entries * (3 + 4) * sizeof(float);
}

bool PhColorLutResource::canReleaseContent() const {
  return _impl->tableFromSource && !_impl->path().empty();
}

void PhColorLutResource::onUnload() {
  _impl->publish(PhColorLut());
  _impl->tableFromSource = false;
}

// The table that draws stays until the new one is read.
void PhColorLutResource::onReload() { onLoad(); }
void PhColorLutResource::onEdited() { onLoad(); }

void PhColorLutResource::onEnable() {
  std::lock_guard lock(_impl->enableMutex);
  _impl->enabled = true;
  Impl::enableTexture(*_impl->table.get());
}

void PhColorLutResource::onDisable() {
  std::lock_guard lock(_impl->enableMutex);
  _impl->enabled = false;
  const auto table = _impl->table.get();
  if (table->texture && table->textureEnabled.exchange(false))
    table->texture->disable();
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
