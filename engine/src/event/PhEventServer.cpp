#include "PhEventServer.hpp"
#include <SDL3/SDL.h>
#include <algorithm>
#include <mutex>
#include <typeindex>
#include <unordered_map>
#include <vector>

static uint32_t sdlModToPhMod(SDL_Keymod mod) {
  uint32_t result = PhModNone;
  if (mod & SDL_KMOD_SHIFT)
    result |= PhModShift;
  if (mod & SDL_KMOD_CTRL)
    result |= PhModCtrl;
  if (mod & SDL_KMOD_ALT)
    result |= PhModAlt;
  return result;
}

struct PhEventServer::Impl {
  struct Subscriber {
    ListenerId id;
    std::type_index type;
    std::function<void(const PhEvent &)> callback;
  };

  std::vector<Subscriber> subscribers;
  ListenerId nextId = 1;

  std::mutex queuesMutex;
  std::vector<PhEventQueue *> queues;
  std::unordered_map<PhObject *, PhEventQueue *> ownerQueues;
};

PhEventServer::PhEventServer() : _impl(std::make_unique<Impl>()) {}
PhEventServer::~PhEventServer() = default;

bool PhEventServer::initialize() { return true; }
void PhEventServer::finalize() { _impl->subscribers.clear(); }

PhEventServer::ListenerId
PhEventServer::subscribeInternal(std::type_index type,
                                 std::function<void(const PhEvent &)> callback) {
  ListenerId id = _impl->nextId++;
  _impl->subscribers.push_back({id, type, std::move(callback)});
  return id;
}

void PhEventServer::unsubscribe(ListenerId id) {
  auto &subs = _impl->subscribers;
  subs.erase(std::remove_if(subs.begin(), subs.end(),
                             [id](const Impl::Subscriber &s) {
                               return s.id == id;
                             }),
             subs.end());
}

void PhEventServer::pushEvent(PhEvent event) {
  std::type_index type = std::visit(
      [](const auto &e) { return std::type_index(typeid(e)); }, event);

  for (auto &sub : _impl->subscribers) {
    if (sub.type == type)
      sub.callback(event);
  }

  std::lock_guard lock(_impl->queuesMutex);
  for (auto *queue : _impl->queues)
    queue->enqueue(event);
}

void PhEventServer::pushEvent(PhObject *target, PhEvent event) {
  std::type_index type = std::visit(
      [](const auto &e) { return std::type_index(typeid(e)); }, event);

  for (auto &sub : _impl->subscribers) {
    if (sub.type == type)
      sub.callback(event);
  }

  std::lock_guard lock(_impl->queuesMutex);
  if (auto it = _impl->ownerQueues.find(target); it != _impl->ownerQueues.end())
    it->second->enqueue(event);
}

void PhEventServer::registerQueue(PhObject *owner, PhEventQueue *queue) {
  std::lock_guard lock(_impl->queuesMutex);
  _impl->queues.push_back(queue);
  _impl->ownerQueues[owner] = queue;
}

void PhEventServer::unregisterQueue(PhObject *owner) {
  std::lock_guard lock(_impl->queuesMutex);
  auto it = _impl->ownerQueues.find(owner);
  if (it == _impl->ownerQueues.end())
    return;
  auto *queue = it->second;
  auto &q = _impl->queues;
  q.erase(std::remove(q.begin(), q.end(), queue), q.end());
  _impl->ownerQueues.erase(it);
}

void PhEventServer::pollEvents() {
  SDL_Event e;
  while (SDL_PollEvent(&e)) {
    switch (e.type) {
    case SDL_EVENT_QUIT:
      pushEvent(PhQuitEvent{});
      break;
    case SDL_EVENT_KEY_DOWN:
    case SDL_EVENT_KEY_UP:
      pushEvent(PhKeyEvent{
          .keycode = static_cast<uint32_t>(e.key.key),
          .scancode = static_cast<uint32_t>(e.key.scancode),
          .action = e.type == SDL_EVENT_KEY_UP
                        ? PhKeyEvent::Action::Release
                        : (e.key.repeat ? PhKeyEvent::Action::Repeat
                                        : PhKeyEvent::Action::Press),
          .modifiers = sdlModToPhMod(e.key.mod),
      });
      break;
    case SDL_EVENT_MOUSE_BUTTON_DOWN:
    case SDL_EVENT_MOUSE_BUTTON_UP: {
      auto btn = PhMouseButtonEvent::Button::Other;
      if (e.button.button == SDL_BUTTON_LEFT)
        btn = PhMouseButtonEvent::Button::Left;
      else if (e.button.button == SDL_BUTTON_RIGHT)
        btn = PhMouseButtonEvent::Button::Right;
      else if (e.button.button == SDL_BUTTON_MIDDLE)
        btn = PhMouseButtonEvent::Button::Middle;
      pushEvent(PhMouseButtonEvent{
          .button = btn,
          .action = e.type == SDL_EVENT_MOUSE_BUTTON_DOWN
                        ? PhMouseButtonEvent::Action::Press
                        : PhMouseButtonEvent::Action::Release,
          .x = e.button.x,
          .y = e.button.y,
          .modifiers = 0,
      });
      break;
    }
    case SDL_EVENT_MOUSE_MOTION:
      pushEvent(PhMouseMoveEvent{
          .x = e.motion.x,
          .y = e.motion.y,
          .dx = e.motion.xrel,
          .dy = e.motion.yrel,
      });
      break;
    case SDL_EVENT_MOUSE_WHEEL:
      pushEvent(PhMouseScrollEvent{
          .dx = e.wheel.x,
          .dy = e.wheel.y,
      });
      break;
    case SDL_EVENT_WINDOW_RESIZED:
      pushEvent(PhViewportResizeEvent{
          .width = static_cast<uint32_t>(e.window.data1),
          .height = static_cast<uint32_t>(e.window.data2),
      });
      break;
    default:
      break;
    }
  }
}
