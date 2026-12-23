#include "scene/composite/components/PhFaderLayerComponents.hpp"

#include "reflection/PhReflection.hpp"
#include "render/PhPanelPainter.hpp"
#include "resource/control/PhTableResource.hpp"
#include "scene/PhPointerRouting.hpp"
#include "scene/PhSceneMeta.hpp"

#include <algorithm>
#include <cmath>
#include <format>
#include <map>
#include <stdexcept>

namespace {

constexpr int kMostSliders = 512;

float cornerOf(const PhVector2f &size) {
  return std::min(8.0f, std::min(size.x(), size.y()) * 0.18f);
}

// As the nodes of a graph take a list.
PhVariant listOf(const std::vector<double> &values) {
  auto list = std::make_shared<std::vector<PhVariant>>();
  for (const double value : values)
    list->emplace_back(value);
  return PhVariant(std::move(list));
}

PhRectf inside(const PhVector2f &size, float by) {
  return {by, by, std::max(0.0f, size.x() - 2.0f * by),
          std::max(0.0f, size.y() - 2.0f * by)};
}

} // namespace

// ── A fader ─────────────────────────────────────────────────────────────────

double PhSliderLayerComponent::partAt(const PhLayerPointer &pointer) const {
  const bool standing = pointer.size.y() > pointer.size.x();
  const float at = standing ? 1.0f - pointer.at.y() / pointer.size.y()
                            : pointer.at.x() / pointer.size.x();
  return std::clamp(at, 0.0f, 1.0f);
}

void PhSliderLayerComponent::paint(PhPanelPainter &painter,
                                   const PhVector2f &size) const {
  const float round = cornerOf(size);
  const float height = letters(size);
  const float line = height * 1.5f;
  painter.rect({0.0f, 0.0f, size.x(), size.y()}, background(), round);
  const PhColor fill = mix(background(), color(), 0.75f);
  const float at = part();
  if (size.y() > size.x()) {
    const float top = (1.0f - at) * size.y();
    painter.rect({0.0f, top, size.x(), size.y() - top}, fill,
                 std::min(round, (size.y() - top) * 0.5f));
    painter.rect(
        {0.0f, std::clamp(top - 1.5f, 0.0f, size.y() - 3.0f), size.x(), 3.0f},
        color());
    painter.text(valueText(), {4.0f, 2.0f, size.x() - 8.0f, line}, height,
                 textColor());
    painter.text(label(), {4.0f, size.y() - line - 2.0f, size.x() - 8.0f, line},
                 height, textColor());
    return;
  }
  const float to = at * size.x();
  painter.rect({0.0f, 0.0f, to, size.y()}, fill, std::min(round, to * 0.5f));
  painter.rect(
      {std::clamp(to - 1.5f, 0.0f, size.x() - 3.0f), 0.0f, 3.0f, size.y()},
      color());
  const float pad = height * 0.6f;
  const float room = std::max(1.0f, (size.x() - 3.0f * pad) * 0.5f);
  painter.text(label(), {pad, 0.0f, room, size.y()}, height, textColor(),
               PhTextAlign::Left);
  painter.text(valueText(), {size.x() - pad - room, 0.0f, room, size.y()},
               height, textColor(), PhTextAlign::Right);
}

// ── A knob ──────────────────────────────────────────────────────────────────

void PhDialLayerComponent::paint(PhPanelPainter &painter,
                                 const PhVector2f &size) const {
  constexpr float kFrom = 135.0f;
  constexpr float kAround = 270.0f;
  const float height = letters(size) * 0.7f;
  const float line = label().empty() ? 0.0f : height * 1.6f;
  const float across = std::min(size.x(), size.y() - line);
  if (across <= 4.0f)
    return;
  const float width = std::max(3.0f, across * 0.09f);
  const float radius = across * 0.5f - width * 0.5f - 1.0f;
  const PhVector2f center{size.x() * 0.5f, (size.y() - line) * 0.5f};
  painter.disc(center, radius - width, background());
  painter.arc(center, radius, kFrom, kFrom + kAround, width,
              mix(background(), textColor(), 0.12f));
  const float angle = kFrom + kAround * part();
  if (part() > 0.0f)
    painter.arc(center, radius, kFrom, angle, width, color());
  const float turned = angle * 3.14159265f / 180.0f;
  const PhVector2f way{std::cos(turned), std::sin(turned)};
  painter.line({{center.x() + way.x() * radius * 0.55f,
                 center.y() + way.y() * radius * 0.55f},
                {center.x() + way.x() * (radius - width * 1.4f),
                 center.y() + way.y() * (radius - width * 1.4f)}},
               std::max(2.0f, width * 0.45f), textColor());
  const float inner = radius * 0.95f;
  painter.text(
      valueText(),
      {center.x() - inner * 0.5f, center.y() - height, inner, height * 2.0f},
      height, textColor());
  painter.text(label(), {2.0f, size.y() - line, size.x() - 4.0f, line}, height,
               textColor());
}

// ── A number ────────────────────────────────────────────────────────────────

void PhNumberLayerComponent::paint(PhPanelPainter &painter,
                                   const PhVector2f &size) const {
  const float round = cornerOf(size);
  painter.rect({0.0f, 0.0f, size.x(), size.y()}, background(), round);
  painter.rect({0.0f, round, 3.0f, size.y() - 2.0f * round}, color());
  const float height =
      textSize() > 0.0f ? textSize() : std::clamp(size.y() * 0.5f, 9.0f, 64.0f);
  const float pad = std::max(8.0f, height * 0.4f);
  if (label().empty()) {
    painter.text(valueText(), {pad, 0.0f, size.x() - 2.0f * pad, size.y()},
                 height, textColor());
    return;
  }
  const float room = std::max(1.0f, (size.x() - 2.5f * pad) * 0.5f);
  painter.text(label(), {pad, 0.0f, room, size.y()}, height * 0.6f,
               mix(background(), textColor(), 0.7f), PhTextAlign::Left);
  painter.text(valueText(), {size.x() - pad - room, 0.0f, room, size.y()},
               height, textColor(), PhTextAlign::Right);
}

// ── A stretch ───────────────────────────────────────────────────────────────

struct PhRangeSliderLayerComponent::Impl {
  PhVector2f value{0.25f, 0.75f};
  double minimum = 0.0;
  double maximum = 1.0;
  double step = 0.0;
  PhVector2f initial{0.0f, 1.0f};

  // What each pointer holds: an end, or both.
  enum class Grip { Low, High, Both };
  struct Held {
    Grip grip = Grip::Both;
    double from = 0.0; // the value under it as it pressed
    PhVector2f value{0.0f, 0.0f};
  };
  std::map<int, Held> held;

  double span() const { return maximum - minimum; }
  float fitted(double number) const {
    if (step > 0.0)
      number = minimum + std::round((number - minimum) / step) * step;
    return static_cast<float>(std::clamp(number, std::min(minimum, maximum),
                                         std::max(minimum, maximum)));
  }
  bool isHeld(Grip grip) const {
    return std::ranges::any_of(
        held, [&](const auto &each) { return each.second.grip == grip; });
  }
};

PhRangeSliderLayerComponent::PhRangeSliderLayerComponent()
    : _impl(std::make_unique<Impl>()) {}
PhRangeSliderLayerComponent::~PhRangeSliderLayerComponent() = default;

PhVector2f PhRangeSliderLayerComponent::value() const {
  const float a = _impl->fitted(static_cast<double>(_impl->value.x()));
  const float b = _impl->fitted(static_cast<double>(_impl->value.y()));
  return {std::min(a, b), std::max(a, b)};
}

PhVariant PhRangeSliderLayerComponent::told() const {
  return PhVariant(std::make_shared<PhVector2f>(value()));
}

void PhRangeSliderLayerComponent::changed(const PhVector2f &before) {
  touch();
  const PhVector2f now = value();
  if (now == before)
    return;
  tell("value", told());
  if (now.x() != before.x())
    notifyPropertyChanged("low");
  if (now.y() != before.y())
    notifyPropertyChanged("high");
}

void PhRangeSliderLayerComponent::setValue(const PhVector2f &given) {
  if (_impl->value == given || !std::isfinite(given.x()) ||
      !std::isfinite(given.y()))
    return;
  const PhVector2f before = value();
  _impl->value = given;
  changed(before);
}
void PhRangeSliderLayerComponent::setLow(double low) {
  const float high = value().y();
  if (std::isfinite(low))
    setValue({std::min(static_cast<float>(low), high), high});
}
void PhRangeSliderLayerComponent::setHigh(double high) {
  const float low = value().x();
  if (std::isfinite(high))
    setValue({low, std::max(static_cast<float>(high), low)});
}

double PhRangeSliderLayerComponent::minimum() const { return _impl->minimum; }
double PhRangeSliderLayerComponent::maximum() const { return _impl->maximum; }
double PhRangeSliderLayerComponent::step() const { return _impl->step; }
PhVector2f PhRangeSliderLayerComponent::initial() const {
  return _impl->initial;
}

#define PH_RANGE(Set, field, accepted)                                         \
  void PhRangeSliderLayerComponent::Set(double given) {                        \
    if (!std::isfinite(given) || _impl->field == (accepted))                   \
      return;                                                                  \
    const PhVector2f before = value();                                         \
    _impl->field = (accepted);                                                 \
    changed(before);                                                           \
    notifyPropertyChanged(#field);                                             \
  }

PH_RANGE(setMinimum, minimum, given)
PH_RANGE(setMaximum, maximum, given)
PH_RANGE(setStep, step, std::max(0.0, given))

#undef PH_RANGE

void PhRangeSliderLayerComponent::setInitial(const PhVector2f &initial) {
  if (_impl->initial == initial || !std::isfinite(initial.x()) ||
      !std::isfinite(initial.y()))
    return;
  _impl->initial = initial;
  notifyPropertyChanged("initial");
}

PhVector2f PhRangeSliderLayerComponent::parts() const {
  const double span = _impl->span();
  if (span == 0.0)
    return {0.0f, 0.0f};
  const auto along = [&](float number) {
    return static_cast<float>((static_cast<double>(number) - _impl->minimum) /
                              span);
  };
  const float a = along(value().x()), b = along(value().y());
  return {std::min(a, b), std::max(a, b)};
}

void PhRangeSliderLayerComponent::pointed(const PhLayerPointer &pointer) {
  using Phase = PhScenePointer::Phase;
  using Grip = Impl::Grip;
  if (pointer.phase == Phase::Release || pointer.phase == Phase::Cancel) {
    _impl->held.erase(pointer.pointer);
    return;
  }
  const bool standing = pointer.size.y() > pointer.size.x();
  const float length = standing ? pointer.size.y() : pointer.size.x();
  const float part = standing ? 1.0f - pointer.at.y() / pointer.size.y()
                              : pointer.at.x() / pointer.size.x();
  const double under =
      _impl->minimum + static_cast<double>(part) * _impl->span();
  // Both of them, as far as there is room for both.
  const auto shift = [&](const PhVector2f &from, double by) {
    const double least = std::min(_impl->minimum, _impl->maximum);
    const double most = std::max(_impl->minimum, _impl->maximum);
    if (_impl->step > 0.0)
      by = std::round(by / _impl->step) * _impl->step;
    by = std::clamp(by, least - static_cast<double>(from.x()),
                    most - static_cast<double>(from.y()));
    setValue({static_cast<float>(static_cast<double>(from.x()) + by),
              static_cast<float>(static_cast<double>(from.y()) + by)});
  };

  switch (pointer.phase) {
  case Phase::Press: {
    if (_impl->held.empty() && isSecondPress()) {
      setValue(_impl->initial);
      return;
    }
    // An end is as wide as a finger, but leaves a third of what is between them
    // for both.
    const PhVector2f now = value();
    const double most = std::abs(_impl->span());
    const double between = static_cast<double>(now.y() - now.x());
    const double near =
        std::min(most * 14.0 / static_cast<double>(std::max(length, 1.0f)),
                 between / 3.0);
    const double x = static_cast<double>(now.x());
    const double y = static_cast<double>(now.y());
    Grip grip = under > x + near && under < y - near        ? Grip::Both
                : std::abs(under - x) < std::abs(under - y) ? Grip::Low
                                                            : Grip::High;
    // Two that are at one place part in the way it is pressed.
    if (x == y)
      grip = under < x ? Grip::Low : Grip::High;
    // One finger to an end, and none to both while an end is held.
    if (_impl->isHeld(Grip::Both) || _impl->isHeld(grip) ||
        (grip == Grip::Both && !_impl->held.empty()))
      return;
    _impl->held[pointer.pointer] = {grip, under, now};
    if (grip == Grip::Low)
      setLow(under);
    else if (grip == Grip::High)
      setHigh(under);
    break;
  }
  case Phase::Move: {
    const auto held = _impl->held.find(pointer.pointer);
    if (held == _impl->held.end())
      return;
    if (held->second.grip == Grip::Low)
      setLow(under);
    else if (held->second.grip == Grip::High)
      setHigh(under);
    else
      shift(held->second.value, under - held->second.from);
    break;
  }
  case Phase::Scroll:
    if (_impl->held.empty())
      shift(value(),
            static_cast<double>(pointer.scroll.y()) *
                std::max(_impl->step, std::abs(_impl->span()) / 100.0));
    break;
  default:
    break;
  }
}

void PhRangeSliderLayerComponent::onStop() {
  _impl->held.clear();
  PhControlLayerComponent::onStop();
}

void PhRangeSliderLayerComponent::paint(PhPanelPainter &painter,
                                        const PhVector2f &size) const {
  const float round = cornerOf(size);
  const float height = letters(size);
  painter.rect({0.0f, 0.0f, size.x(), size.y()}, background(), round);
  const PhVector2f at = parts();
  const PhColor fill = mix(background(), color(), 0.75f);
  const auto textOf = [&](double number) {
    return numberText(number, _impl->minimum, _impl->maximum, _impl->step);
  };
  const std::string low = textOf(this->low());
  const std::string high = textOf(this->high());
  if (size.y() > size.x()) {
    const float top = (1.0f - at.y()) * size.y();
    const float bottom = (1.0f - at.x()) * size.y();
    painter.rect({0.0f, top, size.x(), bottom - top}, fill);
    for (const float y : {top, bottom})
      painter.rect(
          {0.0f, std::clamp(y - 1.5f, 0.0f, size.y() - 3.0f), size.x(), 3.0f},
          color());
    const float line = height * 1.5f;
    // The larger number is at the top when the maximum is.
    const bool isUp = _impl->span() >= 0.0;
    painter.text(isUp ? high : low, {4.0f, 2.0f, size.x() - 8.0f, line}, height,
                 textColor());
    painter.text(isUp ? low : high,
                 {4.0f, size.y() - line - 2.0f, size.x() - 8.0f, line}, height,
                 textColor());
    painter.text(label(),
                 {4.0f, (size.y() - line) * 0.5f, size.x() - 8.0f, line},
                 height, textColor());
    return;
  }
  const float left = at.x() * size.x(), right = at.y() * size.x();
  painter.rect({left, 0.0f, right - left, size.y()}, fill);
  for (const float x : {left, right})
    painter.rect(
        {std::clamp(x - 1.5f, 0.0f, size.x() - 3.0f), 0.0f, 3.0f, size.y()},
        color());
  const float pad = height * 0.6f;
  const float room = std::max(1.0f, (size.x() - 3.0f * pad) * 0.5f);
  painter.text(label(), {pad, 0.0f, room, size.y()}, height, textColor(),
               PhTextAlign::Left);
  painter.text(low + " – " + high,
               {size.x() - pad - room, 0.0f, room, size.y()}, height,
               textColor(), PhTextAlign::Right);
}

// ── Two at once ─────────────────────────────────────────────────────────────

PhVector2f PhXyPadLayerComponent::value() const {
  PhVector2f out;
  for (int i = 0; i < 2; ++i)
    out[i] = std::clamp(_value[i], std::min(_minimum[i], _maximum[i]),
                        std::max(_minimum[i], _maximum[i]));
  return out;
}

PhVariant PhXyPadLayerComponent::told() const {
  return PhVariant(std::make_shared<PhVector2f>(value()));
}

void PhXyPadLayerComponent::changed(const PhVector2f &before) {
  touch();
  if (value() != before)
    tell("value", told());
}

#define PH_PAD(Set, field, name)                                               \
  void PhXyPadLayerComponent::Set(const PhVector2f &given) {                   \
    if (field == given || !std::isfinite(given.x()) ||                         \
        !std::isfinite(given.y()))                                             \
      return;                                                                  \
    const PhVector2f before = value();                                         \
    field = given;                                                             \
    changed(before);                                                           \
    notifyPropertyChanged(name);                                               \
  }

PH_PAD(setMinimum, _minimum, "minimum")
PH_PAD(setMaximum, _maximum, "maximum")
PH_PAD(setInitial, _initial, "initial")

#undef PH_PAD

void PhXyPadLayerComponent::setValue(const PhVector2f &given) {
  if (_value == given || !std::isfinite(given.x()) || !std::isfinite(given.y()))
    return;
  const PhVector2f before = value();
  _value = given;
  changed(before);
}

void PhXyPadLayerComponent::pointed(const PhLayerPointer &pointer) {
  using Phase = PhScenePointer::Phase;
  if (pointer.phase == Phase::Release || pointer.phase == Phase::Cancel) {
    if (_pointer == pointer.pointer)
      _pointer = -1;
    return;
  }
  if (pointer.phase == Phase::Press) {
    if (_pointer != -1)
      return;
    if (isSecondPress()) {
      setValue(_initial);
      return;
    }
    _pointer = pointer.pointer;
  }
  if (_pointer != pointer.pointer)
    return;
  const float x = std::clamp(pointer.at.x() / pointer.size.x(), 0.0f, 1.0f);
  const float y =
      std::clamp(1.0f - pointer.at.y() / pointer.size.y(), 0.0f, 1.0f);
  setValue({_minimum.x() + x * (_maximum.x() - _minimum.x()),
            _minimum.y() + y * (_maximum.y() - _minimum.y())});
}

void PhXyPadLayerComponent::onStop() {
  _pointer = -1;
  PhControlLayerComponent::onStop();
}

void PhXyPadLayerComponent::paint(PhPanelPainter &painter,
                                  const PhVector2f &size) const {
  const auto along = [&](int i) {
    const float span = _maximum[i] - _minimum[i];
    return span == 0.0f ? 0.0f : (value()[i] - _minimum[i]) / span;
  };
  const float x = along(0) * size.x();
  const float y = (1.0f - along(1)) * size.y();
  painter.rect({0.0f, 0.0f, size.x(), size.y()}, background(), cornerOf(size));
  const PhColor faint = mix(background(), textColor(), 0.12f);
  painter.line({{size.x() * 0.5f, 0.0f}, {size.x() * 0.5f, size.y()}}, 1.0f,
               faint);
  painter.line({{0.0f, size.y() * 0.5f}, {size.x(), size.y() * 0.5f}}, 1.0f,
               faint);
  const PhColor cross = mix(background(), color(), 0.6f);
  painter.line({{x, 0.0f}, {x, size.y()}}, 1.5f, cross);
  painter.line({{0.0f, y}, {size.x(), y}}, 1.5f, cross);
  const float dot =
      std::clamp(std::min(size.x(), size.y()) * 0.06f, 5.0f, 18.0f);
  painter.disc({std::clamp(x, dot, std::max(dot, size.x() - dot)),
                std::clamp(y, dot, std::max(dot, size.y() - dot))},
               dot, color());
  const float height =
      textSize() > 0.0f
          ? textSize()
          : std::clamp(std::min(size.x(), size.y()) * 0.08f, 9.0f, 22.0f);
  painter.text(label(), {8.0f, 4.0f, size.x() - 16.0f, height * 1.5f}, height,
               textColor(), PhTextAlign::Left);
  painter.text(
      std::format("{:.2f}, {:.2f}", value().x(), value().y()),
      {8.0f, size.y() - height * 1.5f - 4.0f, size.x() - 16.0f, height * 1.5f},
      height, mix(background(), textColor(), 0.7f), PhTextAlign::Right);
}

// ── A row of them ───────────────────────────────────────────────────────────

struct PhMultiSliderLayerComponent::Impl {
  std::vector<double> values = std::vector<double>(16, 0.0);
  double minimum = 0.0;
  double maximum = 1.0;
  double step = 0.0;
  PhRef<PhTableResource> table;
  std::string column;
  uint64_t tableSeen = 0;
  // Where each pointer drew last, so that a fast stroke leaves no gap.
  std::map<int, PhVector2f> strokes;

  double fitted(double value) const {
    if (step > 0.0)
      value = minimum + std::round((value - minimum) / step) * step;
    return std::clamp(value, std::min(minimum, maximum),
                      std::max(minimum, maximum));
  }
};

PhMultiSliderLayerComponent::PhMultiSliderLayerComponent()
    : _impl(std::make_unique<Impl>()) {}
PhMultiSliderLayerComponent::~PhMultiSliderLayerComponent() = default;

int PhMultiSliderLayerComponent::count() const {
  return static_cast<int>(_impl->values.size());
}
void PhMultiSliderLayerComponent::setCount(int count) {
  count = std::clamp(count, 1, kMostSliders);
  if (count == this->count())
    return;
  _impl->values.resize(static_cast<size_t>(count), _impl->minimum);
  tell("values", told());
  notifyPropertyChanged("count");
}

std::vector<double> PhMultiSliderLayerComponent::values() const {
  std::vector<double> all;
  if (const auto table = _impl->table.shared()) {
    all = table->numbers(_impl->column);
    if (all.size() > static_cast<size_t>(kMostSliders))
      all.resize(static_cast<size_t>(kMostSliders));
  } else {
    all = _impl->values;
  }
  for (double &value : all)
    value = _impl->fitted(value);
  return all;
}

PhVariant PhMultiSliderLayerComponent::told() const { return listOf(values()); }

void PhMultiSliderLayerComponent::setValues(const std::vector<double> &values) {
  std::vector<double> kept = values;
  if (kept.empty())
    kept.assign(1, _impl->minimum);
  if (kept.size() > static_cast<size_t>(kMostSliders))
    kept.resize(static_cast<size_t>(kMostSliders));
  for (double &value : kept)
    if (!std::isfinite(value))
      value = _impl->minimum;
  if (kept == _impl->values)
    return;
  const bool resized = kept.size() != _impl->values.size();
  _impl->values = std::move(kept);
  tell("values", told());
  if (resized)
    notifyPropertyChanged("count");
}

double PhMultiSliderLayerComponent::minimum() const { return _impl->minimum; }
double PhMultiSliderLayerComponent::maximum() const { return _impl->maximum; }
double PhMultiSliderLayerComponent::step() const { return _impl->step; }

#define PH_SLIDERS(Set, field, accepted)                                       \
  void PhMultiSliderLayerComponent::Set(double given) {                        \
    if (!std::isfinite(given) || _impl->field == (accepted))                   \
      return;                                                                  \
    const std::vector<double> before = values();                               \
    _impl->field = (accepted);                                                 \
    touch();                                                                   \
    if (values() != before)                                                    \
      tell("values", told());                                                  \
    notifyPropertyChanged(#field);                                             \
  }

PH_SLIDERS(setMinimum, minimum, given)
PH_SLIDERS(setMaximum, maximum, given)
PH_SLIDERS(setStep, step, std::max(0.0, given))

#undef PH_SLIDERS

PhRef<PhTableResource> PhMultiSliderLayerComponent::table() const {
  return _impl->table.shared();
}
void PhMultiSliderLayerComponent::setTable(PhRef<PhTableResource> table) {
  if (_impl->table.shared() == table.shared())
    return;
  _impl->table = table.shared();
  touch();
  notifyPropertyChanged("table");
}
const std::string &PhMultiSliderLayerComponent::column() const {
  return _impl->column;
}
void PhMultiSliderLayerComponent::setColumn(const std::string &column) {
  if (_impl->column == column)
    return;
  _impl->column = column;
  touch();
  notifyPropertyChanged("column");
}
std::string PhMultiSliderLayerComponent::columnOptions() const {
  const auto table = _impl->table.shared();
  return table ? table->columnOptions() : std::string();
}

void PhMultiSliderLayerComponent::onUpdateContent() {
  if (const auto table = _impl->table.shared())
    if (const uint64_t changes = table->changes();
        changes != _impl->tableSeen) {
      _impl->tableSeen = changes;
      tell("values", told());
    }
  PhControlLayerComponent::onUpdateContent();
}

void PhMultiSliderLayerComponent::pointed(const PhLayerPointer &pointer) {
  using Phase = PhScenePointer::Phase;
  if (pointer.phase == Phase::Release || pointer.phase == Phase::Cancel) {
    _impl->strokes.erase(pointer.pointer);
    return;
  }
  if (pointer.phase == Phase::Press)
    _impl->strokes[pointer.pointer] = pointer.at;
  const auto stroke = _impl->strokes.find(pointer.pointer);
  if (stroke == _impl->strokes.end() || pointer.phase == Phase::Scroll)
    return;
  const PhVector2f from = stroke->second;
  stroke->second = pointer.at;
  std::vector<double> all = values();
  if (all.empty())
    return;
  const auto most = static_cast<int>(all.size()) - 1;
  const float wide = pointer.size.x() / static_cast<float>(all.size());
  const auto slot = [&](float x) {
    return std::clamp(static_cast<int>(std::floor(x / wide)), 0, most);
  };
  const int first = slot(from.x()), last = slot(pointer.at.x());
  const auto table = _impl->table.shared();
  for (int i = std::min(first, last); i <= std::max(first, last); ++i) {
    // Where the stroke is over the middle of this one.
    const float across = pointer.at.x() - from.x();
    const float middle = (static_cast<float>(i) + 0.5f) * wide;
    const float along =
        first == last || i == last ? 1.0f
        : i == first ? 0.0f
                     : std::clamp((middle - from.x()) / across, 0.0f, 1.0f);
    const float y = from.y() + (pointer.at.y() - from.y()) * along;
    const double part = std::clamp(1.0f - y / pointer.size.y(), 0.0f, 1.0f);
    const double value = _impl->fitted(
        _impl->minimum + part * (_impl->maximum - _impl->minimum));
    all[static_cast<size_t>(i)] = value;
    if (table) {
      try {
        table->setValue(i, _impl->column, PhVariant(value));
      } catch (const std::invalid_argument &) {
        return; // a row that went meanwhile
      }
    }
  }
  if (!table)
    setValues(all);
}

void PhMultiSliderLayerComponent::onStop() {
  _impl->strokes.clear();
  PhControlLayerComponent::onStop();
}

void PhMultiSliderLayerComponent::paint(PhPanelPainter &painter,
                                        const PhVector2f &size) const {
  painter.rect({0.0f, 0.0f, size.x(), size.y()}, background(), cornerOf(size));
  const std::vector<double> all = values();
  const double span = _impl->maximum - _impl->minimum;
  if (!all.empty() && span != 0.0) {
    const PhRectf area = inside(size, 3.0f);
    const float wide = area.width() / static_cast<float>(all.size());
    const float gap = wide > 6.0f ? 2.0f : wide > 3.0f ? 1.0f : 0.0f;
    // From nothing, where that is between the two ends.
    const auto along = [&](double value) {
      return static_cast<float>((value - _impl->minimum) / span);
    };
    const float zero = std::clamp(along(0.0), 0.0f, 1.0f);
    for (size_t i = 0; i < all.size(); ++i) {
      const float at = along(all[i]);
      const float top = area.y() + (1.0f - std::max(at, zero)) * area.height();
      const float high = std::max(2.0f, std::abs(at - zero) * area.height());
      painter.rect({area.x() + static_cast<float>(i) * wide + gap * 0.5f,
                    std::min(top, area.y() + area.height() - high), wide - gap,
                    high},
                   color(), std::min(2.0f, wide * 0.2f));
    }
  }
  const float height = textSize() > 0.0f
                           ? textSize()
                           : std::clamp(size.y() * 0.12f, 9.0f, 20.0f);
  painter.text(label(), {8.0f, 4.0f, size.x() - 16.0f, height * 1.5f}, height,
               textColor(), PhTextAlign::Left);
}

PH_REGISTRATION {
  PhType<PhSliderLayerComponent>("SliderLayerComponent")
      .module("SceneComposite")
      .constructor<>()
      .base<PhNumberControlLayerComponent>()
      .typeMeta(PhMeta::NodePreset, "Slider")
      .typeMeta(PhMeta::PresetCategory, "Control");

  PhType<PhDialLayerComponent>("DialLayerComponent")
      .module("SceneComposite")
      .constructor<>()
      .base<PhNumberControlLayerComponent>()
      .typeMeta(PhMeta::NodePreset, "Dial")
      .typeMeta(PhMeta::PresetCategory, "Control");

  PhType<PhNumberLayerComponent>("NumberLayerComponent")
      .module("SceneComposite")
      .constructor<>()
      .base<PhNumberControlLayerComponent>()
      .typeMeta(PhMeta::NodePreset, "Number")
      .typeMeta(PhMeta::PresetCategory, "Control");

  PhType<PhRangeSliderLayerComponent>("RangeSliderLayerComponent")
      .module("SceneComposite")
      .constructor<>()
      .base<PhControlLayerComponent>()
      .typeMeta(PhMeta::NodePreset, "Range Slider")
      .typeMeta(PhMeta::PresetCategory, "Control")
      .property("value", &PhRangeSliderLayerComponent::value,
                &PhRangeSliderLayerComponent::setValue)
      .meta(PhMeta::Description, "From the lower number to the higher.")
      .property("low", &PhRangeSliderLayerComponent::low,
                &PhRangeSliderLayerComponent::setLow)
      .meta(PhMeta::Transient)
      .meta(PhMeta::Description,
            "The lower one by itself, to link another property to.")
      .property("high", &PhRangeSliderLayerComponent::high,
                &PhRangeSliderLayerComponent::setHigh)
      .meta(PhMeta::Transient)
      .meta(PhMeta::Description, "The higher one.")
      .property("minimum", &PhRangeSliderLayerComponent::minimum,
                &PhRangeSliderLayerComponent::setMinimum)
      .meta(PhMeta::Description,
            "The value at the left, or at the bottom. It may be the larger of "
            "the two.")
      .property("maximum", &PhRangeSliderLayerComponent::maximum,
                &PhRangeSliderLayerComponent::setMaximum)
      .property("step", &PhRangeSliderLayerComponent::step,
                &PhRangeSliderLayerComponent::setStep)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Description, "Only every so much; 0 is any value.")
      .property("initial", &PhRangeSliderLayerComponent::initial,
                &PhRangeSliderLayerComponent::setInitial)
      .meta(PhMeta::Description, "Where a double click takes it back to.");

  PhType<PhXyPadLayerComponent>("XyPadLayerComponent")
      .module("SceneComposite")
      .constructor<>()
      .base<PhControlLayerComponent>()
      .typeMeta(PhMeta::NodePreset, "XY Pad")
      .typeMeta(PhMeta::PresetCategory, "Control")
      .property("value", &PhXyPadLayerComponent::value,
                &PhXyPadLayerComponent::setValue)
      .property("minimum", &PhXyPadLayerComponent::minimum,
                &PhXyPadLayerComponent::setMinimum)
      .meta(PhMeta::Description, "The values at the left, and at the bottom.")
      .property("maximum", &PhXyPadLayerComponent::maximum,
                &PhXyPadLayerComponent::setMaximum)
      .meta(PhMeta::Description, "The values at the right, and at the top.")
      .property("initial", &PhXyPadLayerComponent::initial,
                &PhXyPadLayerComponent::setInitial)
      .meta(PhMeta::Description, "Where a double click takes it back to.");

  PhType<PhMultiSliderLayerComponent>("MultiSliderLayerComponent")
      .module("SceneComposite")
      .constructor<>()
      .base<PhControlLayerComponent>()
      .typeMeta(PhMeta::NodePreset, "Multi Slider")
      .typeMeta(PhMeta::PresetCategory, "Control")
      .property("count", &PhMultiSliderLayerComponent::count,
                &PhMultiSliderLayerComponent::setCount)
      .meta(PhMeta::Min, 1)
      .meta(PhMeta::Max, kMostSliders)
      .meta(PhMeta::Description,
            "How many there are. With a table, as many as it has rows.")
      .property("values", &PhMultiSliderLayerComponent::values,
                &PhMultiSliderLayerComponent::setValues)
      .property("minimum", &PhMultiSliderLayerComponent::minimum,
                &PhMultiSliderLayerComponent::setMinimum)
      .property("maximum", &PhMultiSliderLayerComponent::maximum,
                &PhMultiSliderLayerComponent::setMaximum)
      .property("step", &PhMultiSliderLayerComponent::step,
                &PhMultiSliderLayerComponent::setStep)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Description, "Only every so much; 0 is any value.")
      .property("table", &PhMultiSliderLayerComponent::table,
                &PhMultiSliderLayerComponent::setTable)
      .meta(PhMeta::Description,
            "A Table to draw in instead: its rows, the numbers of `column`.")
      .property("column", &PhMultiSliderLayerComponent::column,
                &PhMultiSliderLayerComponent::setColumn)
      .meta(PhMeta::OptionsMethod, "columnOptions")
      .meta(PhMeta::Widget, "editableOptions")
      .method("columnOptions", &PhMultiSliderLayerComponent::columnOptions)
      .meta(PhMeta::ReadOnly);
}
