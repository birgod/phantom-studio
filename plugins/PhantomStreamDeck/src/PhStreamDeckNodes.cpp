#include "PhStreamDeckNodes.hpp"

#include <core/PhHostClock.hpp>
#include <core/PhImage.hpp>
#include <graph/PhGraphPort.hpp>
#include <graph/PhNumericValue.hpp>
#include <reflection/PhReflection.hpp>

#include <algorithm>
#include <cmath>
#include <string>

namespace {

using Kind = PhStreamDeckEvent::Kind;

// Presses waiting their turn at an "any key" node.
constexpr size_t kMostWaiting = 256;
constexpr int kMostKeys = 64;
constexpr int kMostDials = 16;

// A colour, numbers that could be one, or "#ff8000".
std::optional<PhColor> colorOf(const PhVariant &value) {
  if (!value.isValid())
    return std::nullopt;
  if (value.isString()) {
    const std::string text = value.toString();
    return text.starts_with('#') ? std::optional(PhColor(text.c_str()))
                                 : std::nullopt;
  }
  const auto numbers = PhNumericValue::from(value);
  if (!numbers || numbers->count() < 3 || !numbers->isFinite())
    return std::nullopt;
  const auto part = [&](size_t i) {
    return static_cast<float>(std::clamp(numbers->numbers[i], 0.0, 1.0));
  };
  return PhColor(part(0), part(1), part(2));
}

} // namespace

// ── What they share ────────────────────────────────────────────────────────

PhStreamDeckNode::PhStreamDeckNode() : PhSensorNode(PhStreamDeckSensor::kKind) {
  setExecutionPolicy(PhGraphExecutionPolicy::EveryFrame);
}

void PhStreamDeckNode::onStart() {
  PhSensorNode::onStart();
  _startNs = PhHostClock::now();
}

void PhStreamDeckNode::onStop() {
  if (const auto deck = _shownOn.lock())
    deck->withdraw(this);
  _shownOn.reset();
  _shown = {};
  PhSensorNode::onStop();
}

std::shared_ptr<PhStreamDeckResource> PhStreamDeckNode::deck() const {
  return std::dynamic_pointer_cast<PhStreamDeckResource>(device().shared());
}

std::vector<PhStreamDeckEvent> PhStreamDeckNode::take() {
  std::vector<PhStreamDeckEvent> events;
  const auto sensor = current<PhStreamDeckSensor>();
  if (takeNew(sensor))
    for (const auto &frame : sensor->since(lastTaken()))
      if (frame->stamp.hostTimeNs >= _startNs)
        events.push_back(frame->event);
  return events;
}

void PhStreamDeckNode::addDisplayInputs() {
  addInput("text", "string");
  addInput("color", "any");
  addInput("image", "image");
}

void PhStreamDeckNode::showInputs(PhStreamDeckPlace place, int number) {
  PhStreamDeckShown shown;
  if (const PhVariant &text = findInput("text")->value(); text.isValid())
    shown.text = text.toString();
  shown.color = colorOf(findInput("color")->value());
  shown.image = findInput("image")->value().getAs<PhImage>();

  const auto on = deck();
  const auto before = _shownOn.lock();
  const bool moved =
      on != before || place != _shownPlace || number != _shownNumber;
  if (!moved && shown == _shown)
    return;
  if (moved && before)
    before->withdraw(this);
  if (on)
    on->show(this, place, number, shown);
  _shownOn = on;
  _shownPlace = place;
  _shownNumber = number;
  _shown = std::move(shown);
}

// ── A key ──────────────────────────────────────────────────────────────────

PhStreamDeckKeyNode::PhStreamDeckKeyNode() {
  setName("Stream Deck Key");
  addDisplayInputs();
  addOutput("held", "bool");
  addOutput("number", "number");
  addExecOutput("pressed");
  addExecOutput("released");
}

void PhStreamDeckKeyNode::setKey(int key) {
  key = std::clamp(key, 0, kMostKeys);
  if (_key == key)
    return;
  _key = key;
  _waiting.clear();
  _held = false;
  notifyPropertyChanged("key");
}

void PhStreamDeckKeyNode::setLearn(bool learn) {
  if (_learn == learn)
    return;
  _learn = learn;
  notifyPropertyChanged("learn");
}

void PhStreamDeckKeyNode::onStart() {
  PhStreamDeckNode::onStart();
  _waiting.clear();
  _number = 0;
  _held = false;
}

void PhStreamDeckKeyNode::process() {
  for (const PhStreamDeckEvent &event : take()) {
    if (event.kind != Kind::Key)
      continue;
    if (_learn && event.value) {
      setKey(event.number);
      setLearn(false);
    }
    if (_key == 0 || event.number == _key)
      _waiting.push_back(event);
  }
  while (_waiting.size() > kMostWaiting)
    _waiting.pop_front();

  bool pressed = false;
  bool released = false;
  while (!_waiting.empty()) {
    const PhStreamDeckEvent event = _waiting.front();
    _waiting.pop_front();
    _number = event.number;
    _held = event.value != 0;
    (_held ? pressed : released) = true;
    if (_key == 0)
      break; // the next has its own step
  }
  // Key 0 is no place: nothing is shown.
  showInputs(PhStreamDeckPlace::Key, _key);
  findOutput("held")->setValue(_held);
  findOutput("number")->setValue(_number > 0 ? PhVariant(_number)
                                             : PhVariant());
  if (pressed)
    trigger("pressed");
  if (released)
    trigger("released");
}

// ── A dial ─────────────────────────────────────────────────────────────────

PhStreamDeckDialNode::PhStreamDeckDialNode() {
  setName("Stream Deck Dial");
  addInput("set", "number");
  addOutput("value", "number");
  addOutput("steps", "number");
  addOutput("held", "bool");
  addExecOutput("turned");
  addExecOutput("pressed");
  addExecOutput("released");
}

void PhStreamDeckDialNode::setDial(int dial) {
  dial = std::clamp(dial, 1, kMostDials);
  if (_dial == dial)
    return;
  _dial = dial;
  _held = false;
  notifyPropertyChanged("dial");
}

#define PH_DIAL_NUMBER(Set, field, name)                                       \
  void PhStreamDeckDialNode::Set(double value) {                               \
    if (field == value)                                                        \
      return;                                                                  \
    field = value;                                                             \
    notifyPropertyChanged(name);                                               \
  }
PH_DIAL_NUMBER(setMinimum, _minimum, "minimum")
PH_DIAL_NUMBER(setMaximum, _maximum, "maximum")
PH_DIAL_NUMBER(setStep, _step, "step")
PH_DIAL_NUMBER(setInitial, _initial, "initial")
#undef PH_DIAL_NUMBER

void PhStreamDeckDialNode::onStart() {
  PhStreamDeckNode::onStart();
  _value = _initial;
  _held = false;
  _set.reset();
}

void PhStreamDeckDialNode::process() {
  if (const PhVariant &set = findInput("set")->value();
      set.isValid() && set.isNumeric() && std::isfinite(set.toReal()) &&
      _set != set.toReal()) {
    _set = set.toReal();
    _value = *_set;
  }
  int steps = 0;
  bool turned = false;
  bool pressed = false;
  bool released = false;
  // A range may be given either way round.
  const auto [least, most] = std::minmax(_minimum, _maximum);
  for (const PhStreamDeckEvent &event : take()) {
    if (event.number != _dial)
      continue;
    if (event.kind == Kind::DialTurn) {
      steps += event.value;
      turned = true;
      _value = std::clamp(_value + event.value * _step, least, most);
    } else if (event.kind == Kind::DialPress) {
      _held = event.value != 0;
      (_held ? pressed : released) = true;
    }
  }
  findOutput("value")->setValue(_value);
  findOutput("steps")->setValue(steps);
  findOutput("held")->setValue(_held);
  if (turned)
    trigger("turned");
  if (pressed)
    trigger("pressed");
  if (released)
    trigger("released");
}

// ── The strip ──────────────────────────────────────────────────────────────

PhStreamDeckStripNode::PhStreamDeckStripNode() {
  setName("Stream Deck Strip");
  addDisplayInputs();
  addOutput("x", "number");
  addOutput("y", "number");
  addOutput("swipe", "number");
  addExecOutput("tapped");
  addExecOutput("longPressed");
  addExecOutput("swiped");
}

void PhStreamDeckStripNode::setPart(int part) {
  part = std::clamp(part, 0, kMostDials);
  if (_part == part)
    return;
  _part = part;
  notifyPropertyChanged("part");
}

void PhStreamDeckStripNode::process() {
  const auto on = deck();
  const int parts = on ? on->stripParts() : 0;
  bool tapped = false;
  bool longPressed = false;
  bool swiped = false;
  for (const PhStreamDeckEvent &event : take()) {
    if (event.kind != Kind::Tap && event.kind != Kind::Hold &&
        event.kind != Kind::Swipe)
      continue;
    float x = event.at.x();
    float across = event.to.x() - event.at.x();
    if (_part > 0) {
      if (parts == 0)
        continue;
      x = x * static_cast<float>(parts) - static_cast<float>(_part - 1);
      across *= static_cast<float>(parts);
      // The right end of all of it is still in the last.
      if (x < 0.0f || x > 1.0f || (x == 1.0f && _part < parts))
        continue;
    }
    findOutput("x")->setValue(x);
    findOutput("y")->setValue(event.at.y());
    if (event.kind == Kind::Swipe)
      findOutput("swipe")->setValue(across);
    (event.kind == Kind::Tap    ? tapped
     : event.kind == Kind::Hold ? longPressed
                                : swiped) = true;
  }
  showInputs(PhStreamDeckPlace::Strip, _part);
  if (tapped)
    trigger("tapped");
  if (longPressed)
    trigger("longPressed");
  if (swiped)
    trigger("swiped");
}

PH_REGISTRATION {
  PhType<PhStreamDeckNode>("StreamDeckNode")
      .module("StreamDeck")
      .base<PhSensorNode>();

  using K = PhStreamDeckKeyNode;
  PhType<K>("StreamDeckKeyNode")
      .module("StreamDeck")
      .constructor<>()
      .base<PhStreamDeckNode>()
      .typeMeta(PhMeta::Category, "Device")
      .typeMeta(PhMeta::Label, "Stream Deck Key")
      .typeMeta(PhMeta::Description,
                "A key of a Stream Deck: when it is pressed and released, and "
                "the text, colour or picture on it while the graph plays.")
      .property("learn", &K::learn, &K::setLearn)
      .meta(PhMeta::Transient)
      .meta(PhMeta::Description,
            "Turn on, then press the key: the node takes it on. Works while "
            "the graph runs.")
      .property("key", &K::key, &K::setKey)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, kMostKeys)
      .meta(PhMeta::Description,
            "Which key: 1 is the first at the top left. 0 is any, one a "
            "step.");

  using D = PhStreamDeckDialNode;
  PhType<D>("StreamDeckDialNode")
      .module("StreamDeck")
      .constructor<>()
      .base<PhStreamDeckNode>()
      .typeMeta(PhMeta::Category, "Device")
      .typeMeta(PhMeta::Label, "Stream Deck Dial")
      .typeMeta(PhMeta::Description,
                "A dial of a Stream Deck +: a value it turns up and down, and "
                "when it is pressed.")
      .property("dial", &D::dial, &D::setDial)
      .meta(PhMeta::Min, 1)
      .meta(PhMeta::Max, kMostDials)
      .meta(PhMeta::Description, "Which dial: 1 is the one on the left.")
      .property("minimum", &D::minimum, &D::setMinimum)
      .property("maximum", &D::maximum, &D::setMaximum)
      .property("step", &D::step, &D::setStep)
      .meta(PhMeta::Description, "How much a click of the dial is.")
      .property("initial", &D::initial, &D::setInitial)
      .meta(PhMeta::Description, "The value as the graph starts.");

  using S = PhStreamDeckStripNode;
  PhType<S>("StreamDeckStripNode")
      .module("StreamDeck")
      .constructor<>()
      .base<PhStreamDeckNode>()
      .typeMeta(PhMeta::Category, "Device")
      .typeMeta(PhMeta::Label, "Stream Deck Strip")
      .typeMeta(PhMeta::Description,
                "The strip of a Stream Deck + or Neo: a text, a colour or a "
                "picture on it, and where it is touched.")
      .property("part", &S::part, &S::setPart)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, kMostDials)
      .meta(PhMeta::Description,
            "The part above that dial, 1 being the one on the left; 0 is all "
            "of it.");
}
