#include "core/PhProvided.hpp"

#include <algorithm>
#include <map>
#include <mutex>
#include <utility>

namespace {

struct Registry {
  std::mutex mutex;
  // (kind, name) -> owning plugin, empty for the engine.
  std::map<std::pair<std::string, std::string>, std::string, std::less<>>
      owners;
  std::map<std::string, std::function<std::string()>, std::less<>> defaults;
};

// Never destroyed: the engine is finalized at exit by ~PhEngine, and its
// provider server writes here on the way down -- after a static made later
// than the engine would already be gone.
Registry &registry() {
  static auto *instance = new Registry;
  return *instance;
}

thread_local std::string t_plugin;

} // namespace

namespace PhProvided {

void note(std::string_view kind, std::string_view name) {
  if (name.empty())
    return;
  auto &r = registry();
  std::scoped_lock lock(r.mutex);
  r.owners[{std::string(kind), std::string(name)}] = t_plugin;
}

std::string ownerOf(std::string_view kind, std::string_view name) {
  auto &r = registry();
  std::scoped_lock lock(r.mutex);
  auto it = r.owners.find(std::pair{std::string(kind), std::string(name)});
  return it != r.owners.end() ? it->second : std::string{};
}

bool isKnown(std::string_view kind, std::string_view name) {
  auto &r = registry();
  std::scoped_lock lock(r.mutex);
  return r.owners.contains(std::pair{std::string(kind), std::string(name)});
}

std::vector<std::string> ownersOf(std::string_view kind) {
  auto &r = registry();
  std::scoped_lock lock(r.mutex);
  std::vector<std::string> owners;
  for (const auto &[key, owner] : r.owners)
    if (key.first == kind && !owner.empty() &&
        std::ranges::find(owners, owner) == owners.end())
      owners.push_back(owner);
  return owners;
}

void setDefault(std::string_view kind, std::function<std::string()> resolver) {
  auto &r = registry();
  std::scoped_lock lock(r.mutex);
  if (resolver)
    r.defaults[std::string(kind)] = std::move(resolver);
  else
    r.defaults.erase(std::string(kind));
}

std::string defaultOf(std::string_view kind) {
  std::function<std::string()> resolver;
  {
    auto &r = registry();
    std::scoped_lock lock(r.mutex);
    auto it = r.defaults.find(kind);
    if (it == r.defaults.end())
      return {};
    resolver = it->second;
  }
  // Outside the lock: the server answers under its own.
  return resolver();
}

std::string current() { return t_plugin; }

Scope::Scope(std::string plugin) : _previous(std::move(t_plugin)) {
  t_plugin = std::move(plugin);
}

Scope::~Scope() { t_plugin = std::move(_previous); }

} // namespace PhProvided
