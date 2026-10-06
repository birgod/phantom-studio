#include "PhEventServer.hpp"
#include "PhReflection.hpp"
#include <SDL3/SDL.h>
#include <algorithm>
#include <atomic>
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

void PhEventServer::pollEvents(PhEventPollMode mode) {
  auto publishSdl = [this](PhEvent event, uint64_t timestamp) {
    pushEvent(PhEventEnvelope{
        .source = PhEventSource::SDL,
        .timestampNs = timestamp,
        .event = std::move(event),
    });
  };
  const bool publishUiEvents = mode == PhEventPollMode::All;
  auto normalizedAxis = [](int16_t value) {
    return value < 0 ? static_cast<float>(value) / 32768.0f
                     : static_cast<float>(value) / 32767.0f;
  };

  SDL_Event e;
  while (SDL_PollEvent(&e)) {
    switch (e.type) {
    case SDL_EVENT_QUIT:
      if (publishUiEvents)
        publishSdl(PhQuitEvent{}, e.common.timestamp);
      break;
    case SDL_EVENT_KEY_DOWN:
    case SDL_EVENT_KEY_UP:
      if (publishUiEvents) {
        publishSdl(
            PhKeyEvent{
                .keycode = static_cast<uint32_t>(e.key.key),
                .scancode = static_cast<uint32_t>(e.key.scancode),
                .action = e.type == SDL_EVENT_KEY_UP
                              ? PhKeyEvent::Action::Release
                              : (e.key.repeat ? PhKeyEvent::Action::Repeat
                                              : PhKeyEvent::Action::Press),
                .modifiers = sdlModToPhMod(e.key.mod),
            },
            e.key.timestamp);
      }
      break;
    case SDL_EVENT_MOUSE_BUTTON_DOWN:
    case SDL_EVENT_MOUSE_BUTTON_UP: {
      if (!publishUiEvents)
        break;
      auto btn = PhMouseButtonEvent::Button::Other;
      if (e.button.button == SDL_BUTTON_LEFT)
        btn = PhMouseButtonEvent::Button::Left;
      else if (e.button.button == SDL_BUTTON_RIGHT)
        btn = PhMouseButtonEvent::Button::Right;
      else if (e.button.button == SDL_BUTTON_MIDDLE)
        btn = PhMouseButtonEvent::Button::Middle;
      publishSdl(
          PhMouseButtonEvent{
              .button = btn,
              .action = e.type == SDL_EVENT_MOUSE_BUTTON_DOWN
                            ? PhMouseButtonEvent::Action::Press
                            : PhMouseButtonEvent::Action::Release,
              .x = e.button.x,
              .y = e.button.y,
              .modifiers = 0,
          },
          e.button.timestamp);
      break;
    }
    case SDL_EVENT_MOUSE_MOTION:
      if (publishUiEvents) {
        publishSdl(
            PhMouseMoveEvent{
                .x = e.motion.x,
                .y = e.motion.y,
                .dx = e.motion.xrel,
                .dy = e.motion.yrel,
            },
            e.motion.timestamp);
      }
      break;
    case SDL_EVENT_MOUSE_WHEEL:
      if (publishUiEvents) {
        publishSdl(
            PhMouseScrollEvent{
                .dx = e.wheel.x,
                .dy = e.wheel.y,
            },
            e.wheel.timestamp);
      }
      break;
    case SDL_EVENT_WINDOW_RESIZED:
      if (publishUiEvents) {
        publishSdl(
            PhViewportResizeEvent{
                .width = static_cast<uint32_t>(e.window.data1),
                .height = static_cast<uint32_t>(e.window.data2),
            },
            e.window.timestamp);
      }
      break;
    case SDL_EVENT_JOYSTICK_AXIS_MOTION:
      if (!SDL_IsGamepad(e.jaxis.which)) {
        publishSdl(
            PhInputAxisEvent{
                .deviceType = PhInputDeviceType::Joystick,
                .deviceId = static_cast<uint32_t>(e.jaxis.which),
                .axis = e.jaxis.axis,
                .value = normalizedAxis(e.jaxis.value),
            },
            e.jaxis.timestamp);
      }
      break;
    case SDL_EVENT_JOYSTICK_HAT_MOTION:
      if (!SDL_IsGamepad(e.jhat.which)) {
        publishSdl(
            PhInputHatEvent{
                .deviceId = static_cast<uint32_t>(e.jhat.which),
                .hat = e.jhat.hat,
                .value = e.jhat.value,
            },
            e.jhat.timestamp);
      }
      break;
    case SDL_EVENT_JOYSTICK_BUTTON_DOWN:
    case SDL_EVENT_JOYSTICK_BUTTON_UP:
      if (!SDL_IsGamepad(e.jbutton.which)) {
        publishSdl(
            PhInputButtonEvent{
                .deviceType = PhInputDeviceType::Joystick,
                .deviceId = static_cast<uint32_t>(e.jbutton.which),
                .button = e.jbutton.button,
                .pressed = e.jbutton.down,
            },
            e.jbutton.timestamp);
      }
      break;
    case SDL_EVENT_JOYSTICK_ADDED:
    case SDL_EVENT_JOYSTICK_REMOVED:
      if (!SDL_IsGamepad(e.jdevice.which)) {
        publishSdl(
            PhInputDeviceEvent{
                .deviceType = PhInputDeviceType::Joystick,
                .deviceId = static_cast<uint32_t>(e.jdevice.which),
                .action = e.type == SDL_EVENT_JOYSTICK_ADDED
                              ? PhInputDeviceEvent::Action::Added
                              : PhInputDeviceEvent::Action::Removed,
            },
            e.jdevice.timestamp);
      }
      break;
    case SDL_EVENT_GAMEPAD_AXIS_MOTION:
      publishSdl(
          PhInputAxisEvent{
              .deviceType = PhInputDeviceType::Gamepad,
              .deviceId = static_cast<uint32_t>(e.gaxis.which),
              .axis = e.gaxis.axis,
              .value = normalizedAxis(e.gaxis.value),
          },
          e.gaxis.timestamp);
      break;
    case SDL_EVENT_GAMEPAD_BUTTON_DOWN:
    case SDL_EVENT_GAMEPAD_BUTTON_UP:
      publishSdl(
          PhInputButtonEvent{
              .deviceType = PhInputDeviceType::Gamepad,
              .deviceId = static_cast<uint32_t>(e.gbutton.which),
              .button = e.gbutton.button,
              .pressed = e.gbutton.down,
          },
          e.gbutton.timestamp);
      break;
    case SDL_EVENT_GAMEPAD_ADDED:
    case SDL_EVENT_GAMEPAD_REMOVED:
    case SDL_EVENT_GAMEPAD_REMAPPED: {
      PhInputDeviceEvent::Action action = PhInputDeviceEvent::Action::Remapped;
      if (e.type == SDL_EVENT_GAMEPAD_ADDED)
        action = PhInputDeviceEvent::Action::Added;
      else if (e.type == SDL_EVENT_GAMEPAD_REMOVED)
        action = PhInputDeviceEvent::Action::Removed;
      publishSdl(
          PhInputDeviceEvent{
              .deviceType = PhInputDeviceType::Gamepad,
              .deviceId = static_cast<uint32_t>(e.gdevice.which),
              .action = action,
          },
          e.gdevice.timestamp);
      break;
    }
    case SDL_EVENT_GAMEPAD_SENSOR_UPDATE:
      publishSdl(
          PhInputSensorEvent{
              .deviceId = static_cast<uint32_t>(e.gsensor.which),
              .sensorType = e.gsensor.sensor,
              .x = e.gsensor.data[0],
              .y = e.gsensor.data[1],
              .z = e.gsensor.data[2],
              .sensorTimestamp = e.gsensor.sensor_timestamp,
          },
          e.gsensor.timestamp);
      break;
    default:
      break;
    }
  }
}

PH_REGISTRATION {
  PhType<PhEventServer>("EventServer")
      .module("Event")
      .base_class<PhSubsystem>();
}
