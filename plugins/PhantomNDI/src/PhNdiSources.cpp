#include "PhNdiSources.hpp"

#include "PhNdiReceiver.hpp"
#include "PhNdiRuntime.hpp"

#include <mutex>
#include <unordered_map>

namespace {
std::mutex g_mutex;
// One finder for the process, kept alive so discovery keeps running in the
// background and can be read without waiting.
NDIlib_find_instance_t g_finder = nullptr;
// Weak, so the map never keeps a stream open on its own: the holders decide,
// and this only makes sure they hold the *same* one.
std::unordered_map<std::string, std::weak_ptr<PhNdiReceiver>> g_receivers;

// Caller holds g_mutex.
NDIlib_find_instance_t finder() {
  if (!g_finder) {
    NDIlib_find_create_t desc;
    desc.show_local_sources = true;
    g_finder = NDIlib_find_create_v2(&desc);
  }
  return g_finder;
}

struct Found {
  std::string name;
  std::string url;
};

// Caller holds g_mutex. No wait: whatever discovery has learned so far.
// Copied out: the SDK's array is only good until the next call.
std::vector<Found> currentSources(bool start = true) {
  std::vector<Found> found;
  NDIlib_find_instance_t find = start ? finder() : g_finder;
  if (!find)
    return found;
  uint32_t count = 0;
  const NDIlib_source_t *sources =
      NDIlib_find_get_current_sources(find, &count);
  for (uint32_t i = 0; i < count; ++i)
    if (sources[i].p_ndi_name)
      found.push_back({sources[i].p_ndi_name, sources[i].p_url_address
                                                  ? sources[i].p_url_address
                                                  : ""});
  return found;
}
} // namespace

std::vector<std::string> PhNdiSources::available() {
  if (!PhNdiRuntime::available())
    return {};
  std::lock_guard lock(g_mutex);
  std::vector<std::string> names;
  for (auto &source : currentSources())
    names.push_back(std::move(source.name));
  return names;
}

std::shared_ptr<PhNdiReceiver> PhNdiSources::acquire(const std::string &name) {
  if (!PhNdiRuntime::available())
    return nullptr;

  std::lock_guard lock(g_mutex);
  auto it = g_receivers.find(name);
  if (it != g_receivers.end())
    if (auto existing = it->second.lock())
      return existing;

  // Resolve to a full stream name and its address before connecting, so the
  // receiver never has to discover anything itself.
  Found resolved;
  for (auto &candidate : currentSources())
    if (name.empty() || candidate.name.find(name) != std::string::npos) {
      resolved = std::move(candidate);
      break;
    }
  if (resolved.name.empty())
    return nullptr; // not discovered yet; the caller retries

  auto receiver = std::make_shared<PhNdiReceiver>();
  receiver->setResolvedName(resolved.name, resolved.url);
  if (!receiver->open())
    return nullptr;
  g_receivers[name] = receiver;
  return receiver;
}

PhNdiSources::Placement PhNdiSources::placement(const std::string &name,
                                                const std::string &url) {
  Placement placed;
  std::lock_guard lock(g_mutex);
  for (const auto &source : currentSources(false)) {
    if (source.name == name)
      placed.listedAt = source.url;
    else if (!url.empty() && source.url == url)
      placed.urlTakenByAnother = true;
  }
  return placed;
}

void PhNdiSources::shutdown() {
  std::lock_guard lock(g_mutex);
  // The finder is the SDK's discovery, and discovery is a thread of its own
  // (mDNS -- avahi on Linux). Left running, it kills the process on exit: the
  // module is unmapped moments later, and the thread keeps executing code that
  // is no longer there.
  if (g_finder) {
    NDIlib_find_destroy(g_finder);
    g_finder = nullptr;
  }
  // Weak, so this closes nothing -- it only stops handing out receivers whose
  // holders have already let go.
  g_receivers.clear();
}

void PhNdiSources::collect() {
  std::lock_guard lock(g_mutex);
  std::erase_if(g_receivers,
                [](const auto &entry) { return entry.second.expired(); });
}
