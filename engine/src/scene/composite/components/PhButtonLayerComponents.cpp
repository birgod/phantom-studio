#include "scene/composite/components/PhButtonLayerComponents.hpp"

#include "audio/dsp/PhAudioNotes.hpp"
#include "input/PhTextInput.hpp"
#include "reflection/PhReflection.hpp"
#include "render/PhPanelPainter.hpp"
#include "scene/PhControlBoard.hpp"
#include "scene/PhPointerRouting.hpp"
#include "scene/PhSceneMeta.hpp"
#include "scene/composite/components/PhTextEntry.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <utility>

namespace {

using Phase = PhScenePointer::Phase;

float cornerOf(const PhVector2f &size) {
  return std::min(8.0f, std::min(size.x(), size.y()) * 0.18f);
}

bool isOn(const PhLayerPointer &pointer) {
  return pointer.at.x() >= 0.0f && pointer.at.y() >= 0.0f &&
         pointer.at.x() <= pointer.size.x() &&
         pointer.at.y() <= pointer.size.y();
}

} // namespace

// ── To press ────────────────────────────────────────────────────────────────

void PhButtonLayerComponent::setHeld(int held) {
  _held = std::max(0, held);
  if (_value == (_held > 0))
    return;
  _value = _held > 0;
  tell("value", PhVariant(_value));
}

void PhButtonLayerComponent::pointed(const PhLayerPointer &pointer) {
  if (pointer.phase == Phase::Press)
    setHeld(_held + 1);
  else if (pointer.phase == Phase::Release || pointer.phase == Phase::Cancel)
    setHeld(_held - 1);
}

void PhButtonLayerComponent::onStop() {
  setHeld(0);
  PhControlLayerComponent::onStop();
}

void PhButtonLayerComponent::paint(PhPanelPainter &painter,
                                   const PhVector2f &size) const {
  const float round = cornerOf(size);
  const PhRectf all{0.0f, 0.0f, size.x(), size.y()};
  painter.rect(all, _value ? color() : background(), round);
  painter.frame(all, 2.0f, mix(background(), color(), 0.8f), round);
  painter.text(label(), {6.0f, 0.0f, size.x() - 12.0f, size.y()}, letters(size),
               _value ? background().withAlpha(1.0f) : textColor());
}

// ── A switch ────────────────────────────────────────────────────────────────

void PhToggleLayerComponent::setValue(bool value) {
  if (_value == value)
    return;
  _value = value;
  tell("value", PhVariant(_value));
}

void PhToggleLayerComponent::pointed(const PhLayerPointer &pointer) {
  if (pointer.phase == Phase::Press)
    setValue(!_value);
}

void PhToggleLayerComponent::paint(PhPanelPainter &painter,
                                   const PhVector2f &size) const {
  const float round = cornerOf(size);
  painter.rect({0.0f, 0.0f, size.x(), size.y()}, background(), round);
  const float height = letters(size);
  const float high = std::min(size.y() - 12.0f, height * 1.6f);
  if (high < 4.0f)
    return;
  // By itself in the middle, or to the left of its words.
  const float wide = std::min(high * 1.8f, size.x() - 12.0f);
  const float x = label().empty() ? (size.x() - wide) * 0.5f : 10.0f;
  const float y = (size.y() - high) * 0.5f;
  painter.rect({x, y, wide, high},
               _value ? color() : mix(background(), textColor(), 0.2f),
               high * 0.5f);
  const float knob = high * 0.5f - 2.5f;
  painter.disc(
      {_value ? x + wide - high * 0.5f : x + high * 0.5f, size.y() * 0.5f},
      knob, textColor());
  painter.text(label(),
               {x + wide + 10.0f, 0.0f, size.x() - x - wide - 18.0f, size.y()},
               height, textColor(), PhTextAlign::Left);
}

// ── One of a few ────────────────────────────────────────────────────────────

int PhSelectorLayerComponent::value() const {
  return _items.empty()
             ? 0
             : std::clamp(_value, 0, static_cast<int>(_items.size()) - 1);
}

std::string PhSelectorLayerComponent::selected() const {
  return _items.empty() ? std::string() : _items[static_cast<size_t>(value())];
}

void PhSelectorLayerComponent::setValue(int given) {
  if (_value == given)
    return;
  const int before = value();
  _value = given;
  if (value() != before)
    tell("value", PhVariant(value()));
}

void PhSelectorLayerComponent::setItems(const std::vector<std::string> &items) {
  if (_items == items)
    return;
  const int before = value();
  _items = items;
  touch();
  if (value() != before)
    tell("value", PhVariant(value()));
  notifyPropertyChanged("items");
}

void PhSelectorLayerComponent::pointed(const PhLayerPointer &pointer) {
  if (pointer.phase != Phase::Press || _items.empty() || !isOn(pointer))
    return;
  const bool lying = pointer.size.x() >= pointer.size.y();
  const float at = lying ? pointer.at.x() / pointer.size.x()
                         : pointer.at.y() / pointer.size.y();
  setValue(std::clamp(static_cast<int>(at * static_cast<float>(_items.size())),
                      0, static_cast<int>(_items.size()) - 1));
}

void PhSelectorLayerComponent::paint(PhPanelPainter &painter,
                                     const PhVector2f &size) const {
  const float round = cornerOf(size);
  painter.rect({0.0f, 0.0f, size.x(), size.y()}, background(), round);
  if (_items.empty())
    return;
  const auto many = static_cast<float>(_items.size());
  const bool lying = size.x() >= size.y();
  const PhVector2f each{lying ? size.x() / many : size.x(),
                        lying ? size.y() : size.y() / many};
  const float height = letters(each);
  for (size_t i = 0; i < _items.size(); ++i) {
    const float at = static_cast<float>(i);
    const PhRectf box{(lying ? at * each.x() : 0.0f) + 2.0f,
                      (lying ? 0.0f : at * each.y()) + 2.0f, each.x() - 4.0f,
                      each.y() - 4.0f};
    const bool on = static_cast<int>(i) == value();
    if (on)
      painter.rect(box, color(), std::max(0.0f, round - 2.0f));
    painter.text(_items[i],
                 {box.x() + 4.0f, box.y(), box.width() - 8.0f, box.height()},
                 height, on ? background().withAlpha(1.0f) : textColor());
  }
}

// ── A text ──────────────────────────────────────────────────────────────────

struct PhTextFieldLayerComponent::Impl {
  PhTextEntry entry;
};

PhTextFieldLayerComponent::PhTextFieldLayerComponent()
    : _impl(std::make_unique<Impl>()) {}
PhTextFieldLayerComponent::~PhTextFieldLayerComponent() = default;

bool PhTextFieldLayerComponent::isTyping() const {
  return _impl->entry.isOpen();
}

void PhTextFieldLayerComponent::setValue(const std::string &value) {
  if (_value == value)
    return;
  _value = value;
  tell("value", PhVariant(_value));
}

void PhTextFieldLayerComponent::finish(bool keep) {
  if (!_impl->entry.isOpen())
    return;
  _impl->entry.end();
  if (keep)
    setValue(_impl->entry.text());
  touch();
}

void PhTextFieldLayerComponent::beginTyping(
    std::shared_ptr<PhTextSession> session) {
  finish(true);
  _impl->entry.begin(std::move(session), _value);
  touch();
}

void PhTextFieldLayerComponent::endTyping(
    const std::shared_ptr<PhTextSession> &session) {
  // Not one that is over already, when another has begun.
  if (_impl->entry.isOf(session))
    finish(true);
}

void PhTextFieldLayerComponent::onTextInput(const PhTextInput &input) {
  switch (_impl->entry.type(input)) {
  case PhTextEntry::Did::Nothing:
    break;
  case PhTextEntry::Did::Changed:
    touch();
    break;
  case PhTextEntry::Did::Accepted:
    finish(true);
    break;
  case PhTextEntry::Did::Cancelled:
    finish(false);
    break;
  }
}

void PhTextFieldLayerComponent::pointed(const PhLayerPointer &pointer) {
  bool moved = false;
  if (pointer.phase == Phase::Press)
    moved =
        _impl->entry.press(pointer.pointer, pointer.at.x(), isSecondPress());
  else if (pointer.phase == Phase::Move)
    moved = _impl->entry.drag(pointer.pointer, pointer.at.x());
  else if (pointer.phase != Phase::Scroll)
    _impl->entry.letGo(pointer.pointer);
  if (moved)
    touch();
}

void PhTextFieldLayerComponent::onStop() {
  // Not kept: a scene that stops goes back to what it was.
  _impl->entry.end();
  PhControlLayerComponent::onStop();
}

void PhTextFieldLayerComponent::paint(PhPanelPainter &painter,
                                      const PhVector2f &size) const {
  const bool typing = isTyping();
  const float round = cornerOf(size);
  const PhRectf all{0.0f, 0.0f, size.x(), size.y()};
  painter.rect(all, background(), round);
  painter.frame(all, typing ? 2.0f : 1.0f,
                typing ? color() : mix(background(), textColor(), 0.3f), round);
  PhTextEntry::Look look;
  look.room = {10.0f, 0.0f, size.x() - 20.0f, size.y()};
  look.height = textSize() > 0.0f ? textSize()
                                  : std::clamp(size.y() * 0.42f, 9.0f, 48.0f);
  look.text = textColor();
  look.selected = mix(background(), color(), 0.55f);
  look.caret = color();
  if (typing) {
    _impl->entry.paint(painter, size, look);
    return;
  }
  _impl->entry.place(painter, _value, look);
  if (_value.empty())
    painter.text(label(), look.room, look.height,
                 mix(background(), textColor(), 0.45f), PhTextAlign::Left);
  else
    painter.text(_value, look.room, look.height, textColor(),
                 PhTextAlign::Left);
}

// ── The keys of a piano ─────────────────────────────────────────────────────

namespace {

constexpr std::array<int, 7> kWhite = {0, 2, 4, 5, 7, 9, 11};
constexpr float kBlackHigh = 0.62f;
constexpr float kBlackWide = 0.6f;

bool isBlack(int note) {
  return std::ranges::find(kWhite, ((note % 12) + 12) % 12) == kWhite.end();
}

struct Key {
  int note = 0;
  PhRectf rect;
  bool black = false;
};

// The black ones last: they are on top. It goes from a C, or from whatever
// white key there is at or under `lowest`.
std::vector<Key> keysOf(int lowest, int octaves, const PhVector2f &size) {
  while (lowest > 0 && isBlack(lowest))
    --lowest;
  const int highest = std::min(127, lowest + octaves * 12);
  std::vector<int> white;
  for (int note = lowest; note <= highest; ++note)
    if (!isBlack(note))
      white.push_back(note);
  std::vector<Key> keys;
  if (white.empty())
    return keys;
  const float wide = size.x() / static_cast<float>(white.size());
  for (size_t i = 0; i < white.size(); ++i)
    keys.push_back({white[i],
                    {static_cast<float>(i) * wide, 0.0f, wide, size.y()},
                    false});
  for (size_t i = 0; i + 1 < white.size(); ++i)
    if (white[i + 1] - white[i] == 2)
      keys.push_back(
          {white[i] + 1,
           {(static_cast<float>(i) + 1.0f - kBlackWide * 0.5f) * wide, 0.0f,
            wide * kBlackWide, size.y() * kBlackHigh},
           true});
  return keys;
}

} // namespace

struct PhKeyboardLayerComponent::Impl {
  struct Held {
    int number = 0;
    uint32_t note = 0;
    int channel = 1;
  };
  std::shared_ptr<PhAudioEventLog> log = std::make_shared<PhAudioEventLog>();
  std::map<int, Held> held; // by pointer
  int lowest = 48;
  int octaves = 2;
  int channel = 1;
  int value = 60;

  void letGo(int pointer) {
    const auto found = held.find(pointer);
    if (found == held.end())
      return;
    PhAudioEvent event;
    event.type = PhAudioEventType::NoteOff;
    event.note = found->second.note;
    event.number = static_cast<int16_t>(found->second.number);
    event.channel = static_cast<int16_t>(found->second.channel);
    log->add(event, 0);
    held.erase(found);
  }
};

PhKeyboardLayerComponent::PhKeyboardLayerComponent()
    : _impl(std::make_unique<Impl>()) {
  state()->setNotes(_impl->log);
}
PhKeyboardLayerComponent::~PhKeyboardLayerComponent() = default;

int PhKeyboardLayerComponent::lowest() const { return _impl->lowest; }
int PhKeyboardLayerComponent::octaves() const { return _impl->octaves; }
int PhKeyboardLayerComponent::channel() const { return _impl->channel; }
int PhKeyboardLayerComponent::value() const { return _impl->value; }

#define PH_KEYS(Set, field, least, most)                                       \
  void PhKeyboardLayerComponent::Set(int given) {                              \
    given = std::clamp(given, least, most);                                    \
    if (_impl->field == given)                                                 \
      return;                                                                  \
    _impl->field = given;                                                      \
    touch();                                                                   \
    notifyPropertyChanged(#field);                                             \
  }

PH_KEYS(setLowest, lowest, 0, 115)
PH_KEYS(setOctaves, octaves, 1, 10)
PH_KEYS(setChannel, channel, 1, 16)

#undef PH_KEYS

void PhKeyboardLayerComponent::pointed(const PhLayerPointer &pointer) {
  if (pointer.phase == Phase::Scroll)
    return;
  if (pointer.phase == Phase::Release || pointer.phase == Phase::Cancel) {
    _impl->letGo(pointer.pointer);
    touch();
    return;
  }
  const auto held = _impl->held.find(pointer.pointer);
  if (pointer.phase == Phase::Move && held == _impl->held.end())
    return;
  // Along the keys, whatever is above or below them.
  const float y = std::clamp(pointer.at.y(), 0.0f, pointer.size.y() - 0.01f);
  const float x = std::clamp(pointer.at.x(), 0.0f, pointer.size.x() - 0.01f);
  const auto keys = keysOf(_impl->lowest, _impl->octaves, pointer.size);
  const auto under =
      std::find_if(keys.rbegin(), keys.rend(), [&](const Key &key) {
        return x >= key.rect.x() && x < key.rect.x() + key.rect.width() &&
               y < key.rect.height();
      });
  if (under == keys.rend() ||
      (held != _impl->held.end() && held->second.number == under->note))
    return;
  // One finger along the keys plays each in turn.
  _impl->letGo(pointer.pointer);
  PhAudioEvent event;
  event.note = phNextNote();
  event.number = static_cast<int16_t>(under->note);
  event.channel = static_cast<int16_t>(_impl->channel);
  event.value = 0.3f + 0.7f * std::clamp(y / under->rect.height(), 0.0f, 1.0f);
  _impl->log->add(event, 0);
  _impl->held[pointer.pointer] = {under->note, event.note, _impl->channel};
  _impl->value = under->note;
  tell("value", PhVariant(_impl->value));
}

void PhKeyboardLayerComponent::onStop() {
  while (!_impl->held.empty())
    _impl->letGo(_impl->held.begin()->first);
  PhControlLayerComponent::onStop();
}

void PhKeyboardLayerComponent::paint(PhPanelPainter &painter,
                                     const PhVector2f &size) const {
  painter.rect({0.0f, 0.0f, size.x(), size.y()}, background());
  const auto isHeld = [&](int note) {
    return std::ranges::any_of(_impl->held, [&](const auto &entry) {
      return entry.second.number == note;
    });
  };
  for (const Key &key : keysOf(_impl->lowest, _impl->octaves, size)) {
    const PhColor plain = key.black ? PhColor{0.10f, 0.11f, 0.13f, 1.0f}
                                    : PhColor{0.93f, 0.94f, 0.95f, 1.0f};
    painter.rect({key.rect.x() + 0.5f, key.rect.y(),
                  std::max(1.0f, key.rect.width() - 1.0f),
                  key.rect.height() - 1.0f},
                 isHeld(key.note) ? color() : plain,
                 std::min(3.0f, key.rect.width() * 0.15f));
    if (key.note % 12 == 0) {
      const float height = std::clamp(key.rect.width() * 0.5f, 6.0f, 14.0f);
      painter.text("C" + std::to_string(key.note / 12 - 1),
                   {key.rect.x() + 1.0f, size.y() - height * 1.8f,
                    key.rect.width() - 2.0f, height * 1.5f},
                   height, PhColor{0.35f, 0.37f, 0.40f, 1.0f});
    }
  }
}

PH_REGISTRATION {
  PhType<PhButtonLayerComponent>("ButtonLayerComponent")
      .module("SceneComposite")
      .constructor<>()
      .base<PhControlLayerComponent>()
      .typeMeta(PhMeta::NodePreset, "Button")
      .typeMeta(PhMeta::PresetCategory, "Control")
      .readOnlyProperty("value", &PhButtonLayerComponent::value)
      .meta(PhMeta::Transient)
      .meta(PhMeta::Description, "Whether it is held.");

  PhType<PhToggleLayerComponent>("ToggleLayerComponent")
      .module("SceneComposite")
      .constructor<>()
      .base<PhControlLayerComponent>()
      .typeMeta(PhMeta::NodePreset, "Toggle")
      .typeMeta(PhMeta::PresetCategory, "Control")
      .property("value", &PhToggleLayerComponent::value,
                &PhToggleLayerComponent::setValue);

  PhType<PhSelectorLayerComponent>("SelectorLayerComponent")
      .module("SceneComposite")
      .constructor<>()
      .base<PhControlLayerComponent>()
      .typeMeta(PhMeta::NodePreset, "Selector")
      .typeMeta(PhMeta::PresetCategory, "Control")
      .property("items", &PhSelectorLayerComponent::items,
                &PhSelectorLayerComponent::setItems)
      .property("value", &PhSelectorLayerComponent::value,
                &PhSelectorLayerComponent::setValue)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Description, "Which of them, from 0.")
      .readOnlyProperty("selected", &PhSelectorLayerComponent::selected)
      .meta(PhMeta::Transient)
      .meta(PhMeta::Description, "The words of it.");

  PhType<PhTextFieldLayerComponent>("TextFieldLayerComponent")
      .module("SceneComposite")
      .constructor<>()
      .base<PhControlLayerComponent>()
      .typeMeta(PhMeta::NodePreset, "Text Field")
      .typeMeta(PhMeta::PresetCategory, "Control")
      .property("value", &PhTextFieldLayerComponent::value,
                &PhTextFieldLayerComponent::setValue)
      .meta(PhMeta::Description,
            "Typed at an output window or in a browser (Canvas Page) that "
            "shows it: press the field, and Enter when it is done.");

  PhType<PhKeyboardLayerComponent>("KeyboardLayerComponent")
      .module("SceneComposite")
      .constructor<>()
      .base<PhControlLayerComponent>()
      .typeMeta(PhMeta::NodePreset, "Keyboard")
      .typeMeta(PhMeta::PresetCategory, "Control")
      .property("lowest", &PhKeyboardLayerComponent::lowest,
                &PhKeyboardLayerComponent::setLowest)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 115)
      .meta(PhMeta::Description, "The key at the left; 60 is middle C.")
      .property("octaves", &PhKeyboardLayerComponent::octaves,
                &PhKeyboardLayerComponent::setOctaves)
      .meta(PhMeta::Min, 1)
      .meta(PhMeta::Max, 10)
      .property("channel", &PhKeyboardLayerComponent::channel,
                &PhKeyboardLayerComponent::setChannel)
      .meta(PhMeta::Min, 1)
      .meta(PhMeta::Max, 16)
      .readOnlyProperty("value", &PhKeyboardLayerComponent::value)
      .meta(PhMeta::Transient)
      .meta(PhMeta::Description, "The key played last.");
}
