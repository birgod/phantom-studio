#include "scene/prefab/PhPrefabServer.hpp"

#include "PhEngine.hpp"
#include "os/PhFilePath.hpp"
#include "reflection/PhReflection.hpp"
#include "scene/PhSceneNodeArchive.hpp"
#include "scene/PhSceneRuntime.hpp"
#include "scene/PhSceneServer.hpp"
#include "scene/prefab/PhPrefabUse.hpp"
#include "serialization/PhArchiveFile.hpp"

#include <chrono>
#include <filesystem>
#include <map>
#include <mutex>
#include <system_error>

namespace {

namespace fs = std::filesystem;
using Clock = std::chrono::steady_clock;

constexpr auto kLooksEvery = std::chrono::milliseconds(500);
// Beside the node's own members, in the file.
constexpr const char *kControls = "prefabControls";

struct Entry {
  std::shared_ptr<const PhPrefabDefinition> definition;
  fs::file_time_type written;
  uint64_t stamp = 0;
};

fs::file_time_type timeOf(const std::string &path) {
  std::error_code ignored;
  return fs::last_write_time(PhFilePath::resolve(path), ignored);
}

Entry readPrefab(const std::string &path) {
  Entry entry;
  auto definition = std::make_shared<PhPrefabDefinition>();
  definition->path = path;
  // Before reading: a write during it is seen as a change after.
  entry.written = timeOf(path);
  const std::string file = PhFilePath::resolveString(path);
  auto archive =
      PhArchiveFile::read(file, PhSceneNodeArchive::fileFormat(file));
  if (!archive || !archive->isObject()) {
    definition->error = "There is no prefab " + path;
  } else {
    if (const PhArchive *lines = archive->find(kControls);
        lines && lines->isArray())
      for (const PhArchive &line : lines->elements())
        if (line.isString())
          definition->controls.push_back(line.asString());
    archive->remove(kControls);
    archive->remove(PhArchiveFile::VersionKey);
    definition->root = std::move(*archive);
  }
  entry.definition = std::move(definition);
  return entry;
}

bool isSame(const PhPrefabDefinition &a, const PhPrefabDefinition &b) {
  return a.root == b.root && a.controls == b.controls && a.error == b.error;
}

} // namespace

struct PhPrefabServer::Impl {
  mutable std::mutex mutex;
  std::map<std::string, Entry> entries;
  uint64_t stamp = 0; // of what was read last
  uint64_t told = 0;  // to the scenes
  Clock::time_point looked{};

  // Unlocked while it reads. True when it is another than before.
  bool put(const std::string &path) {
    Entry entry = readPrefab(path);
    std::lock_guard lock(mutex);
    Entry &known = entries[path];
    if (known.definition && isSame(*known.definition, *entry.definition)) {
      known.written = entry.written;
      return false;
    }
    entry.stamp = ++stamp;
    known = std::move(entry);
    return true;
  }
};

PhPrefabServer::PhPrefabServer() : _impl(std::make_unique<Impl>()) {}
PhPrefabServer::~PhPrefabServer() = default;

void PhPrefabServer::clear() {
  std::lock_guard lock(_impl->mutex);
  _impl->entries.clear();
}

std::shared_ptr<const PhPrefabDefinition>
PhPrefabServer::find(const std::string &path) {
  {
    std::lock_guard lock(_impl->mutex);
    if (const auto it = _impl->entries.find(path); it != _impl->entries.end())
      return it->second.definition;
  }
  _impl->put(path);
  std::lock_guard lock(_impl->mutex);
  return _impl->entries[path].definition;
}

uint64_t PhPrefabServer::stampOf(const std::string &path) const {
  std::lock_guard lock(_impl->mutex);
  const auto it = _impl->entries.find(path);
  return it == _impl->entries.end() ? 0 : it->second.stamp;
}

bool PhPrefabServer::write(const PhPrefabDefinition &definition) {
  PhArchive document = definition.root;
  if (!definition.controls.empty()) {
    PhArchive lines = PhArchive::array();
    for (const std::string &line : definition.controls)
      lines.push(PhArchive(line));
    document[kControls] = std::move(lines);
  }
  const std::string file = PhFilePath::resolveString(definition.path);
  if (!PhArchiveFile::write(file, std::move(document),
                            PhSceneNodeArchive::fileFormat(file)))
    return false;
  _impl->put(definition.path);
  std::lock_guard lock(_impl->mutex);
  _impl->looked = {};
  return true;
}

void PhPrefabServer::update() {
  std::vector<std::string> changed;
  {
    std::lock_guard lock(_impl->mutex);
    const auto now = Clock::now();
    if (now - _impl->looked < kLooksEvery)
      return;
    _impl->looked = now;
    for (const auto &[path, entry] : _impl->entries)
      if (timeOf(path) != entry.written)
        changed.push_back(path);
  }
  for (const std::string &path : changed)
    _impl->put(path);
  {
    std::lock_guard lock(_impl->mutex);
    if (_impl->told == _impl->stamp)
      return;
    _impl->told = _impl->stamp;
  }
  // What is on a prefab finds out by itself whether it is one of those.
  auto *scenes = PhEngine::instance().findSubsystem<PhSceneServer>();
  if (!scenes)
    return;
  for (const PhSceneInfo &info : scenes->sceneInfos())
    if (const auto runtime = scenes->findRuntimeForSceneId(info.id))
      runtime->postTask([](PhScene &scene) { PhPrefabUse::refreshAll(scene); });
}

PH_REGISTRATION {
  PhType<PhPrefabServer>("PrefabServer").module("Scene").base<PhSubsystem>();
}
