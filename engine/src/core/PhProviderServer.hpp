#pragma once

#include "core/PhProvider.hpp"
#include "core/PhSignal.hpp"
#include "core/PhSubsystem.hpp"
#include "reflection/PhApi.hpp"

#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <shared_mutex>
#include <stop_token>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

// The providers there are (PhProvider), one list per kind in the order they
// came. A plugin adds its own from PhPlugin::initialize() and never removes
// them: what it added is its own (PhProvided::Scope), and goes when the plugin
// does -- before the plugin's finalize(), so before its code is unmapped --
// along with everything handed out of it (hold()).
// What PhProviderServer tells.
struct PH_API PhProviderRemovedEvent {
  std::string kind;
  std::string name;
};

class PH_API PhProviderServer : public PhSubsystem {
public:
  PhProviderServer();
  ~PhProviderServer() override;
  PhProviderServer(const PhProviderServer &) = delete;
  PhProviderServer &operator=(const PhProviderServer &) = delete;

  bool initialize() override;
  void finalize() override;

  // Under its kind (T::kKind), after those already there. One of the same
  // name is replaced, and what it handed out goes first.
  template <typename T> void add(std::shared_ptr<T> provider) {
    static_assert(std::is_base_of_v<PhProvider, T>);
    addOf(T::kKind, std::move(provider));
  }
  template <typename T> std::vector<std::shared_ptr<T>> all() const {
    std::vector<std::shared_ptr<T>> found;
    for (auto &provider : allOf(T::kKind))
      found.push_back(std::static_pointer_cast<T>(std::move(provider)));
    return found;
  }
  template <typename T> std::shared_ptr<T> find(std::string_view name) const {
    return std::static_pointer_cast<T>(findOf(T::kKind, name));
  }
  // The one named, or the one an empty name means: the default if one was
  // named and is there (setDefault), the first otherwise.
  template <typename T> std::shared_ptr<T> choose(std::string_view name) const {
    return std::static_pointer_cast<T>(chooseOf(T::kKind, name));
  }

  // A provider held for one call: while a lease lives, remove() waits for it
  // (its code may be unmapped right after). For a call -- a question, making a
  // step -- not for keeping: a provider kept for longer is taken with
  // find() / choose(), and whoever keeps it lets go before its plugin goes.
  template <typename T> class Lease {
  public:
    Lease() = default;
    Lease(std::shared_ptr<T> provider, std::shared_ptr<std::shared_mutex> use,
          std::shared_lock<std::shared_mutex> lock)
        : _use(std::move(use)), _lock(std::move(lock)),
          _provider(std::move(provider)) {}
    Lease(Lease &&) = default;
    Lease &operator=(Lease &&other) noexcept {
      Lease old(std::move(other));
      std::swap(_use, old._use);
      std::swap(_lock, old._lock);
      std::swap(_provider, old._provider);
      return *this;
    }
    explicit operator bool() const { return _provider != nullptr; }
    T *operator->() const { return _provider.get(); }
    T &operator*() const { return *_provider; }

  private:
    friend class PhProviderServer;
    // Let go of last to first: the provider before the lock, or remove() goes
    // on while this still holds it and its destructor runs in unmapped code.
    std::shared_ptr<std::shared_mutex> _use;
    std::shared_lock<std::shared_mutex> _lock;
    std::shared_ptr<T> _provider;
  };
  // The one choose(name) picks, held for a call.
  template <typename T> Lease<T> lease(std::string_view name = {}) const {
    return leased<T>(leaseOf(T::kKind, name));
  }
  // Every one of a kind, each held for a call: for asking each in turn.
  template <typename T> std::vector<Lease<T>> leaseAll() const {
    std::vector<Lease<T>> found;
    for (auto &each : leaseAllOf(T::kKind))
      found.push_back(leased<T>(std::move(each)));
    return found;
  }

  void setDefault(const std::string &kind, const std::string &name);
  // Waits for the leases on it (calls under way) before letting go: what comes
  // after may unmap its code.
  void remove(std::string_view kind, std::string_view name);
  // Every provider the plugin added, last first. The plugin server calls it
  // before the plugin's finalize().
  void removeAllOf(const std::string &pluginId);

  // What a provider made -- a step, a solver, a world -- is its code, so it is
  // kept here and handed out behind a stand-in. When the provider goes the
  // thing goes first (a call under way finishes), and the stand-in answers
  // that it is gone.
  struct PH_API Held {
    std::mutex mutex;
    std::string kind;
    std::string provider;
    std::string method;
    virtual ~Held() = default;
    virtual void drop() = 0;
    std::string gone() const;
  };
  template <typename T> struct HeldOf final : Held {
    std::unique_ptr<T> made;
    void drop() override { made.reset(); }
  };
  template <typename T>
  std::shared_ptr<HeldOf<T>> hold(std::string_view kind, std::string provider,
                                  std::string method, std::unique_ptr<T> made) {
    auto held = std::make_shared<HeldOf<T>>();
    held->kind = kind;
    held->provider = std::move(provider);
    held->method = std::move(method);
    held->made = std::move(made);
    keep(held);
    return held;
  }

  // When a provider goes -- removed, replaced, or its plugin unloading --
  // before what it made and it itself are destroyed. On the thread removing
  // it.
  PhSignal<PhProviderRemovedEvent> &removed();

  std::vector<std::string> kinds() const;
  std::vector<std::string> getNames(const std::string &kind) const;
  // The plugin a provider came with; empty for the engine's own.
  std::string getOwner(const std::string &kind, const std::string &name) const;
  // The name an empty one means, empty when there is none of the kind.
  std::string getDefaultName(const std::string &kind) const;

private:
  void addOf(std::string_view kind, std::shared_ptr<PhProvider> provider);
  std::vector<std::shared_ptr<PhProvider>> allOf(std::string_view kind) const;
  std::shared_ptr<PhProvider> findOf(std::string_view kind,
                                     std::string_view name) const;
  std::shared_ptr<PhProvider> chooseOf(std::string_view kind,
                                       std::string_view name) const;
  void keep(std::shared_ptr<Held> held);
  using Leased = Lease<PhProvider>;
  template <typename T> static Lease<T> leased(Leased found) {
    return Lease<T>(std::static_pointer_cast<T>(std::move(found._provider)),
                    std::move(found._use), std::move(found._lock));
  }
  Leased leaseOf(std::string_view kind, std::string_view name) const;
  std::vector<Leased> leaseAllOf(std::string_view kind) const;

  struct Impl;
  std::unique_ptr<Impl> _impl;
};

// The stop for a long call into a provider (minutes of work: a
// reconstruction, a surface): asked when the caller's token asks, and when
// that provider goes. Removing one waits for the calls under way, so a long
// one has to be told to end or its plugin waits on it.
class PH_API PhProviderCallStop {
public:
  PhProviderCallStop(PhProviderServer &server, std::string_view kind,
                     std::string name, std::stop_token caller);
  ~PhProviderCallStop();
  PhProviderCallStop(const PhProviderCallStop &) = delete;
  PhProviderCallStop &operator=(const PhProviderCallStop &) = delete;

  std::stop_token token() const { return _halt.get_token(); }
  bool stopRequested() const { return _halt.stop_requested(); }

private:
  std::stop_source _halt;
  std::optional<std::stop_callback<std::function<void()>>> _asked;
  PhProviderServer &_server;
  PhSignal<PhProviderRemovedEvent>::ConnectionId _listening = 0;
};
