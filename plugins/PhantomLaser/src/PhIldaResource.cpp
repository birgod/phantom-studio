#include "PhIldaResource.hpp"

#include <asset/PhAssetMeta.hpp>
#include <core/PhLog.hpp>
#include <core/PhSnapshot.hpp>
#include <os/PhFile.hpp>
#include <os/PhFilePath.hpp>
#include <reflection/PhReflection.hpp>

#include <format>
#include <utility>

struct PhIldaResource::Impl {
  PhSnapshot<PhIldaFile> file;
  std::string sourcePath;
  // The file last read: an edit reads again only when the path moved off it.
  std::string readPath;
  PhStatus status;
};

PhIldaResource::PhIldaResource() : _impl(std::make_unique<Impl>()) {
  _impl->status.setOwner(this);
}
PhIldaResource::~PhIldaResource() = default;

std::shared_ptr<const PhIldaFile> PhIldaResource::file() const {
  return _impl->file.get();
}

void PhIldaResource::setSourcePath(const std::string &path) {
  const std::string shortened = PhFilePath::shorten(path);
  if (_impl->sourcePath == shortened)
    return;
  _impl->sourcePath = shortened;
  notifyPropertyChanged("sourcePath");
}
const std::string &PhIldaResource::sourcePath() const {
  return _impl->sourcePath;
}

bool PhIldaResource::loadSource(const std::string &path) {
  setSourcePath(path);
  // A loaded one is told by reading the new file (in the background).
  if (isLoaded())
    edited();
  return true;
}
void PhIldaResource::sourceMoved(const std::string &newPath) {
  // What was read is of the same file.
  const bool isCurrent = _impl->readPath == _impl->sourcePath;
  setSourcePath(newPath);
  if (isCurrent)
    _impl->readPath = _impl->sourcePath;
}

int PhIldaResource::frameCount() const {
  const auto file = _impl->file.get();
  return file ? static_cast<int>(file->frames.size()) : 0;
}
std::string PhIldaResource::projectors() const {
  std::string list;
  if (const auto file = _impl->file.get())
    for (const int projector : file->projectors())
      list += std::format("{}{}", list.empty() ? "" : ", ", projector);
  return list;
}
PhDiagnostic PhIldaResource::status() const { return _impl->status.get(); }

void PhIldaResource::onLoad() {
  _impl->readPath = _impl->sourcePath;
  PhIldaRead read;
  if (_impl->sourcePath.empty())
    read.why = "Choose a file.";
  else if (PhFile file(_impl->sourcePath); !file.open(PhFile::ReadOnly))
    read.why = "The file is not there, or cannot be opened.";
  else
    read = phReadIlda(file.readAll());
  _impl->file.set(read.file);
  if (!read.file) {
    if (!_impl->sourcePath.empty())
      PH_LOG_ERROR("{}: {}", _impl->sourcePath, read.why);
    _impl->status.error(read.why);
  } else if (!read.leftOut.empty()) {
    _impl->status.warning(read.leftOut);
  } else {
    const size_t count = read.file->frames.size();
    _impl->status.ok(
        std::format("{} {}.", count, count == 1 ? "frame" : "frames"));
  }
  markDirty();
  notifyPropertyChanged("frameCount");
  notifyPropertyChanged("projectors");
}
void PhIldaResource::onReload() { onLoad(); }
void PhIldaResource::onEdited() {
  if (_impl->sourcePath != _impl->readPath)
    onLoad();
}
void PhIldaResource::onUnload() {
  _impl->file.set(nullptr);
  _impl->status.notInUse();
}

bool PhIldaResource::loadsInBackground() const {
  return !_impl->sourcePath.empty();
}
size_t PhIldaResource::contentBytes() const {
  const auto file = _impl->file.get();
  return file ? file->points.size() * sizeof(PhIldaFile::Point) +
                    file->frames.size() * sizeof(PhIldaFile::Frame)
              : 0;
}
bool PhIldaResource::canReleaseContent() const {
  return !_impl->sourcePath.empty() && _impl->readPath == _impl->sourcePath;
}

PH_REGISTRATION {
  using T = PhIldaResource;
  PhType<T>("IldaResource")
      .module("Laser")
      .constructor<>()
      .base<PhResource>()
      .typeMeta(PhMeta::Category, "Device")
      .typeMeta(PhMeta::Extensions, "ild ilda")
      .typeMeta(PhMeta::AssetIcon, "bolt")
      .typeMeta(PhMeta::Label, "ILDA Frames")
      .typeMeta(PhMeta::Description,
                "A picture or an animation for laser projectors, from an ILDA "
                "file. ILDA Player plays it.")
      .property("sourcePath", &T::sourcePath, &T::setSourcePath)
      .meta(PhMeta::Widget, "path")
      .meta(PhMeta::PathFilter, "ILDA (*.ild *.ilda)")
      .readOnlyProperty("frameCount", &T::frameCount)
      .meta(PhMeta::Transient)
      .meta(PhMeta::Description, "How many pictures are in it.")
      .readOnlyProperty("projectors", &T::projectors)
      .meta(PhMeta::Transient)
      .meta(PhMeta::Description,
            "The numbers of the projectors it has pictures for.")
      .readOnlyProperty("status", &T::status)
      .meta(PhMeta::Transient);
}
