#include "PhRfidServer.hpp"
#include "PhLog.hpp"
#include "PhMockRfidProvider.hpp"
#include "PhReflection.hpp"
#include "PhRfidProvider.hpp"
#include "PhRfidSettings.hpp"
#include "PhSettingsServer.hpp"
#include <condition_variable>
#include <map>
#include <mutex>
#include <thread>
#include <unordered_map>
#include <utility>

namespace {

// How long one poll blocks before the loop looks at its mailbox again.
//
// It is the upper bound on how long a memory request waits before it starts, so
// it cannot be long; it is also how often an idle reader is asked, so it cannot
// be tiny. A card write that occasionally takes an extra tenth of a second is
// the kind of fault nobody traces back to a constant, which is why this is the
// only place the number appears.
constexpr auto kPollTimeout = std::chrono::milliseconds(100);

// Split "provider:local" at the first colon. Provider names carry no colon;
// reader ids may (PC/SC spells readers "ACS ACR122U 00 00").
std::pair<std::string, std::string> splitReaderId(const std::string &id) {
  const size_t colon = id.find(':');
  if (colon == std::string::npos)
    return {};
  return {id.substr(0, colon), id.substr(colon + 1)};
}

} // namespace

struct PhRfidServer::Impl {
  // One in-flight call to runOnReader. Shared with the loop so that abandoning
  // it (the reader closed first) and completing it look the same to the waiter.
  struct Request {
    std::function<void(PhRfidReader &)> fn;
    bool done = false;
    bool ran = false;
  };

  // An open reader and the thread that owns it. Held by shared_ptr so a thread
  // waiting in runOnReader keeps the mutex and condition variable it is waiting
  // on alive even if the reader is closed underneath it.
  struct Reader {
    std::unique_ptr<PhRfidReader> reader;
    std::string providerName;

    mutable std::mutex mutex;
    std::condition_variable finished; // a request completed or was abandoned
    std::map<Subscription, TagCallback>
        subscribers; // a null callback is a hold
    std::vector<std::shared_ptr<Request>> requests;
    PhRfidTag tag;
    bool present = false;
    bool closing = false;
    std::thread::id loopThread;

    // Declared last: ~Reader stops and joins the loop before the state it
    // touches is destroyed.
    std::jthread loop;

    // Called before the entry is dropped from the map. Stops the loop, then
    // releases anyone waiting on a request that will now never run.
    void shutdown() {
      loop.request_stop();
      if (loop.joinable())
        loop.join();
      {
        std::lock_guard<std::mutex> lock(mutex);
        closing = true;
        for (auto &request : requests)
          request->done = true; // `ran` stays false: the caller sees failure
        requests.clear();
      }
      finished.notify_all();
    }

    ~Reader() { shutdown(); }
  };

  mutable std::mutex mutex; // guards providers, readers, subscriptions, nextId
  std::unordered_map<std::string, std::shared_ptr<PhRfidProvider>> providers;
  std::unordered_map<std::string, std::shared_ptr<Reader>>
      readers;                                                 // by full id
  std::unordered_map<Subscription, std::string> subscriptions; // -> reader id
  Subscription nextId = 1;

  std::shared_ptr<Reader> findReader(const std::string &readerId) const {
    auto it = readers.find(readerId);
    return it != readers.end() ? it->second : nullptr;
  }

  // Detach every reader belonging to `providerName`. The caller shuts them down
  // after releasing the lock, because shutdown() joins a loop that may be
  // inside a callback that calls back into the server.
  std::vector<std::shared_ptr<Reader>>
  detachReadersOf(const std::string &providerName) {
    std::vector<std::shared_ptr<Reader>> detached;
    for (auto it = readers.begin(); it != readers.end();) {
      if (it->second->providerName != providerName) {
        ++it;
        continue;
      }
      std::erase_if(subscriptions, [&](const auto &entry) {
        return entry.second == it->first;
      });
      detached.push_back(std::move(it->second));
      it = readers.erase(it);
    }
    return detached;
  }

  // The reader thread: mailbox first, then one poll of the field. The order is
  // PhSceneRuntime's -- drain tasks, then advance -- and for the same reason:
  // work handed in from outside must not wait behind the step.
  static void pollLoop(std::stop_token stop, Reader *entry) {
    {
      std::lock_guard<std::mutex> lock(entry->mutex);
      entry->loopThread = std::this_thread::get_id();
    }

    while (!stop.stop_requested()) {
      for (;;) {
        std::shared_ptr<Request> request;
        {
          std::lock_guard<std::mutex> lock(entry->mutex);
          if (entry->requests.empty())
            break;
          request = entry->requests.front();
          entry->requests.erase(entry->requests.begin());
        }
        request->fn(*entry->reader);
        {
          std::lock_guard<std::mutex> lock(entry->mutex);
          request->done = true;
          request->ran = true;
        }
        entry->finished.notify_all();
      }
      if (stop.stop_requested())
        break;

      bool present;
      PhRfidTag tag;
      {
        std::lock_guard<std::mutex> lock(entry->mutex);
        present = entry->present;
        tag = entry->tag;
      }

      bool changed = false;
      if (!present) {
        PhRfidTag arrived;
        if (entry->reader->waitInsertion(kPollTimeout, arrived)) {
          tag = arrived;
          present = true;
          changed = true;
        }
      } else if (entry->reader->waitRemoval(kPollTimeout)) {
        present = false;
        changed = true;
      }
      if (!changed)
        continue;

      std::vector<TagCallback> callbacks;
      {
        std::lock_guard<std::mutex> lock(entry->mutex);
        entry->tag = tag;
        entry->present = present;
        callbacks.reserve(entry->subscribers.size());
        for (auto &[id, callback] : entry->subscribers)
          if (callback)
            callbacks.push_back(callback);
      }
      // Outside the lock: a callback may call back into the server.
      for (auto &callback : callbacks)
        callback(tag, present);
    }
  }
};

PhRfidServer::PhRfidServer() : _impl(std::make_unique<Impl>()) {}
PhRfidServer::~PhRfidServer() { finalize(); }

bool PhRfidServer::initialize() {
  // Always have a working backend so graphs that read tags run on a desktop
  // with no reader attached (and so the whole path is testable headless).
  registerProvider(std::make_shared<PhMockRfidProvider>());
  return true;
}

void PhRfidServer::finalize() {
  std::unordered_map<std::string, std::shared_ptr<Impl::Reader>> dying;
  {
    std::lock_guard<std::mutex> lock(_impl->mutex);
    dying.swap(_impl->readers);
    _impl->subscriptions.clear();
    _impl->providers.clear();
  }
  // Outside the lock: shutdown() joins each loop, which may be in a callback.
  for (auto &[id, reader] : dying)
    reader->shutdown();
}

void PhRfidServer::registerProvider(
    const std::shared_ptr<PhRfidProvider> &provider) {
  if (!provider)
    return;
  std::vector<std::shared_ptr<Impl::Reader>> dying;
  {
    std::lock_guard<std::mutex> lock(_impl->mutex);
    const std::string name = provider->name();
    // Registering over a name replaces the backend, so anything the previous
    // one had open belongs to nobody: close it here rather than leaving handles
    // whose provider has been dropped.
    if (_impl->providers.contains(name))
      dying = _impl->detachReadersOf(name);
    _impl->providers[name] = provider;
  }
  for (auto &reader : dying)
    reader->shutdown();
}

void PhRfidServer::unregisterProvider(const std::string &name) {
  std::vector<std::shared_ptr<Impl::Reader>> dying;
  {
    std::lock_guard<std::mutex> lock(_impl->mutex);
    _impl->providers.erase(name);
    // The handles and their threads are this provider's code. A plugin calls
    // this from finalize() and is unmapped immediately after, so nothing of
    // its may still be running when this returns.
    dying = _impl->detachReadersOf(name);
  }
  for (auto &reader : dying)
    reader->shutdown();
}

bool PhRfidServer::hasProvider(const std::string &name) const {
  std::lock_guard<std::mutex> lock(_impl->mutex);
  return _impl->providers.contains(name);
}

std::vector<std::string> PhRfidServer::getProviderNames() const {
  std::lock_guard<std::mutex> lock(_impl->mutex);
  std::vector<std::string> names;
  names.reserve(_impl->providers.size());
  for (const auto &[name, provider] : _impl->providers)
    names.push_back(name);
  return names;
}

std::vector<PhRfidReaderInfo> PhRfidServer::listReaders() const {
  std::vector<std::shared_ptr<PhRfidProvider>> providers;
  {
    std::lock_guard<std::mutex> lock(_impl->mutex);
    providers.reserve(_impl->providers.size());
    for (const auto &[name, provider] : _impl->providers)
      providers.push_back(provider);
  }
  // Outside the lock: enumerating can touch hardware.
  std::vector<PhRfidReaderInfo> readers;
  for (const auto &provider : providers) {
    const std::string providerName = provider->name();
    for (PhRfidReaderInfo info : provider->listReaders()) {
      info.provider = providerName;
      info.id = providerName + ":" + info.id;
      readers.push_back(std::move(info));
    }
  }
  return readers;
}

PhRfidServer::Subscription PhRfidServer::subscribe(const std::string &readerId,
                                                   TagCallback callback) {
  const auto [providerName, localId] = splitReaderId(readerId);
  if (providerName.empty())
    return 0;

  std::lock_guard<std::mutex> lock(_impl->mutex);
  auto entry = _impl->findReader(readerId);
  if (!entry) {
    auto it = _impl->providers.find(providerName);
    if (it == _impl->providers.end())
      return 0;
    auto handle = it->second->openReader(localId);
    if (!handle)
      return 0;
    entry = std::make_shared<Impl::Reader>();
    entry->reader = std::move(handle);
    entry->providerName = providerName;
    _impl->readers.emplace(readerId, entry);
    entry->loop = std::jthread(Impl::pollLoop, entry.get());
  }

  const Subscription id = _impl->nextId++;
  {
    std::lock_guard<std::mutex> readerLock(entry->mutex);
    entry->subscribers.emplace(id, std::move(callback));
  }
  _impl->subscriptions.emplace(id, readerId);
  return id;
}

void PhRfidServer::unsubscribe(Subscription subscription) {
  if (subscription == 0)
    return;
  std::shared_ptr<Impl::Reader> dying;
  {
    std::lock_guard<std::mutex> lock(_impl->mutex);
    auto it = _impl->subscriptions.find(subscription);
    if (it == _impl->subscriptions.end())
      return;
    const std::string readerId = it->second;
    _impl->subscriptions.erase(it);

    auto entry = _impl->findReader(readerId);
    if (!entry)
      return;
    bool last;
    {
      std::lock_guard<std::mutex> readerLock(entry->mutex);
      entry->subscribers.erase(subscription);
      last = entry->subscribers.empty();
    }
    if (last) {
      dying = std::move(entry);
      _impl->readers.erase(readerId);
    }
  }
  // Outside the lock: shutdown() joins the loop, which may be in a callback
  // that calls back into the server.
  if (dying)
    dying->shutdown();
}

bool PhRfidServer::currentTag(const std::string &readerId,
                              PhRfidTag &tag) const {
  std::shared_ptr<Impl::Reader> entry;
  {
    std::lock_guard<std::mutex> lock(_impl->mutex);
    entry = _impl->findReader(readerId);
  }
  if (!entry)
    return false;
  std::lock_guard<std::mutex> readerLock(entry->mutex);
  if (!entry->present)
    return false;
  tag = entry->tag;
  return true;
}

PhRfidKeyBytes PhRfidServer::resolveKey(const PhRfidKey &key) const {
  PhRfidKeyBytes resolved;
  resolved.kind = key.kind;
  if (key.name.empty())
    return resolved; // the factory default

  const PhRfidSettings *settings = PhSettingsServer::section<PhRfidSettings>();
  const auto entry = settings
                         ? settings->keys.find(key.name)
                         : std::map<std::string, std::string>::const_iterator();
  if (!settings || entry == settings->keys.end()) {
    PH_LOG_WARN("rfid key '{}' is not set on this machine -- falling back to "
                "the factory default",
                key.name);
    return resolved;
  }
  if (!phRfidFromHex(entry->second, resolved.bytes)) {
    PH_LOG_WARN("rfid key '{}' is not hex", key.name);
    resolved.bytes.clear();
  }
  return resolved;
}

bool PhRfidServer::runOnReader(
    const std::string &readerId,
    const std::function<void(PhRfidReader &)> &request) {
  if (!request)
    return false;
  std::shared_ptr<Impl::Reader> entry;
  {
    std::lock_guard<std::mutex> lock(_impl->mutex);
    entry = _impl->findReader(readerId);
  }
  if (!entry)
    return false;

  // Called from a tag callback, which already runs on this reader's thread:
  // queueing would wait for a loop that is waiting for us.
  bool onLoopThread;
  {
    std::lock_guard<std::mutex> readerLock(entry->mutex);
    if (entry->closing)
      return false;
    onLoopThread = entry->loopThread == std::this_thread::get_id();
  }
  if (onLoopThread) {
    request(*entry->reader);
    return true;
  }

  auto pending = std::make_shared<Impl::Request>();
  pending->fn = request;
  std::unique_lock<std::mutex> readerLock(entry->mutex);
  if (entry->closing)
    return false;
  entry->requests.push_back(pending);
  entry->finished.wait(readerLock, [&] { return pending->done; });
  return pending->ran;
}

// Shared RFID enums, reflected once for every RFID node's editor.
PH_REGISTRATION {
  PhEnum<PhRfidTechnology>("RfidTechnology")
      .module("RFID")
      .value("Unknown", PhRfidTechnology::Unknown)
      .value("Iso14443A", PhRfidTechnology::Iso14443A)
      .value("Iso14443B", PhRfidTechnology::Iso14443B)
      .value("Iso15693", PhRfidTechnology::Iso15693)
      .value("Felica", PhRfidTechnology::Felica)
      .value("LowFrequency", PhRfidTechnology::LowFrequency);
  PhEnum<PhRfidKeyKind>("RfidKeyKind")
      .module("RFID")
      .value("None", PhRfidKeyKind::None)
      .value("MifareA", PhRfidKeyKind::MifareA)
      .value("MifareB", PhRfidKeyKind::MifareB)
      .value("NtagPassword", PhRfidKeyKind::NtagPassword)
      .value("DesFireAes", PhRfidKeyKind::DesFireAes);
}

PH_REGISTRATION {
  PhType<PhRfidServer>("RfidServer")
      .module("RFID")
      .base_class<PhSubsystem>()
      .base_class<PhObject>()
      .method("hasProvider", &PhRfidServer::hasProvider)
      .params({"name"})
      .method("getProviderNames", &PhRfidServer::getProviderNames);
}
