#include "scene/graph/run/PhGraphLibrary.hpp"

#include "PhEngine.hpp"
#include "asset/PhAssetServer.hpp"
#include "os/PhFilePath.hpp"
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

struct Entry {
  std::shared_ptr<const PhGraphDefinition> definition;
  std::string file; // empty when there is none
  fs::file_time_type written;
  uint64_t stamp = 0;
};

fs::file_time_type timeOf(const std::string &file) {
  std::error_code ignored;
  return fs::last_write_time(file, ignored);
}

Entry readGraph(const std::string &graph) {
  Entry entry;
  PhGraphDefinition definition;
  auto *assets = PhEngine::getInstance().findSubsystem<PhAssetServer>();
  const PhAsset *asset = assets ? assets->getById(graph) : nullptr;
  if (assets && !asset)
    asset = assets->getByPath(graph);
  if (!asset || asset->typeName != "GraphScene") {
    definition.name = graph;
    definition.error = "there is no graph \"" + graph + "\"";
  } else {
    const std::string path = assets->pathForId(asset->id);
    entry.file = PhAssetServer::resolveSource(*asset);
    // Before reading: a write during it is seen as a change after.
    entry.written = timeOf(entry.file);
    definition =
        phReadGraph(PhArchiveFile::read(
                        entry.file, entry.file.ends_with(".graph")
                                        ? PhArchive::Format::YAML
                                        : PhArchive::inferFormat(entry.file))
                        .value_or(PhArchive()),
                    fs::path(path).stem().string());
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

  // Unlocked while it reads.
  std::shared_ptr<const PhGraphDefinition> put(const std::string &graph) {
    Entry entry = readGraph(graph);
    std::lock_guard lock(mutex);
    entry.stamp = ++revision;
    const auto definition = entry.definition;
    entries[graph] = std::move(entry);
    return definition;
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
    return it == entries.end() ||
           (!it->second.file.empty() &&
            timeOf(it->second.file) != it->second.written);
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

std::string PhGraphLibrary::choices() {
  std::string choices = "\tNone";
  auto *assets = PhEngine::getInstance().findSubsystem<PhAssetServer>();
  if (!assets)
    return choices;
  for (const auto &path : assets->assetPathsOfType("GraphScene"))
    if (const PhAsset *asset = assets->getByPath(path))
      choices += "\n" + asset->id + "\t" + fs::path(path).stem().string();
  return choices;
}
