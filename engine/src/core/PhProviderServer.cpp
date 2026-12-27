#include "core/PhProviderServer.hpp"

#include "core/PhProvided.hpp"
#include "reflection/PhReflection.hpp"

#include <algorithm>
#include <map>
#include <shared_mutex>

struct PhProviderServer::Impl {
  struct Entry {
    std::shared_ptr<PhProvider> provider;
    std::string name;
    // The plugin it came with; empty for the engine's own.
    std::string plugin;
    // Shared by each lease (a call under way), taken whole by remove().
    std::shared_ptr<std::shared_mutex> use =
        std::make_shared<std::shared_mutex>();

    // Under the list's lock: one taken after it could come once remove() has
    // waited for the calls under way.
    Leased lease() const { return {provider, use, std::shared_lock(*use)}; }
  };
  struct Kind {
    std::vector<Entry> entries;
    std::string defaultName;
  };

  mutable std::shared_mutex mutex;
  std::map<std::string, Kind, std::less<>> kinds;

  std::mutex heldMutex;
  std::vector<std::weak_ptr<Held>> held;

  PhSignal<PhProviderRemovedEvent> removed;

  const Entry *find(std::string_view kind, std::string_view name) const {
    const auto it = kinds.find(kind);
    if (it == kinds.end())
      return nullptr;
    for (const Entry &entry : it->second.entries)
      if (entry.name == name)
        return &entry;
    return nullptr;
  }

  // What it handed out goes, and whoever listens is told, before the provider
  // itself is let go. Outside the list's lock: a listener may ask the list.
  void letGo(const std::string &kind, const std::string &name) {
    removed.notify({kind, name});

    const std::lock_guard lock(heldMutex);
    std::erase_if(held, [](const auto &weak) { return weak.expired(); });
    for (const auto &weak : held)
      if (auto each = weak.lock();
          each && each->kind == kind && each->provider == name) {
        const std::lock_guard heldLock(each->mutex);
        each->drop();
      }
  }
};

std::string PhProviderServer::Held::gone() const {
  return "'" + (method.empty() ? provider : method) +
         "' is gone: its plugin was unloaded.";
}

PhProviderServer::PhProviderServer() : _impl(std::make_unique<Impl>()) {}

// Finalized if it was not: the ledger holds a way back into it (setDefault).
PhProviderServer::~PhProviderServer() { finalize(); }

bool PhProviderServer::initialize() { return true; }

void PhProviderServer::finalize() {
  std::vector<std::pair<std::string, std::string>> all;
  {
    const std::shared_lock lock(_impl->mutex);
    for (const auto &[kind, list] : _impl->kinds)
      for (const auto &entry : list.entries)
        all.emplace_back(kind, entry.name);
  }
  for (auto it = all.rbegin(); it != all.rend(); ++it)
    remove(it->first, it->second);
  const std::unique_lock lock(_impl->mutex);
  for (const auto &[kind, list] : _impl->kinds)
    PhProvided::setDefault(kind, {});
  _impl->kinds.clear();
}

void PhProviderServer::addOf(std::string_view kind,
                             std::shared_ptr<PhProvider> provider) {
  if (!provider)
    return;
  const std::string name = provider->name();
  if (name.empty())
    return;
  const std::string kindName(kind);
  if (_impl->find(kind, name))
    _impl->letGo(kindName, name);

  // Whose it is, for an export to know which plugin to ship.
  PhProvided::note(kind, name);
  for (const std::string &offered : provider->offeredNames())
    PhProvided::note(kind, offered);

  const std::unique_lock lock(_impl->mutex);
  auto [it, added] = _impl->kinds.try_emplace(kindName);
  if (added)
    PhProvided::setDefault(
        kind, [this, kindName] { return getDefaultName(kindName); });
  auto &entries = it->second.entries;
  Impl::Entry entry{std::move(provider), name, PhProvided::current()};
  const auto same = std::ranges::find(entries, name, &Impl::Entry::name);
  if (same != entries.end())
    *same = std::move(entry);
  else
    entries.push_back(std::move(entry));
}

std::vector<std::shared_ptr<PhProvider>>
PhProviderServer::allOf(std::string_view kind) const {
  const std::shared_lock lock(_impl->mutex);
  std::vector<std::shared_ptr<PhProvider>> found;
  if (const auto it = _impl->kinds.find(kind); it != _impl->kinds.end())
    for (const auto &entry : it->second.entries)
      found.push_back(entry.provider);
  return found;
}

std::shared_ptr<PhProvider>
PhProviderServer::findOf(std::string_view kind, std::string_view name) const {
  const std::shared_lock lock(_impl->mutex);
  const Impl::Entry *entry = _impl->find(kind, name);
  return entry ? entry->provider : nullptr;
}

std::shared_ptr<PhProvider>
PhProviderServer::chooseOf(std::string_view kind, std::string_view name) const {
  if (!name.empty())
    return findOf(kind, name);
  const std::shared_lock lock(_impl->mutex);
  const auto it = _impl->kinds.find(kind);
  if (it == _impl->kinds.end() || it->second.entries.empty())
    return nullptr;
  if (const Impl::Entry *chosen = _impl->find(kind, it->second.defaultName))
    return chosen->provider;
  return it->second.entries.front().provider;
}

void PhProviderServer::setDefault(const std::string &kind,
                                  const std::string &name) {
  const std::unique_lock lock(_impl->mutex);
  _impl->kinds[kind].defaultName = name;
}

void PhProviderServer::remove(std::string_view kind, std::string_view name) {
  if (!findOf(kind, name))
    return;
  const std::string kindName(kind);
  const std::string providerName(name);
  _impl->letGo(kindName, providerName);
  Impl::Entry going;
  {
    const std::unique_lock lock(_impl->mutex);
    auto &entries = _impl->kinds[kindName].entries;
    const auto it =
        std::ranges::find(entries, providerName, &Impl::Entry::name);
    if (it == entries.end())
      return;
    going = std::move(*it);
    entries.erase(it);
  }
  // No new lease finds it now; a call under way finishes first, since what
  // comes after this may unmap its code.
  {
    const std::unique_lock waitForCalls(*going.use);
  }
  // Destroyed here, outside the lock: its destructor is its plugin's code.
  going.provider.reset();
}

PhProviderServer::Leased
PhProviderServer::leaseOf(std::string_view kind, std::string_view name) const {
  const std::shared_lock lock(_impl->mutex);
  const auto it = _impl->kinds.find(kind);
  if (it == _impl->kinds.end() || it->second.entries.empty())
    return {};
  const Impl::Entry *chosen = nullptr;
  if (!name.empty())
    chosen = _impl->find(kind, name);
  else if (!(chosen = _impl->find(kind, it->second.defaultName)))
    chosen = &it->second.entries.front();
  return chosen ? chosen->lease() : Leased{};
}

std::vector<PhProviderServer::Leased>
PhProviderServer::leaseAllOf(std::string_view kind) const {
  const std::shared_lock lock(_impl->mutex);
  std::vector<Leased> found;
  if (const auto it = _impl->kinds.find(kind); it != _impl->kinds.end())
    for (const auto &entry : it->second.entries)
      found.push_back(entry.lease());
  return found;
}

void PhProviderServer::removeAllOf(const std::string &pluginId) {
  if (pluginId.empty())
    return;
  std::vector<std::pair<std::string, std::string>> theirs;
  {
    const std::shared_lock lock(_impl->mutex);
    for (const auto &[kind, list] : _impl->kinds)
      for (const auto &entry : list.entries)
        if (entry.plugin == pluginId)
          theirs.emplace_back(kind, entry.name);
  }
  for (auto it = theirs.rbegin(); it != theirs.rend(); ++it)
    remove(it->first, it->second);
}

void PhProviderServer::keep(std::shared_ptr<Held> held) {
  const std::lock_guard lock(_impl->heldMutex);
  std::erase_if(_impl->held, [](const auto &weak) { return weak.expired(); });
  _impl->held.push_back(std::move(held));
}

PhSignal<PhProviderRemovedEvent> &PhProviderServer::removed() {
  return _impl->removed;
}

std::vector<std::string> PhProviderServer::kinds() const {
  const std::shared_lock lock(_impl->mutex);
  std::vector<std::string> kinds;
  for (const auto &[kind, list] : _impl->kinds)
    if (!list.entries.empty())
      kinds.push_back(kind);
  return kinds;
}

std::vector<std::string>
PhProviderServer::getNames(const std::string &kind) const {
  const std::shared_lock lock(_impl->mutex);
  std::vector<std::string> names;
  if (const auto it = _impl->kinds.find(kind); it != _impl->kinds.end())
    for (const auto &entry : it->second.entries)
      names.push_back(entry.name);
  return names;
}

std::string PhProviderServer::getOwner(const std::string &kind,
                                       const std::string &name) const {
  const std::shared_lock lock(_impl->mutex);
  const Impl::Entry *entry = _impl->find(kind, name);
  return entry ? entry->plugin : std::string();
}

std::string PhProviderServer::getDefaultName(const std::string &kind) const {
  const std::shared_lock lock(_impl->mutex);
  const auto it = _impl->kinds.find(kind);
  if (it == _impl->kinds.end() || it->second.entries.empty())
    return {};
  if (_impl->find(kind, it->second.defaultName))
    return it->second.defaultName;
  return it->second.entries.front().name;
}

PH_REGISTRATION {
  PhType<PhProviderRemovedEvent>("ProviderRemovedEvent")
      .module("Core")
      .constructor<>()
      .property("kind", &PhProviderRemovedEvent::kind)
      .property("name", &PhProviderRemovedEvent::name);

  PhType<PhProviderServer>("ProviderServer")
      .module("Core")
      .base<PhSubsystem>()
      .signal("removed", &PhProviderServer::removed)
      .typeMeta(PhMeta::Description,
                "The providers there are -- physics and ML backends, AI "
                "providers, ways of finding faces or flow -- by kind, in the "
                "order they came. Most come with plugins.")
      .method("kinds", &PhProviderServer::kinds)
      .meta(PhMeta::ReadOnly)
      .meta(PhMeta::Description,
            "The kinds there are providers of: physics, physics2d, kinematics, "
            "ml, ai, face, opticalFlow, boxTracking, calibration.")
      .method("getNames", &PhProviderServer::getNames)
      .params({"kind"})
      .meta(PhMeta::ReadOnly)
      .meta(PhMeta::Description,
            "The providers of a kind, by name, in the order they came. A "
            "property that picks one (PhMeta::ProviderKind) takes these.")
      .method("getOwner", &PhProviderServer::getOwner)
      .params({"kind", "name"})
      .meta(PhMeta::ReadOnly)
      .meta(PhMeta::Description,
            "The plugin a provider came with; empty for the engine's own.")
      .method("setDefault", &PhProviderServer::setDefault)
      .params({"kind", "name"})
      .meta(PhMeta::Description,
            "The provider an empty name picks for a kind, while it is there "
            "(the first one otherwise).")
      .method("getDefaultName", &PhProviderServer::getDefaultName)
      .params({"kind"})
      .meta(PhMeta::ReadOnly)
      .meta(PhMeta::Description,
            "The provider an empty name picks: the default when one is set, "
            "the first otherwise.");
}

PhProviderCallStop::PhProviderCallStop(PhProviderServer &server,
                                       std::string_view kind, std::string name,
                                       std::stop_token caller)
    : _server(server) {
  _asked.emplace(std::move(caller),
                 std::function<void()>([this] { _halt.request_stop(); }));
  _listening = _server.removed().connect(
      [this, kind = std::string(kind),
       name = std::move(name)](const PhProviderRemovedEvent &event) {
        if (event.kind == kind && event.name == name)
          _halt.request_stop();
      });
}

PhProviderCallStop::~PhProviderCallStop() {
  _server.removed().disconnect(_listening);
}
