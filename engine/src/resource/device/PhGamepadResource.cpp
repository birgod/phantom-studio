#include "resource/device/PhGamepadResource.hpp"

#include "PhEngine.hpp"
#include "core/PhFrameStamp.hpp"
#include "input/PhInputServer.hpp"
#include "reflection/PhReflection.hpp"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cmath>
#include <mutex>

namespace {

// Every edge kept for a graph stepping far slower than the pad reports.
constexpr size_t kStateHistory = 256;
// An IMU at a few hundred Hz, read at 60.
constexpr size_t kMotionHistory = 512;

constexpr uint32_t kNoPad = 0;

bool containsIgnoringCase(const std::string &text, const std::string &part) {
  if (part.empty())
    return true;
  auto lower = [](unsigned char c) { return std::tolower(c); };
  return std::search(text.begin(), text.end(), part.begin(), part.end(),
                     [&](char a, char b) { return lower(a) == lower(b); }) !=
         text.end();
}

// Radial: the stick's direction is kept, its length counted from the edge of
// the dead zone, so a slow push starts at 0 rather than jumping to it.
void applyStickDeadZone(float &x, float &y, float deadZone) {
  const float length = std::hypot(x, y);
  if (length <= deadZone || deadZone >= 1.0f) {
    x = y = 0.0f;
    return;
  }
  const float scaled =
      std::min(1.0f, (length - deadZone) / (1.0f - deadZone)) / length;
  x *= scaled;
  y *= scaled;
}

float applyTriggerDeadZone(float value, float deadZone) {
  if (value <= deadZone || deadZone >= 1.0f)
    return 0.0f;
  return std::min(1.0f, (value - deadZone) / (1.0f - deadZone));
}

PhInputServer *inputServer() {
  return PhEngine::getInstance().findSubsystem<PhInputServer>();
}

} // namespace

struct PhGamepadResource::Impl {
  PhGamepadResource *owner = nullptr;
  std::shared_ptr<PhGamepadSensor> state =
      std::make_shared<PhGamepadSensor>("Gamepad", kStateHistory);
  std::shared_ptr<PhImuSensor> motion =
      std::make_shared<PhImuSensor>("Motion", kMotionHistory);
  std::shared_ptr<PhActuator> rumbleLow, rumbleHigh;
  std::array<std::shared_ptr<PhActuator>, 3> light;

  mutable std::mutex mutex; // the settings and the names below
  std::string controller;
  int index = 0;
  float stickDeadZone = 0.1f;
  float triggerDeadZone = 0.05f;
  std::string connectedName;

  // The update() thread's: what is connected, in order, and which one is ours.
  std::vector<std::pair<uint32_t, std::string>> connected;
  std::atomic<uint32_t> bound{kNoPad};
  PhInputServer::ListenerId listener = 0;

  void start() {
    if (listener)
      return;
    auto *server = inputServer();
    if (!server)
      return;
    connected.clear();
    // Held weakly by the call: the server waits for a running call before
    // removing it, and nothing runs after.
    listener = server->addGamepadListener(
        [this](const PhGamepadEvent &event) { onEvent(event); });
  }

  void stop() {
    if (!listener)
      return;
    if (auto *server = inputServer())
      server->removeGamepadListener(listener);
    listener = 0;
    unbind();
    connected.clear();
  }

  void onEvent(const PhGamepadEvent &event) {
    switch (event.kind) {
    case PhGamepadEvent::Kind::Connected:
      if (std::ranges::none_of(
              connected, [&](const auto &c) { return c.first == event.pad; }))
        connected.emplace_back(event.pad, nameOf(event.pad));
      choose();
      if (bound == event.pad)
        publish(event, true);
      break;
    case PhGamepadEvent::Kind::Disconnected:
      std::erase_if(connected,
                    [&](const auto &c) { return c.first == event.pad; });
      choose();
      break;
    case PhGamepadEvent::Kind::State:
      if (bound == event.pad)
        publish(event, true);
      break;
    case PhGamepadEvent::Kind::Motion:
      if (bound == event.pad) {
        PhImuFrame frame;
        frame.stamp.hostTimeNs = event.timeNs;
        frame.accel = event.accel;
        frame.gyro = event.gyro;
        frame.hasAccel = event.hasAccel;
        frame.hasGyro = event.hasGyro;
        motion->publish(std::move(frame));
      }
      break;
    }
  }

  static std::string nameOf(uint32_t pad) {
    if (auto *server = inputServer())
      for (const auto &info : server->getGamepads())
        if (info.id == pad)
          return info.name;
    return {};
  }

  void publish(const PhGamepadEvent &event, bool isConnected) {
    float stickZone, triggerZone;
    {
      std::lock_guard lock(mutex);
      stickZone = stickDeadZone;
      triggerZone = triggerDeadZone;
    }
    PhGamepadFrame frame;
    frame.stamp.hostTimeNs = event.timeNs;
    frame.connected = isConnected;
    frame.buttons = event.buttons;
    frame.axes = event.axes;
    applyStickDeadZone(frame.axes[0], frame.axes[1], stickZone);
    applyStickDeadZone(frame.axes[2], frame.axes[3], stickZone);
    frame.axes[4] = applyTriggerDeadZone(frame.axes[4], triggerZone);
    frame.axes[5] = applyTriggerDeadZone(frame.axes[5], triggerZone);
    state->publish(std::move(frame));
  }

  // The pad the settings name now: the index-th connected one whose name
  // matches.
  void choose() {
    std::string match;
    int which;
    {
      std::lock_guard lock(mutex);
      match = controller;
      which = index;
    }
    uint32_t pick = kNoPad;
    std::string pickName;
    int seen = 0;
    for (const auto &[pad, name] : connected)
      if (containsIgnoringCase(name, match) && seen++ == which) {
        pick = pad;
        pickName = name;
        break;
      }
    if (pick == bound)
      return;
    unbind();
    if (pick == kNoPad)
      return;
    bound = pick;
    {
      std::lock_guard lock(mutex);
      connectedName = pickName;
    }
    if (auto *server = inputServer())
      server->wantGamepadMotion(pick, true);
    owner->setStreaming(true);
  }

  // Let the pad go: it stops shaking, its motion sensors can sleep, and the
  // readings say it is gone -- at rest, so nothing holds a stick pushed.
  void unbind() {
    const uint32_t pad = bound.exchange(kNoPad);
    if (pad == kNoPad)
      return;
    if (auto *server = inputServer()) {
      server->wantGamepadMotion(pad, false);
      server->setGamepadRumble(pad, 0.0f, 0.0f);
    }
    rumbleLow->reset();
    rumbleHigh->reset();
    for (auto &channel : light)
      channel->reset();
    {
      std::lock_guard lock(mutex);
      connectedName.clear();
    }
    PhGamepadEvent rest;
    rest.timeNs = PhFrameStamp::now();
    publish(rest, false);
    owner->setStreaming(false);
  }

  // Settings changed while listening: hear every pad again from the start.
  void restart() {
    if (!listener)
      return;
    stop();
    start();
  }

  void sendRumble() {
    const uint32_t pad = bound;
    if (pad == kNoPad)
      return;
    if (auto *server = inputServer())
      server->setGamepadRumble(pad, rumbleLow->target(), rumbleHigh->target());
  }

  void sendLight() {
    const uint32_t pad = bound;
    if (pad == kNoPad)
      return;
    if (auto *server = inputServer())
      server->setGamepadLight(pad, light[0]->target(), light[1]->target(),
                              light[2]->target());
  }
};

PhGamepadResource::PhGamepadResource() : _impl(std::make_shared<Impl>()) {
  _impl->owner = this;
  _impl->rumbleLow =
      std::make_shared<PhActuator>(PhActuatorType::Level, "Rumble Low");
  _impl->rumbleHigh =
      std::make_shared<PhActuator>(PhActuatorType::Level, "Rumble High");
  // Handlers read the impl, never the resource: a command can arrive on any
  // thread, and the impl outlives the resource for as long as one runs.
  std::weak_ptr<Impl> weak = _impl;
  auto rumble = [weak](float) {
    if (auto impl = weak.lock())
      impl->sendRumble();
  };
  _impl->rumbleLow->setHandler(rumble);
  _impl->rumbleHigh->setHandler(rumble);
  const char *lightNames[] = {"Light Red", "Light Green", "Light Blue"};
  for (size_t i = 0; i < 3; ++i) {
    _impl->light[i] =
        std::make_shared<PhActuator>(PhActuatorType::Level, lightNames[i]);
    _impl->light[i]->setHandler([weak](float) {
      if (auto impl = weak.lock())
        impl->sendLight();
    });
  }
  setSensors({_impl->state, _impl->motion});
  setActuators({_impl->rumbleLow, _impl->rumbleHigh, _impl->light[0],
                _impl->light[1], _impl->light[2]});
}

PhGamepadResource::~PhGamepadResource() { _impl->stop(); }

std::string PhGamepadResource::controller() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->controller;
}

void PhGamepadResource::setController(const std::string &name) {
  {
    std::lock_guard lock(_impl->mutex);
    if (_impl->controller == name)
      return;
    _impl->controller = name;
  }
  _impl->restart();
  notifyPropertyChanged("controller");
}

int PhGamepadResource::index() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->index;
}

void PhGamepadResource::setIndex(int index) {
  index = std::max(0, index);
  {
    std::lock_guard lock(_impl->mutex);
    if (_impl->index == index)
      return;
    _impl->index = index;
  }
  _impl->restart();
  notifyPropertyChanged("index");
}

float PhGamepadResource::stickDeadZone() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->stickDeadZone;
}

void PhGamepadResource::setStickDeadZone(float deadZone) {
  deadZone = std::clamp(deadZone, 0.0f, 0.95f);
  {
    std::lock_guard lock(_impl->mutex);
    if (_impl->stickDeadZone == deadZone)
      return;
    _impl->stickDeadZone = deadZone;
  }
  notifyPropertyChanged("stickDeadZone");
}

float PhGamepadResource::triggerDeadZone() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->triggerDeadZone;
}

void PhGamepadResource::setTriggerDeadZone(float deadZone) {
  deadZone = std::clamp(deadZone, 0.0f, 0.95f);
  {
    std::lock_guard lock(_impl->mutex);
    if (_impl->triggerDeadZone == deadZone)
      return;
    _impl->triggerDeadZone = deadZone;
  }
  notifyPropertyChanged("triggerDeadZone");
}

std::string PhGamepadResource::connectedName() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->connectedName;
}

std::string PhGamepadResource::getControllerListStr() const {
  auto *server = inputServer();
  return server ? server->getGamepadListStr() : std::string();
}

void PhGamepadResource::onEnable() { _impl->start(); }

void PhGamepadResource::onDisable() { _impl->stop(); }

float PhGamepadResource::getAxis(PhGamepadAxis axis) const {
  const auto frame = _impl->state->latest();
  return frame && frame->connected ? frame->axis(axis) : 0.0f;
}

bool PhGamepadResource::isButtonDown(PhGamepadButton button) const {
  const auto frame = _impl->state->latest();
  return frame && frame->connected && frame->isDown(button);
}

bool PhGamepadResource::isConnected() const {
  const auto frame = _impl->state->latest();
  return frame && frame->connected;
}

PH_REGISTRATION {
  PhType<PhGamepadResource>("GamepadResource")
      .module("Resource")
      .constructor<>()
      .base_class<PhDeviceResource>()
      .type_meta(PhMeta::Category, "Device")
      .type_meta(PhMeta::AssetIcon, "device-gamepad-2")
      .type_meta(PhMeta::AssetColor, "#3ec7a6")
      .method("getControllerListStr", &PhGamepadResource::getControllerListStr)
      .method("getAxis", &PhGamepadResource::getAxis)
      .meta(PhMeta::Description,
            "The latest reading of a stick (-1..1, +x right, +y up) or "
            "trigger (0..1); 0 while no pad is connected.")
      .method("isButtonDown", &PhGamepadResource::isButtonDown)
      .meta(PhMeta::Description, "Whether a button is down now.")
      .method("isConnected", &PhGamepadResource::isConnected)
      .meta(PhMeta::Description, "Whether a pad is being read.")
      .property(
          "controller",
          [](const PhGamepadResource &r) { return r.controller(); },
          [](PhGamepadResource &r, const std::string &v) {
            r.setController(v);
          })
      .meta("options_method", "getControllerListStr")
      .meta(PhMeta::Description,
            "Which connected pads it may be: those whose name contains this. "
            "Empty is any pad.")
      .property("index", &PhGamepadResource::index,
                &PhGamepadResource::setIndex)
      .meta(PhMeta::Description,
            "Which of those, in the order they were connected: 0 is the "
            "first. Two players with the same pads are 0 and 1.")
      .property("stickDeadZone", &PhGamepadResource::stickDeadZone,
                &PhGamepadResource::setStickDeadZone)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Max, 0.95)
      .meta(PhMeta::Step, 0.01)
      .meta(PhMeta::Description,
            "How far a stick moves before it counts. Past it the stick reads "
            "from 0, so a slow push does not jump. Pads drift a little at "
            "rest.")
      .property("triggerDeadZone", &PhGamepadResource::triggerDeadZone,
                &PhGamepadResource::setTriggerDeadZone)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Max, 0.95)
      .meta(PhMeta::Step, 0.01)
      .readonly_property("connectedName", &PhGamepadResource::connectedName)
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::Description,
            "The pad it is reading now. Empty while none matches -- connect "
            "one, or loosen controller / index.");
}
