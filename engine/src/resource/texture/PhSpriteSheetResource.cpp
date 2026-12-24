#include "resource/texture/PhSpriteSheetResource.hpp"

#include "asset/PhAssetMeta.hpp"
#include "core/PhLog.hpp"
#include "core/PhObjectMeta.hpp"
#include "core/PhSnapshot.hpp"
#include "os/PhFile.hpp"
#include "os/PhFilePath.hpp"
#include "reflection/PhReflection.hpp"
#include "render/PhSpriteFrames.hpp"

#include <format>
#include <optional>
#include <utility>

namespace {
constexpr int64_t kLargestFile = 64 << 20;
}

struct PhSpriteSheetResource::Impl {
  PhSnapshot<PhSpriteFrames> frames{std::make_shared<const PhSpriteFrames>()};
  std::string sourcePath;
  // The file last read: an edit reads again only when the path moved off it.
  std::string readPath;
  PhStatus status;
};

PhSpriteSheetResource::PhSpriteSheetResource()
    : _impl(std::make_unique<Impl>()) {
  _impl->status.setOwner(this);
}
PhSpriteSheetResource::~PhSpriteSheetResource() = default;

std::shared_ptr<const PhSpriteFrames> PhSpriteSheetResource::frames() const {
  return _impl->frames.get();
}

void PhSpriteSheetResource::setSourcePath(const std::string &path) {
  const std::string shortened = PhFilePath::shorten(path);
  if (_impl->sourcePath == shortened)
    return;
  _impl->sourcePath = shortened;
  notifyPropertyChanged("sourcePath");
}

const std::string &PhSpriteSheetResource::sourcePath() const {
  return _impl->sourcePath;
}

bool PhSpriteSheetResource::loadSource(const std::string &path) {
  setSourcePath(path);
  // A loaded one is told by reading the new file (in the background).
  if (isLoaded())
    edited();
  return true;
}

void PhSpriteSheetResource::sourceMoved(const std::string &newPath) {
  // What was read is of the same file.
  const bool current = _impl->readPath == _impl->sourcePath;
  setSourcePath(newPath);
  if (current)
    _impl->readPath = _impl->sourcePath;
}

int PhSpriteSheetResource::frameCount() const {
  return static_cast<int>(_impl->frames.get()->frames.size());
}

std::vector<std::string> PhSpriteSheetResource::animations() const {
  std::vector<std::string> names;
  for (const auto &animation : _impl->frames.get()->animations)
    names.push_back(animation.name);
  return names;
}

bool PhSpriteSheetResource::claimsFile(const std::string &path) {
  PhFile file(path);
  return file.open(PhFile::ReadOnly) && file.size() <= kLargestFile &&
         PhSpriteFrames::isOne(file.readAll());
}

PhDiagnostic PhSpriteSheetResource::status() const {
  return _impl->status.get();
}

void PhSpriteSheetResource::onLoad() {
  _impl->readPath = _impl->sourcePath;
  std::optional<PhSpriteFrames> read;
  std::string error;
  if (_impl->sourcePath.empty()) {
    error = "Choose a file.";
  } else if (PhFile file(_impl->sourcePath); !file.open(PhFile::ReadOnly)) {
    error = "The file is not there, or cannot be opened.";
  } else if (file.size() > kLargestFile) {
    error = "The file is too large to be a sheet's.";
  } else {
    read = PhSpriteFrames::read(file.readAll(), error);
  }
  if (read) {
    _impl->status.ok(std::format("{} pictures, {} animations",
                                 read->frames.size(), read->animations.size()));
  } else {
    if (!_impl->sourcePath.empty())
      PH_LOG_ERROR("{}: {}", _impl->sourcePath, error);
    _impl->status.error(error);
    read.emplace();
  }
  _impl->frames.set(std::make_shared<const PhSpriteFrames>(std::move(*read)));
  incrementVersion();
  notifyPropertyChanged("frameCount");
  notifyPropertyChanged("animations");
}

void PhSpriteSheetResource::onReload() { onLoad(); }

void PhSpriteSheetResource::onEdited() {
  if (_impl->sourcePath != _impl->readPath)
    onLoad();
}

void PhSpriteSheetResource::onUnload() {
  _impl->frames.set(std::make_shared<const PhSpriteFrames>());
  _impl->status.notInUse();
}

bool PhSpriteSheetResource::loadsInBackground() const {
  return !_impl->sourcePath.empty();
}

size_t PhSpriteSheetResource::contentBytes() const {
  const auto frames = _impl->frames.get();
  size_t bytes = frames->frames.size() * sizeof(PhSpriteFrames::Frame);
  for (const auto &animation : frames->animations)
    bytes += animation.frames.size() * sizeof(int);
  return bytes;
}

bool PhSpriteSheetResource::canReleaseContent() const {
  return !_impl->sourcePath.empty() && _impl->readPath == _impl->sourcePath;
}

PH_REGISTRATION {
  PhType<PhSpriteSheetResource>("SpriteSheetResource")
      .module("Resource")
      .typeMeta(PhMeta::Category, "Texture")
      .constructor<>()
      .base<PhResource>()
      .typeMeta(PhMeta::Extensions, "json")
      .typeMeta(PhMeta::PacksSource, true)
      .typeMeta(PhMeta::ClaimsFile, "claimsFile")
      .typeMeta(PhMeta::OnlyClaimed)
      .typeMeta(PhMeta::AssetIcon, "grid-dots")
      .typeMeta(PhMeta::AssetColor, "#c586c0")
      .typeMeta(
          PhMeta::Description,
          "Where the pictures of a sheet lie in it, for how long each is "
          "shown and which animations they make: the JSON file Aseprite "
          "or TexturePacker writes with the sheet. A Sprite is given both.")
      .staticMethod("claimsFile", &PhSpriteSheetResource::claimsFile)
      .meta(PhMeta::Internal)
      .meta(PhMeta::Description,
            "Whether the file at a path lists the pictures of a sheet.")
      .property("sourcePath", &PhSpriteSheetResource::sourcePath,
                &PhSpriteSheetResource::setSourcePath)
      .meta(PhMeta::Widget, "path")
      .meta(PhMeta::PathFilter, "Sprite sheets (*.json)")
      .readOnlyProperty("frameCount", &PhSpriteSheetResource::frameCount)
      .meta(PhMeta::Transient)
      .meta(PhMeta::Description, "How many pictures there are.")
      .readOnlyProperty("animations", &PhSpriteSheetResource::animations)
      .meta(PhMeta::Transient)
      .meta(PhMeta::Description,
            "Those it names: a Sprite's Animation is one of them.")
      .readOnlyProperty("status", &PhSpriteSheetResource::status)
      .meta(PhMeta::Transient)
      .meta(PhMeta::Description, "Why it could not be read.");
}
