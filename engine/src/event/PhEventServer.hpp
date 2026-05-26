#pragma once

#include "PhEvent.hpp"
#include "../reflection/PhApi.hpp"
#include "../core/PhSubsystem.hpp"
#include <functional>
#include <memory>
#include <typeindex>

class PH_API PhEventServer : public PhSubsystem {
public:
  using ListenerId = uint64_t;

  PhEventServer();
  ~PhEventServer() override;

  bool initialize() override;
  void finalize() override;

  template <typename T>
  ListenerId subscribe(std::function<void(const T &)> callback) {
    return subscribeInternal(std::type_index(typeid(T)),
                             [cb = std::move(callback)](const PhEvent &e) {
                               cb(std::get<T>(e));
                             });
  }

  void unsubscribe(ListenerId id);

  // Push event and immediately dispatch to subscribers.
  void pushEvent(PhEvent event);

private:
  ListenerId subscribeInternal(std::type_index type,
                               std::function<void(const PhEvent &)> callback);

  struct Impl;
  std::unique_ptr<Impl> _impl;
};
