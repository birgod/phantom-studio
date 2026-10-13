#pragma once

#include "../core/PhObject.hpp"
#include "../core/PhSubsystem.hpp"
#include "../reflection/PhApi.hpp"
#include "PhEvent.hpp"
#include "PhEventQueue.hpp"
#include <functional>
#include <memory>
#include <typeindex>

union SDL_Event;

class PH_API PhEventServer : public PhSubsystem {
public:
  using ListenerId = uint64_t;

  PhEventServer();
  ~PhEventServer() override;

  bool initialize() override;
  void finalize() override;

  template <typename T>
  ListenerId subscribe(std::function<void(const T &)> callback) {
    return subscribeInternal(
        std::type_index(typeid(T)),
        [cb = std::move(callback)](const PhEvent &e) { cb(std::get<T>(e)); });
  }

  void unsubscribe(ListenerId id);

  // Synchronous publish: notify subscribers on the caller thread, then enqueue
  // the event for scene runtimes.
  void pushEvent(PhEvent event);
  void pushEvent(PhEventEnvelope event);
  void pushEvent(PhObject *target, PhEvent event);
  void pushEvent(PhObject *target, PhEventEnvelope event);

  // Asynchronous delivery only. These never invoke immediate subscribers.
  void postEvent(PhEventEnvelope event);
  void postEvent(PhObject *target, PhEventEnvelope event);

  // Drain SDL's event queue and dispatch translated events. Call from main
  // thread.
  void pollEvents(PhEventPollMode mode = PhEventPollMode::All);
  // Translate and dispatch one SDL event, as pollEvents does for each event it
  // drains. SDL is linked statically, so on Windows a caller outside the engine
  // has an SDL of its own and cannot reach the engine's queue to push one.
  void dispatchSdlEvent(const SDL_Event &event,
                        PhEventPollMode mode = PhEventPollMode::All);

  void registerQueue(PhObject *owner, PhEventQueue *queue);
  void unregisterQueue(PhObject *owner, PhEventQueue *queue = nullptr);

private:
  void notifySubscribers(const PhEventEnvelope &event);
  void stamp(PhEventEnvelope &event);
  ListenerId subscribeInternal(std::type_index type,
                               std::function<void(const PhEvent &)> callback);

  struct Impl;
  std::unique_ptr<Impl> _impl;
};
