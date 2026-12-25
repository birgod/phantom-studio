#include "graph/run/PhGraphLibrary.hpp"

#include "PhEngine.hpp"
#include "asset/PhAssetServer.hpp"
#include "graph/PhGraph.hpp"
#include "graph/PhGraphArchive.hpp"
#include "os/PhFilePath.hpp"
#include "reflection/PhTypeRegistry.hpp"
#include "resource/PhResourceServer.hpp"
#include "resource/graph/PhGraphModelResource.hpp"
#include "resource/graph/PhShaderFunctionResource.hpp"
#include "serialization/PhArchiveFile.hpp"

#include <algorithm>
#include <atomic>
#include <filesystem>
#include <map>
#include <mutex>
#include <set>
#include <vector>

namespace {

namespace fs = std::filesystem;

// No resource's version: read from the file.
constexpr uint64_t kFromFile = UINT64_MAX;

struct Entry {
  std::shared_ptr<const PhGraphDefinition> definition;
  std::string file; // empty when there is none
  fs::file_time_type written;
  uint64_t version = kFromFile;
  uint64_t stamp = 0;
};

fs::file_time_type timeOf(const std::string &file) {
  std::error_code ignored;
  return fs::last_write_time(file, ignored);
}

// The Graph's model where one is open: what someone is editing, saved or not.
std::shared_ptr<PhGraphModelResource> openModel(const std::string &assetId) {
  auto *resources = PhEngine::instance().findSubsystem<PhResourceServer>();
  auto model = resources ? std::dynamic_pointer_cast<PhGraphModelResource>(
                               resources->findById(assetId))
                         : nullptr;
  return model && model->isLoaded() ? model : nullptr;
}

uint64_t versionOf(const std::string &assetId) {
  const auto model = assetId.empty() ? nullptr : openModel(assetId);
  return model ? model->version() : kFromFile;
}

Entry readGraph(const std::string &graph) {
  Entry entry;
  PhGraphDefinition definition;
  auto *assets = PhEngine::instance().findSubsystem<PhAssetServer>();
  const PhAsset *asset = assets ? assets->findById(graph) : nullptr;
  if (assets && !asset)
    asset = assets->findByPath(graph);
  const char *const function =
      PhGraphLibrary::assetTypeFor(PhShaderFunctionResource::kFamily);
  if (!asset ||
      (asset->typeName != "GraphResource" && asset->typeName != function)) {
    definition.name = graph;
    definition.error = "there is no graph \"" + graph + "\"";
  } else {
    const std::string path = assets->pathForId(asset->id);
    entry.file = PhAssetServer::resolveSource(*asset);
    // Before reading: a write during it is seen as a change after.
    entry.written = timeOf(entry.file);
    PhArchive archive;
    if (const auto model = openModel(asset->id)) {
      entry.version = model->version();
      archive = model->model();
    } else {
      archive =
          PhArchiveFile::read(entry.file, PhGraphArchive::formatFor(entry.file))
              .value_or(PhArchive());
    }
    definition = phReadGraph(
        archive, fs::path(path).stem().string(),
        asset->typeName == function ? PhShaderFunctionResource::kFamily : "");
    // A Graph runs as whoever uses it says, whatever its file says.
    definition.execution = PhGraphExecution::Continuous;
    definition.isGraph = true;
    definition.assetId = asset->id;
    definition.assetPath = PhFilePath::shorten(path);
  }
  entry.definition =
      std::make_shared<const PhGraphDefinition>(std::move(definition));
  return entry;
}

} // namespace

struct PhGraphLibrary::Impl {
  std::mutex mutex;
  std::map<std::string, Entry> entries;
  std::atomic<uint64_t> revision{0};

  // Unlocked while it reads. What reads as it did keeps its stamp: saving
  // what was already followed builds nothing anew.
  std::shared_ptr<const PhGraphDefinition> put(const std::string &graph) {
    Entry entry = readGraph(graph);
    std::lock_guard lock(mutex);
    Entry &known = entries[graph];
    if (known.definition && sameAs(*known.definition, *entry.definition)) {
      known.file = std::move(entry.file);
      known.written = entry.written;
      known.version = entry.version;
      return known.definition;
    }
    entry.stamp = ++revision;
    known = std::move(entry);
    return known.definition;
  }

  static bool sameAs(const PhGraphDefinition &a, const PhGraphDefinition &b) {
    return a.archive == b.archive && a.error == b.error &&
           a.assetPath == b.assetPath && a.name == b.name &&
           a.absentTypes == b.absentTypes;
  }

  // The graph and its parts, as far as they have been read.
  std::vector<std::string> closureOf(const std::string &graph) {
    std::lock_guard lock(mutex);
    std::set<std::string> seen;
    std::vector<std::string> order{graph};
    for (size_t i = 0; i < order.size(); ++i) {
      if (!seen.insert(order[i]).second)
        continue;
      if (const auto it = entries.find(order[i]); it != entries.end())
        order.insert(order.end(), it->second.definition->parts.begin(),
                     it->second.definition->parts.end());
    }
    return {seen.begin(), seen.end()};
  }

  bool isStale(const std::string &graph) {
    std::lock_guard lock(mutex);
    const auto it = entries.find(graph);
    if (it == entries.end())
      return true;
    const Entry &entry = it->second;
    // A plugin turned on since makes a node it had to do without.
    if (std::ranges::any_of(entry.definition->absentTypes,
                            [](const std::string &type) {
                              return PhTypeRegistry::findType(type) != nullptr;
                            }))
      return true;
    return versionOf(entry.definition->assetId) != entry.version ||
           (!entry.file.empty() && timeOf(entry.file) != entry.written);
  }
};

PhGraphLibrary::PhGraphLibrary() : _impl(std::make_unique<Impl>()) {}
PhGraphLibrary::~PhGraphLibrary() = default;

std::shared_ptr<const PhGraphDefinition>
PhGraphLibrary::find(const std::string &graph) {
  {
    std::lock_guard lock(_impl->mutex);
    if (const auto it = _impl->entries.find(graph); it != _impl->entries.end())
      return it->second.definition;
  }
  return _impl->put(graph);
}

std::shared_ptr<const PhGraphDefinition>
PhGraphLibrary::latest(const std::string &graph) {
  for (const auto &name : _impl->closureOf(graph))
    if (_impl->isStale(name))
      _impl->put(name);
  return find(graph);
}

bool PhGraphLibrary::isCurrent(const std::string &graph) const {
  return std::ranges::none_of(
      _impl->closureOf(graph),
      [&](const std::string &name) { return _impl->isStale(name); });
}

uint64_t PhGraphLibrary::stampOf(const std::string &graph) {
  const auto names = _impl->closureOf(graph);
  std::lock_guard lock(_impl->mutex);
  uint64_t stamp = 0;
  for (const auto &name : names)
    if (const auto it = _impl->entries.find(name); it != _impl->entries.end())
      stamp = std::max(stamp, it->second.stamp);
  return stamp;
}

bool PhGraphLibrary::refresh(bool moved) {
  std::vector<std::string> names;
  {
    std::lock_guard lock(_impl->mutex);
    for (const auto &[name, entry] : _impl->entries)
      names.push_back(name);
  }
  const uint64_t before = revision();
  for (const auto &name : names) {
    if (_impl->isStale(name)) {
      _impl->put(name);
    } else if (moved) {
      Entry entry = readGraph(name);
      std::lock_guard lock(_impl->mutex);
      Entry &known = _impl->entries[name];
      if (known.definition->assetPath == entry.definition->assetPath &&
          known.definition->error == entry.definition->error &&
          known.file == entry.file)
        continue;
      entry.stamp = ++_impl->revision;
      known = std::move(entry);
    }
  }
  return revision() != before;
}

uint64_t PhGraphLibrary::revision() const { return _impl->revision; }

void PhGraphLibrary::clear() {
  std::lock_guard lock(_impl->mutex);
  _impl->entries.clear();
}

std::string PhGraphLibrary::nameFor(const std::string &name,
                                    const std::string &unnamed,
                                    const std::string &former,
                                    const std::string &chosen) {
  const auto nameOf = [&](const std::string &graph) {
    const auto found = graph.empty() ? nullptr : find(graph);
    return found && found->error.empty() ? found->name : unnamed;
  };
  return name == unnamed || name == nameOf(former) ? nameOf(chosen) : name;
}

const char *PhGraphLibrary::assetTypeFor(const std::string &family) {
  return family.empty() ? "GraphResource" : "ShaderFunctionResource";
}

std::string PhGraphLibrary::choices(const std::string &family) {
  std::string choices = "\tNone";
  auto *assets = PhEngine::instance().findSubsystem<PhAssetServer>();
  if (!assets)
    return choices;
  for (const auto &path : assets->assetPathsOfType(assetTypeFor(family)))
    if (const PhAsset *asset = assets->findByPath(path))
      choices += "\n" + asset->id + "\t" + fs::path(path).stem().string();
  return choices;
}
