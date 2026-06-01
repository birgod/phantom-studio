#pragma once

#include "PhEvent.hpp"
#include "PhEventQueue.hpp"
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

  // Push event: dispatch to immediate subscribers and enqueue to registered queues.
  void pushEvent(PhEvent event);

  // Drain SDL's event queue and dispatch translated events. Call from main thread.
  void pollEvents();

  void registerQueue(PhEventQueue *queue);
  void unregisterQueue(PhEventQueue *queue);

private:
  ListenerId subscribeInternal(std::type_index type,
                               std::function<void(const PhEvent &)> callback);

  struct Impl;
  std::unique_ptr<Impl> _impl;
};
