#include "event/PhEventServer.hpp"

#include "reflection/PhReflection.hpp"

#include <algorithm>
#include <atomic>
#include <mutex>
#include <typeindex>
#include <unordered_map>
#include <vector>

#include <SDL3/SDL.h>

struct PhEventServer::Impl {
  struct Subscriber {
    ListenerId id;
    std::type_index type;
    std::function<void(const PhEvent &)> callback;
  };

  std::vector<Subscriber> subscribers;
  ListenerId nextId = 1;
  std::atomic<uint64_t> nextSequence{1};

  std::mutex queuesMutex;
  std::vector<PhEventQueue *> queues;
  std::unordered_map<PhObject *, PhEventQueue *> ownerQueues;
};

PhEventServer::PhEventServer() : _impl(std::make_unique<Impl>()) {}
PhEventServer::~PhEventServer() = default;

bool PhEventServer::initialize() { return true; }
void PhEventServer::finalize() { _impl->subscribers.clear(); }

PhEventServer::ListenerId PhEventServer::subscribeInternal(
    std::type_index type, std::function<void(const PhEvent &)> callback) {
  ListenerId id = _impl->nextId++;
  _impl->subscribers.push_back({id, type, std::move(callback)});
  return id;
}

void PhEventServer::unsubscribe(ListenerId id) {
  auto &subs = _impl->subscribers;
  subs.erase(
      std::remove_if(subs.begin(), subs.end(),
                     [id](const Impl::Subscriber &s) { return s.id == id; }),
      subs.end());
}

void PhEventServer::pushEvent(PhEvent event) {
  pushEvent(PhEventEnvelope{
      .source = PhEventSource::Engine,
      .event = std::move(event),
  });
}

void PhEventServer::pushEvent(PhEventEnvelope event) {
  stamp(event);
  notifySubscribers(event);
  postEvent(std::move(event));
}

void PhEventServer::pushEvent(PhObject *target, PhEvent event) {
  pushEvent(target, PhEventEnvelope{
                        .source = PhEventSource::Engine,
                        .event = std::move(event),
                    });
}

void PhEventServer::pushEvent(PhObject *target, PhEventEnvelope event) {
  stamp(event);
  notifySubscribers(event);
  postEvent(target, std::move(event));
}

void PhEventServer::notifySubscribers(const PhEventEnvelope &event) {
  std::type_index type = std::visit(
      [](const auto &e) { return std::type_index(typeid(e)); }, event.event);

  for (auto &sub : _impl->subscribers) {
    if (sub.type == type)
      sub.callback(event.event);
  }
}

void PhEventServer::stamp(PhEventEnvelope &event) {
  if (event.sequence == 0) {
    event.sequence =
        _impl->nextSequence.fetch_add(1, std::memory_order_relaxed);
  }
  // Never zero, which is how an event says it has not been stamped: SDL's
  // clock starts at its first reading, and where the clock ticks coarsely
  // enough (Apple's, every 42ns) that reading is zero itself.
  if (event.timestampNs == 0)
    event.timestampNs = std::max<uint64_t>(SDL_GetTicksNS(), 1);
}

void PhEventServer::postEvent(PhEventEnvelope event) {
  stamp(event);
  std::lock_guard lock(_impl->queuesMutex);
  for (auto *queue : _impl->queues)
    queue->enqueue(event);
}

void PhEventServer::postEvent(PhObject *target, PhEventEnvelope event) {
  stamp(event);
  std::lock_guard lock(_impl->queuesMutex);
  if (auto it = _impl->ownerQueues.find(target); it != _impl->ownerQueues.end())
    it->second->enqueue(std::move(event));
}

void PhEventServer::registerQueue(PhObject *owner, PhEventQueue *queue) {
  std::lock_guard lock(_impl->queuesMutex);
  if (std::find(_impl->queues.begin(), _impl->queues.end(), queue) ==
      _impl->queues.end())
    _impl->queues.push_back(queue);
  _impl->ownerQueues[owner] = queue;
}

void PhEventServer::unregisterQueue(PhObject *owner, PhEventQueue *queue) {
  std::lock_guard lock(_impl->queuesMutex);
  auto it = _impl->ownerQueues.find(owner);
  if (!queue) {
    if (it == _impl->ownerQueues.end())
      return;
    queue = it->second;
  }
  if (it != _impl->ownerQueues.end() && it->second == queue)
    _impl->ownerQueues.erase(it);
  auto &q = _impl->queues;
  q.erase(std::remove(q.begin(), q.end(), queue), q.end());
}

PH_REGISTRATION {
  PhType<PhEventServer>("EventServer")
      .module("Event")
      .base_class<PhSubsystem>();
}
