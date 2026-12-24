#include "resource/graph/PhGraphModelResource.hpp"

#include "asset/PhAssetMeta.hpp"
#include "core/PhLog.hpp"
#include "graph/PhGraphArchive.hpp"
#include "os/PhFile.hpp"
#include "os/PhFilePath.hpp"
#include "reflection/PhReflection.hpp"
#include "serialization/PhArchiveFile.hpp"

#include <mutex>

namespace {
// What the model is, without what belongs to its file or to whoever plays it:
// an asset's graph has no execution of its own.
void keepModelOnly(PhArchive &model) {
  model.remove(PhArchiveFile::VersionKey);
  model.remove("execution");
}
} // namespace

struct PhGraphModelResource::Impl {
  mutable std::mutex mutex;
  PhArchive model;
  std::string sourcePath;
};

PhGraphModelResource::PhGraphModelResource()
    : _impl(std::make_unique<Impl>()) {}

PhGraphModelResource::~PhGraphModelResource() = default;

PhArchive PhGraphModelResource::model() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->model;
}

bool PhGraphModelResource::setModel(PhArchive model) {
  if (model.isObject())
    keepModelOnly(model);
  {
    std::lock_guard lock(_impl->mutex);
    if (model == _impl->model)
      return false;
    _impl->model = std::move(model);
  }
  markDirty();
  incrementVersion();
  modelChanged();
  return true;
}

const std::string &PhGraphModelResource::sourcePath() const {
  return _impl->sourcePath;
}

bool PhGraphModelResource::loadSource(const std::string &path) {
  _impl->sourcePath = PhFilePath::shorten(path);
  notifyPropertyChanged("sourcePath");
  onLoad();
  // The path is what this resource is now, whether or not a file answered:
  // putting the file back is all it takes.
  return true;
}

void PhGraphModelResource::sourceMoved(const std::string &newPath) {
  _impl->sourcePath = PhFilePath::shorten(newPath);
  notifyPropertyChanged("sourcePath");
}

bool PhGraphModelResource::saveSource(const std::string &path) {
  const std::string target = path.empty() ? _impl->sourcePath : path;
  if (target.empty())
    return false;
  const std::string file = PhFilePath::resolveString(target);
  if (!writeModel(file, model()))
    return false;
  if (_impl->sourcePath != PhFilePath::shorten(target)) {
    _impl->sourcePath = PhFilePath::shorten(target);
    notifyPropertyChanged("sourcePath");
  }
  clearDirty();
  return true;
}

void PhGraphModelResource::onLoad() {
  if (_impl->sourcePath.empty())
    return;
  const std::string file = PhFilePath::resolveString(_impl->sourcePath);
  // A new asset's file is empty: an empty graph, not a failure.
  if (PhFile::exists(file) && PhFile::size(file) == 0)
    return;
  std::optional<PhArchive> archive = readModel(file);
  if (!archive || !archive->isObject()) {
    // The model stays as it was rather than half read.
    PH_LOG_WARN("Could not read {}; the graph is empty until it can be",
                _impl->sourcePath);
    return;
  }
  keepModelOnly(*archive);
  {
    std::lock_guard lock(_impl->mutex);
    _impl->model = std::move(*archive);
  }
  modelChanged();
}

void PhGraphModelResource::onReload() { onLoad(); }

std::optional<PhArchive>
PhGraphModelResource::readModel(const std::string &file) const {
  return PhArchiveFile::read(file, PhGraphArchive::formatFor(file));
}

bool PhGraphModelResource::writeModel(const std::string &file,
                                      const PhArchive &model) const {
  return PhArchiveFile::write(file, model, PhGraphArchive::formatFor(file));
}

PH_REGISTRATION {
  PhType<PhGraphModelResource>("GraphModelResource")
      .module("Resource")
      .base<PhResource>()
      .typeMeta(PhMeta::PacksSource, true)
      .typeMeta(PhMeta::Description,
                "An asset that is one node graph, edited in the graph editor.")
      .readOnlyProperty("sourcePath", &PhGraphModelResource::sourcePath)
      .meta(PhMeta::EditorVisible, false)
      .meta(PhMeta::Description, "The file it is read from.");
}
