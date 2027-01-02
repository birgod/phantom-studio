#include "graph/nodes/input/PhInputNodes.hpp"

#include "PhEngine.hpp"
#include "graph/PhGraphMeta.hpp"
#include "graph/PhGraphPort.hpp"
#include "input/PhInputServer.hpp"
#include "math/PhVector.hpp"
#include "reflection/PhReflection.hpp"
#include "resource/device/PhGamepadResource.hpp"

#include <algorithm>
#include <cmath>
#include <set>

namespace {

PhInputServer *inputServer() {
  return PhEngine::instance().findSubsystem<PhInputServer>();
}

PhVariant vec2(float x, float y) {
  return PhVariant(std::make_shared<PhVector2f>(x, y));
}

// The keyboards and pointers global input reads, one per line.
std::string globalDeviceList() {
  std::string list;
  if (auto *server = inputServer())
    for (const auto &name : server->globalInputDevices()) {
      if (!list.empty())
        list += '\n';
      list += name;
    }
  return list;
}

} // namespace

// ── Keyboard ─────────────────────────────────────────────────────────────────

struct PhKeyboardNode::Impl {
  PhKey key = PhKey::None;
  PhInputScope scope = PhInputScope::Application;
  std::string device;

  bool primed = false;
  uint64_t cursor = 0;
  std::string lastKey;
  // Keys held, as this node's records say: what "down" means when it listens
  // to one keyboard, which the server's state does not tell apart.
  std::set<PhKey> held;
};

PhKeyboardNode::PhKeyboardNode() : _impl(std::make_unique<Impl>()) {
  setName("Keyboard");
  setExecutionPolicy(PhGraphExecutionPolicy::EveryFrame);
  addOutput("down", "bool");
  addOutput("key", "string");
  addExecOutput("pressed");
  addExecOutput("released");
}

PhKeyboardNode::~PhKeyboardNode() = default;

PhKey PhKeyboardNode::key() const { return _impl->key; }
void PhKeyboardNode::setKey(PhKey key) {
  if (_impl->key == key)
    return;
  _impl->key = key;
  notifyPropertyChanged("key");
}

PhInputScope PhKeyboardNode::scope() const { return _impl->scope; }
void PhKeyboardNode::setScope(PhInputScope scope) {
  if (_impl->scope == scope)
    return;
  _impl->scope = scope;
  _impl->primed = false;
  notifyPropertyChanged("scope");
}

const std::string &PhKeyboardNode::device() const { return _impl->device; }
void PhKeyboardNode::setDevice(const std::string &device) {
  if (_impl->device == device)
    return;
  _impl->device = device;
  _impl->primed = false;
  notifyPropertyChanged("device");
}

std::string PhKeyboardNode::deviceOptions() const { return globalDeviceList(); }

void PhKeyboardNode::onStart() {
  PhGraphNode::onStart();
  _impl->primed = false;
}

void PhKeyboardNode::process() {
  auto *server = inputServer();
  if (!server)
    return;
  auto &impl = *_impl;
  // From now on: a key pressed before the graph started is not "pressed"
  // now. What is held already counts as held.
  if (!impl.primed) {
    impl.primed = true;
    impl.cursor = server->keyCursor();
    impl.held.clear();
    if (impl.device.empty())
      for (PhKey key : server->getKeysDown(impl.scope))
        impl.held.insert(key);
  }

  const uint8_t scopeBit = phInputScopeBit(impl.scope);
  const auto records = server->keyRecordsSince(impl.cursor);
  bool pressed = false, released = false;
  for (const auto &record : records) {
    impl.cursor = record.sequence;
    if (!(record.scopes & scopeBit))
      continue;
    if (!impl.device.empty() &&
        server->getInputDeviceName(record.device) != impl.device)
      continue;
    switch (record.action) {
    case PhKeyRecord::Action::Press:
      impl.held.insert(record.key);
      impl.lastKey = std::string(phKeyName(record.key));
      pressed = pressed || impl.key == PhKey::None || impl.key == record.key;
      break;
    case PhKeyRecord::Action::Release:
      impl.held.erase(record.key);
      released = released || impl.key == PhKey::None || impl.key == record.key;
      break;
    case PhKeyRecord::Action::Repeat:
      break;
    }
  }

  const bool down = impl.key == PhKey::None ? !impl.held.empty()
                                            : impl.held.contains(impl.key);
  auto outs = outputs();
  outs[0]->setValue(PhVariant(down));
  outs[1]->setValue(PhVariant(impl.lastKey));
  // Fired here rather than where the key arrived: the pins belong to the
  // graph thread, and this is the step the values above became visible on.
  if (pressed)
    trigger("pressed");
  if (released)
    trigger("released");
}

// ── Mouse ────────────────────────────────────────────────────────────────────

struct PhMouseNode::Impl {
  PhMouseButton button = PhMouseButton::Left;
  PhInputScope scope = PhInputScope::Application;
  std::string device;

  bool primed = false;
  uint64_t cursor = 0;
  bool down = false;
  float x = 0.0f, y = 0.0f;
  std::string surface;
};

PhMouseNode::PhMouseNode() : _impl(std::make_unique<Impl>()) {
  setName("Mouse");
  setExecutionPolicy(PhGraphExecutionPolicy::EveryFrame);
  addOutput("position", "vec2");
  addOutput("delta", "vec2");
  addOutput("wheel", "vec2");
  addOutput("down", "bool");
  addOutput("surface", "string");
  addExecOutput("pressed");
  addExecOutput("released");
}

PhMouseNode::~PhMouseNode() = default;

PhMouseButton PhMouseNode::button() const { return _impl->button; }
void PhMouseNode::setButton(PhMouseButton button) {
  if (_impl->button == button)
    return;
  _impl->button = button;
  _impl->primed = false;
  notifyPropertyChanged("button");
}

PhInputScope PhMouseNode::scope() const { return _impl->scope; }
void PhMouseNode::setScope(PhInputScope scope) {
  if (_impl->scope == scope)
    return;
  _impl->scope = scope;
  _impl->primed = false;
  notifyPropertyChanged("scope");
}

const std::string &PhMouseNode::device() const { return _impl->device; }
void PhMouseNode::setDevice(const std::string &device) {
  if (_impl->device == device)
    return;
  _impl->device = device;
  _impl->primed = false;
  notifyPropertyChanged("device");
}

std::string PhMouseNode::deviceOptions() const { return globalDeviceList(); }

void PhMouseNode::onStart() {
  PhGraphNode::onStart();
  _impl->primed = false;
}

void PhMouseNode::process() {
  auto *server = inputServer();
  if (!server)
    return;
  auto &impl = *_impl;
  if (!impl.primed) {
    impl.primed = true;
    impl.cursor = server->pointerCursor();
    impl.down = impl.device.empty() &&
                server->isMouseButtonDown(impl.button, impl.scope);
  }

  const uint8_t scopeBit = phInputScopeBit(impl.scope);
  const uint8_t viewBit = phInputScopeBit(PhInputScope::View);
  float dx = 0.0f, dy = 0.0f, wheelX = 0.0f, wheelY = 0.0f;
  bool pressed = false, released = false;
  for (const auto &record : server->pointerRecordsSince(impl.cursor)) {
    impl.cursor = record.sequence;
    if (!(record.scopes & scopeBit))
      continue;
    if (!impl.device.empty() &&
        server->getInputDeviceName(record.device) != impl.device)
      continue;
    // On a touch screen the first finger is the mouse.
    if (record.finger > 1)
      continue;
    // A view's pointer is in the view's pixels: its presses reach the wider
    // scopes, but where it is and how far it moved belong to View nodes --
    // the application already reports the same pointer on the desktop.
    const bool geometry =
        impl.scope == PhInputScope::View || !(record.scopes & viewBit);
    if (record.hasPosition && geometry) {
      impl.x = record.x;
      impl.y = record.y;
      impl.surface = server->getInputSurfaceName(record.surface);
    }
    switch (record.kind) {
    case PhPointerRecord::Kind::Move:
      if (geometry) {
        dx += record.dx;
        dy += record.dy;
      }
      break;
    case PhPointerRecord::Kind::Wheel:
      wheelX += record.dx;
      wheelY += record.dy;
      break;
    case PhPointerRecord::Kind::Press:
      if (record.button == impl.button) {
        impl.down = true;
        pressed = true;
      }
      break;
    case PhPointerRecord::Kind::Release:
      if (record.button == impl.button) {
        impl.down = false;
        released = true;
      }
      break;
    }
  }

  auto outs = outputs();
  outs[0]->setValue(vec2(impl.x, impl.y));
  outs[1]->setValue(vec2(dx, dy));
  outs[2]->setValue(vec2(wheelX, wheelY));
  outs[3]->setValue(PhVariant(impl.down));
  outs[4]->setValue(PhVariant(impl.surface));
  if (pressed)
    trigger("pressed");
  if (released)
    trigger("released");
}

// ── Idle ─────────────────────────────────────────────────────────────────────

struct PhIdleNode::Impl {
  double idleSeconds = 60.0;
  PhInputScope scope = PhInputScope::Application;

  bool primed = false;
  uint64_t keys = 0;
  uint64_t pointers = 0;
  uint64_t seenReset = 0;
  double quiet = 0.0;
  bool isIdle = false;

  // Whether anything arrived since this was asked last.
  bool heard(const PhInputServer &server) {
    const auto take = [bit = phInputScopeBit(scope)](const auto &records,
                                                     uint64_t &cursor) {
      if (!records.empty())
        cursor = records.back().sequence;
      return std::ranges::any_of(records, [bit](const auto &each) {
        return (each.scopes & bit) != 0;
      });
    };
    const bool isKey = take(server.keyRecordsSince(keys), keys);
    return take(server.pointerRecordsSince(pointers), pointers) || isKey;
  }
};

PhIdleNode::PhIdleNode() : _impl(std::make_unique<Impl>()) {
  setName("Idle");
  setExecutionPolicy(PhGraphExecutionPolicy::EveryFrame);
  addExecInput("reset");
  addOutput("isIdle", "bool");
  addOutput("seconds", "number");
  addExecOutput("idle");
  addExecOutput("active");
}

PhIdleNode::~PhIdleNode() = default;

double PhIdleNode::idleSeconds() const { return _impl->idleSeconds; }
void PhIdleNode::setIdleSeconds(double seconds) {
  seconds = std::isfinite(seconds) ? std::max(seconds, 0.0) : 0.0;
  if (_impl->idleSeconds == seconds)
    return;
  _impl->idleSeconds = seconds;
  notifyPropertyChanged("idleSeconds");
}

PhInputScope PhIdleNode::scope() const { return _impl->scope; }
void PhIdleNode::setScope(PhInputScope scope) {
  if (_impl->scope == scope)
    return;
  _impl->scope = scope;
  _impl->primed = false;
  notifyPropertyChanged("scope");
}

void PhIdleNode::onStart() {
  PhGraphNode::onStart();
  _impl->primed = false;
  _impl->quiet = 0.0;
  _impl->isIdle = false;
}

// ⚠️ A step that took far longer is the machine's doing, asleep or busy, and
// nobody had the time to touch anything in it.
void PhIdleNode::onUpdate(double deltaTime) {
  PhGraphNode::onUpdate(deltaTime);
  _impl->quiet += std::clamp(deltaTime, 0.0, 1.0);
}

void PhIdleNode::process() {
  auto &impl = *_impl;
  const uint64_t reset = findInput("reset")->revision();
  bool isActive = false;
  if (const auto *server = inputServer()) {
    if (!impl.primed) {
      impl.primed = true;
      impl.keys = server->keyCursor();
      impl.pointers = server->pointerCursor();
      impl.seenReset = reset;
    }
    isActive = impl.heard(*server);
  }
  if (reset != std::exchange(impl.seenReset, reset))
    isActive = true;

  const bool wasIdle = impl.isIdle;
  if (isActive)
    impl.quiet = 0.0;
  impl.isIdle = !isActive && impl.quiet >= impl.idleSeconds;

  findOutput("isIdle")->setValue(PhVariant(impl.isIdle));
  findOutput("seconds")->setValue(impl.quiet);
  if (impl.isIdle != wasIdle)
    trigger(impl.isIdle ? "idle" : "active");
}

// ── Gamepad ──────────────────────────────────────────────────────────────────

struct PhGamepadNode::Impl {
  PhGamepadSensor::FramePtr frame;
};

PhGamepadNode::PhGamepadNode()
    : PhSensorNode(PhGamepadSensor::kKind), _impl(std::make_unique<Impl>()) {
  setName("Gamepad");
  addOutput("leftStick", "vec2");
  addOutput("rightStick", "vec2");
  addOutput("leftTrigger", "number");
  addOutput("rightTrigger", "number");
  addOutput("dpad", "vec2");
  addOutput("connected", "bool");
  addExecOutput("received");
}

PhGamepadNode::~PhGamepadNode() = default;

void PhGamepadNode::process() {
  auto sensor = current<PhGamepadSensor>();
  const bool received = takeNew(sensor);
  if (received)
    _impl->frame = sensor->latest();

  PhGamepadFrame rest;
  const PhGamepadFrame &frame = _impl->frame ? *_impl->frame : rest;
  using A = PhGamepadAxis;
  using B = PhGamepadButton;
  auto outs = outputs();
  outs[0]->setValue(vec2(frame.axis(A::LeftX), frame.axis(A::LeftY)));
  outs[1]->setValue(vec2(frame.axis(A::RightX), frame.axis(A::RightY)));
  outs[2]->setValue(static_cast<double>(frame.axis(A::LeftTrigger)));
  outs[3]->setValue(static_cast<double>(frame.axis(A::RightTrigger)));
  // The d-pad as a direction, +y up like the sticks.
  outs[4]->setValue(
      vec2(float(frame.isDown(B::DpadRight)) - float(frame.isDown(B::DpadLeft)),
           float(frame.isDown(B::DpadUp)) - float(frame.isDown(B::DpadDown))));
  outs[5]->setValue(PhVariant(frame.connected));
  if (received)
    trigger("received");
}

// ── Gamepad Button ───────────────────────────────────────────────────────────

struct PhGamepadButtonNode::Impl {
  PhGamepadButton button = PhGamepadButton::South;
  bool down = false;
  float value = 0.0f;
};

PhGamepadButtonNode::PhGamepadButtonNode()
    : PhSensorNode(PhGamepadSensor::kKind), _impl(std::make_unique<Impl>()) {
  setName("Gamepad Button");
  addOutput("down", "bool");
  addOutput("value", "number");
  addExecOutput("pressed");
  addExecOutput("released");
}

PhGamepadButtonNode::~PhGamepadButtonNode() = default;

PhGamepadButton PhGamepadButtonNode::button() const { return _impl->button; }
void PhGamepadButtonNode::setButton(PhGamepadButton button) {
  if (_impl->button == button)
    return;
  _impl->button = button;
  notifyPropertyChanged("button");
}

void PhGamepadButtonNode::process() {
  auto &impl = *_impl;
  bool pressed = false, released = false;
  auto sensor = current<PhGamepadSensor>();
  if (takeNew(sensor)) {
    // Every reading since the last step: a press and its release between two
    // steps both fire.
    for (const auto &frame : sensor->since(lastTaken())) {
      const bool down = frame->isDown(impl.button);
      if (down && !impl.down)
        pressed = true;
      if (!down && impl.down)
        released = true;
      impl.down = down;
      impl.value = impl.button == PhGamepadButton::LeftTrigger
                       ? frame->axis(PhGamepadAxis::LeftTrigger)
                   : impl.button == PhGamepadButton::RightTrigger
                       ? frame->axis(PhGamepadAxis::RightTrigger)
                       : (down ? 1.0f : 0.0f);
    }
  }

  auto outs = outputs();
  outs[0]->setValue(PhVariant(impl.down));
  outs[1]->setValue(static_cast<double>(impl.value));
  if (pressed)
    trigger("pressed");
  if (released)
    trigger("released");
}

PH_REGISTRATION {
  PhType<PhKeyboardNode>("KeyboardNode")
      .module("Graph")
      .constructor<>()
      .base<PhGraphNode>()
      .typeMeta(PhMeta::Category, "Input")
      .typeMeta(PhMeta::LiveOnly)
      .method("deviceOptions", &PhKeyboardNode::deviceOptions)
      .property("key", &PhKeyboardNode::key, &PhKeyboardNode::setKey)
      .meta(PhMeta::Description,
            "The key it listens to, by where it is on the keyboard. None is "
            "any key.")
      .property("scope", &PhKeyboardNode::scope, &PhKeyboardNode::setScope)
      .meta(PhMeta::Description,
            "View: keys typed at a view that has taken the input, or at an "
            "output window. Application: keys typed at the application while "
            "it is in front, outside text fields. System: keys typed anywhere "
            "on the machine -- needs global input (Settings > Devices > Input)"
            ", and is Application without it.")
      .property("device", &PhKeyboardNode::device, &PhKeyboardNode::setDevice)
      .meta(PhMeta::OptionsMethod, "deviceOptions")
      .meta(PhMeta::Description,
            "System scope only: the keyboard, by name. Empty is any.");

  PhType<PhMouseNode>("MouseNode")
      .module("Graph")
      .constructor<>()
      .base<PhGraphNode>()
      .typeMeta(PhMeta::Category, "Input")
      .typeMeta(PhMeta::LiveOnly)
      .method("deviceOptions", &PhMouseNode::deviceOptions)
      .property("button", &PhMouseNode::button, &PhMouseNode::setButton)
      .property("scope", &PhMouseNode::scope, &PhMouseNode::setScope)
      .meta(PhMeta::Description,
            "View: a view that has taken the input, or an output window. "
            "Application: the application while it is in front. System: "
            "anywhere on the machine -- needs global input (Settings > "
            "Input).")
      .property("device", &PhMouseNode::device, &PhMouseNode::setDevice)
      .meta(PhMeta::OptionsMethod, "deviceOptions")
      .meta(PhMeta::Description,
            "System scope only: the pointing device, by name. Empty is any.");

  PhType<PhIdleNode>("IdleNode")
      .module("Graph")
      .constructor<>()
      .base<PhGraphNode>()
      .typeMeta(PhMeta::Category, "Input")
      .typeMeta(PhMeta::LiveOnly)
      .typeMeta(PhMeta::Description,
                "Fires `idle` once nobody has touched the keys, the mouse or "
                "the screen for a while, and `active` as somebody does again. "
                "Anything else that shows that somebody is there -- a sensor, "
                "a gamepad -- goes into `reset`.")
      .property("idleSeconds", &PhIdleNode::idleSeconds,
                &PhIdleNode::setIdleSeconds)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Unit, "s")
      .meta(PhMeta::Description, "How long that is.")
      .property("scope", &PhIdleNode::scope, &PhIdleNode::setScope)
      .meta(PhMeta::Description,
            "What counts. View: at a view that has taken the input, or at an "
            "output window. Application: at the application while it is in "
            "front. System: anywhere on the machine -- needs global input "
            "(Settings > Devices > Input), and is Application without it.");

  PhType<PhGamepadNode>("GamepadNode")
      .module("Graph")
      .constructor<>()
      .base<PhSensorNode>()
      .typeMeta(PhMeta::Category, "Input")
      .typeMeta(PhMeta::LiveOnly);

  PhType<PhGamepadButtonNode>("GamepadButtonNode")
      .module("Graph")
      .constructor<>()
      .base<PhSensorNode>()
      .typeMeta(PhMeta::Category, "Input")
      .typeMeta(PhMeta::LiveOnly)
      .property("button", &PhGamepadButtonNode::button,
                &PhGamepadButtonNode::setButton)
      .meta(PhMeta::Description,
            "Which button, by place: South is Cross on a PlayStation pad and "
            "A on an Xbox one. The triggers count as pressed past half way.");
}
