#pragma once

#include <reflection/PhApi.hpp>
#include <reflection/PhTypeChain.hpp>
#include <reflection/PhTypeInfo.hpp>
#include <reflection/PhTypeRegistry.hpp>
#include <reflection/PhVariant.hpp>

#include <algorithm>
#include <memory>
#include <mutex>
#include <shared_mutex>
#include <string>
#include <string_view>
#include <vector>

// One registry shape for every codec domain (image, 3D, point cloud, video,
// audio). The domains keep their own interfaces -- a decode result is genuinely
// different per domain -- but the machinery around them is shared instead of
// copied per domain.
//
// Codecs are discovered through reflection: any constructible type deriving
// from `Codec`'s reflected base is instantiated automatically, so adding a
// format is writing a reflected class and nothing else. A plugin only has to
// link. Ordering is explicit via type_meta("priority") (higher wins) rather
// than "whoever registered last".
//
//   PH_REGISTRATION {
//     PhType<PhPngCodec>("PngCodec")
//         .constructor<>()
//         .base_class<PhImageCodecInterface>()
//         .type_meta(PhMeta::Priority, 0);
//   }
//
// Codecs configured at runtime (a decoder bound to a device, a test double) can
// still be added by hand; those take precedence over the reflected ones.
//
// This lives below the subsystem layer on purpose: PhImage and friends decode
// without an initialized engine, so the accessors are process-wide like
// PhTypeRegistry rather than PhSubsystem-owned.
// Every codec registry, whichever layer keeps it, is on one list while it
// lives, so PhRefreshCodecs() empties them all before a plugin's code goes.
class PH_API PhCodecRegistryBase {
public:
  PhCodecRegistryBase();
  virtual ~PhCodecRegistryBase();
  PhCodecRegistryBase(const PhCodecRegistryBase &) = delete;
  PhCodecRegistryBase &operator=(const PhCodecRegistryBase &) = delete;

  // Drop discovered codecs so the next lookup re-runs discovery. Automatic on
  // type-count changes; explicit calls are for tests and plugin unloads.
  virtual void refresh() = 0;
};

template <typename Codec> class PhCodecRegistry : public PhCodecRegistryBase {
public:
  explicit PhCodecRegistry(std::string baseTypeName)
      : _baseTypeName(std::move(baseTypeName)) {}

  // Runtime-configured codec; takes precedence over reflected ones, most
  // recently added first.
  void add(std::shared_ptr<Codec> codec) {
    if (!codec)
      return;
    std::unique_lock lock(_mutex);
    _manual.push_back(std::move(codec));
  }

  void remove(std::string_view name) {
    std::unique_lock lock(_mutex);
    std::erase_if(_manual, [name](const std::shared_ptr<Codec> &codec) {
      return codec && codec->name() == name;
    });
  }

  void refresh() override {
    std::unique_lock lock(_mutex);
    _discovered.clear();
    _discoveredTypeCount = 0;
  }

  // First codec accepting the input, in resolution order. `accepts` receives a
  // const Codec & and answers whether it handles this input -- the matching
  // rules stay in the domain interface (header sniffing, extension, ...).
  template <typename Fn> Codec *findIf(Fn &&accepts) const {
    std::shared_lock lock(_mutex);
    ensureDiscovered(lock);
    for (auto it = _manual.rbegin(); it != _manual.rend(); ++it)
      if (*it && accepts(static_cast<const Codec &>(**it)))
        return it->get();
    for (const auto &codec : _discovered)
      if (codec && accepts(static_cast<const Codec &>(*codec)))
        return codec.get();
    return nullptr;
  }

  // Resolution order, manual codecs first.
  std::vector<std::shared_ptr<Codec>> all() const {
    std::shared_lock lock(_mutex);
    ensureDiscovered(lock);
    std::vector<std::shared_ptr<Codec>> result(_manual.rbegin(),
                                               _manual.rend());
    result.insert(result.end(), _discovered.begin(), _discovered.end());
    return result;
  }

private:
  // Re-runs discovery when types have appeared since last time (plugin load).
  // Called under a shared lock, which it upgrades for the rebuild.
  void ensureDiscovered(std::shared_lock<std::shared_mutex> &lock) const {
    const size_t typeCount = PhTypeRegistry::getTypeCount();
    if (!_discovered.empty() && typeCount == _discoveredTypeCount)
      return;

    lock.unlock();
    {
      std::unique_lock write(_mutex);
      if (_discovered.empty() || typeCount != _discoveredTypeCount) {
        _discovered = discover();
        _discoveredTypeCount = typeCount;
      }
    }
    lock.lock();
  }

  std::vector<std::shared_ptr<Codec>> discover() const {
    PhTypeInfo *base = PhTypeRegistry::getTypeByName(_baseTypeName);
    if (!base)
      return {};

    struct Entry {
      std::shared_ptr<Codec> codec;
      int64_t priority = 0;
      std::string name;
    };
    std::vector<Entry> entries;

    for (PhTypeInfo *type : PhTypeRegistry::getAllDerivedTypes(base)) {
      if (!type || type->isAbstract() || type->getConstructorCount() == 0)
        continue;
      std::shared_ptr<void> object = type->create().getObjectRef();
      if (!object)
        continue;
      void *raw = PhTypeChain::upcast(type, base, object.get());
      if (!raw)
        continue;

      const PhVariant priority =
          PhTypeChain::findMetadata(type, PhMeta::Priority);
      entries.push_back(
          {std::shared_ptr<Codec>(object, static_cast<Codec *>(raw)),
           priority.isValid() ? priority.toInteger() : 0, type->getName()});
    }

    // Highest priority first; type name breaks ties so the order never depends
    // on reflection registration order.
    std::ranges::stable_sort(entries, [](const Entry &a, const Entry &b) {
      return a.priority != b.priority ? a.priority > b.priority
                                      : a.name < b.name;
    });

    std::vector<std::shared_ptr<Codec>> result;
    result.reserve(entries.size());
    for (auto &entry : entries)
      result.push_back(std::move(entry.codec));
    return result;
  }

  std::string _baseTypeName;
  mutable std::shared_mutex _mutex;
  std::vector<std::shared_ptr<Codec>> _manual;
  mutable std::vector<std::shared_ptr<Codec>> _discovered;
  mutable size_t _discoveredTypeCount = 0;
};
