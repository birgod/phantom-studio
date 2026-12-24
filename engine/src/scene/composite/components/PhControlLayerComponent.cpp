#include "scene/composite/components/PhControlLayerComponent.hpp"

#include "font/PhFontFace.hpp"
#include "reflection/PhReflection.hpp"
#include "render/PhPanelPainter.hpp"
#include "resource/font/PhFontResource.hpp"
#include "scene/PhControlBoard.hpp"
#include "scene/PhPointerRouting.hpp"
#include "scene/PhSceneMeta.hpp"
#include "scene/composite/PhLayer.hpp"
#include "scene/composite/PhSceneComposite.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <format>
#include <set>

struct PhControlLayerComponent::Impl {
  std::string label;
  PhRef<PhFontResource> font;
  float textSize = 0.0f;
  PhColor color{0.30f, 0.68f, 1.0f, 1.0f};
  PhColor background{0.12f, 0.13f, 0.15f, 0.92f};
  PhColor textColor{0.95f, 0.96f, 0.98f, 1.0f};

  PhPanelPainter painter;
  uint64_t revision = 0;
  bool stale = true;
  PhVector2f size{0.0f, 0.0f};
  std::shared_ptr<PhControlState> state = std::make_shared<PhControlState>();
  std::string postedAs;
  std::string postedLayer;

  std::set<int> held; // the pointers that press it
  std::chrono::steady_clock::time_point pressedAt{};
  PhVector2f pressed{0.0f, 0.0f};
  bool second = false;
};

PhControlLayerComponent::PhControlLayerComponent()
    : _impl(std::make_unique<Impl>()) {}
PhControlLayerComponent::~PhControlLayerComponent() = default;

const std::string &PhControlLayerComponent::label() const {
  return _impl->label;
}
PhRef<PhFontResource> PhControlLayerComponent::font() const {
  return _impl->font.shared();
}
void PhControlLayerComponent::setFont(PhRef<PhFontResource> font) {
  if (_impl->font.shared() == font.shared())
    return;
  _impl->font = font.shared();
  touch();
  notifyPropertyChanged("font");
}
float PhControlLayerComponent::textSize() const { return _impl->textSize; }
PhColor PhControlLayerComponent::color() const { return _impl->color; }
PhColor PhControlLayerComponent::background() const {
  return _impl->background;
}
PhColor PhControlLayerComponent::textColor() const { return _impl->textColor; }

#define PH_CONTROL_LOOK(Set, Type, field, fitted)                              \
  void PhControlLayerComponent::Set(Type value) {                              \
    if (_impl->field == fitted)                                                \
      return;                                                                  \
    _impl->field = fitted;                                                     \
    touch();                                                                   \
    notifyPropertyChanged(#field);                                             \
  }

PH_CONTROL_LOOK(setLabel, const std::string &, label, value)
PH_CONTROL_LOOK(setTextSize, float, textSize, std::max(0.0f, value))
PH_CONTROL_LOOK(setColor, const PhColor &, color, value)
PH_CONTROL_LOOK(setBackground, const PhColor &, background, value)
PH_CONTROL_LOOK(setTextColor, const PhColor &, textColor, value)

#undef PH_CONTROL_LOOK

const PhPanelPainter &PhControlLayerComponent::look() const {
  return _impl->painter;
}
uint64_t PhControlLayerComponent::lookRevision() const {
  return _impl->revision;
}
const std::shared_ptr<PhControlState> &PhControlLayerComponent::state() const {
  return _impl->state;
}

void PhControlLayerComponent::touch() { _impl->stale = true; }

void PhControlLayerComponent::tell(const char *property,
                                   const PhVariant &value) {
  touch();
  _impl->state->setValue(value);
  notifyPropertyChanged(property);
}

void PhControlLayerComponent::onPointer(const PhLayerPointer &pointer) {
  using Phase = PhScenePointer::Phase;
  if (pointer.phase == Phase::Press) {
    if (!_impl->held.insert(pointer.pointer).second)
      return;
    const auto now = std::chrono::steady_clock::now();
    const float away = std::hypot(pointer.at.x() - _impl->pressed.x(),
                                  pointer.at.y() - _impl->pressed.y());
    // The third of three is a first again.
    _impl->second = !_impl->second &&
                    now - _impl->pressedAt < std::chrono::milliseconds(350) &&
                    away < 12.0f;
    _impl->pressedAt = now;
    _impl->pressed = pointer.at;
    if (_impl->held.size() == 1)
      _impl->state->press();
  }
  pointed(pointer);
  if ((pointer.phase == Phase::Release || pointer.phase == Phase::Cancel) &&
      _impl->held.erase(pointer.pointer) > 0 && _impl->held.empty())
    _impl->state->release();
}

bool PhControlLayerComponent::isSecondPress() const { return _impl->second; }

void PhControlLayerComponent::onStop() {
  // Nobody will tell it of the release.
  if (!_impl->held.empty())
    _impl->state->release();
  _impl->held.clear();
  _impl->second = false;
  touch();
  _impl->painter.release();
}

void PhControlLayerComponent::onUpdateContent() {
  auto *node = layer();
  if (!node)
    return;
  if (_impl->postedAs != id() || _impl->postedLayer != node->id()) {
    _impl->postedAs = id();
    _impl->postedLayer = node->id();
    if (const PhVariant now = told(); now.isValid())
      _impl->state->begin(now);
    PhControlBoard::post(_impl->postedAs, _impl->state);
    PhControlBoard::post(_impl->postedLayer, _impl->state);
  }
  std::shared_ptr<const PhFontFace> face;
  if (_impl->font) {
    _impl->font->load();
    face = _impl->font->face();
  } else {
    face = PhPanelPainter::systemFace();
  }
  if (_impl->painter.face() != face) {
    _impl->painter.setFace(face);
    _impl->stale = true;
  }
  if (_impl->size != node->size()) {
    _impl->size = node->size();
    _impl->stale = true;
  }
  if (!_impl->stale)
    return;
  _impl->stale = false;
  _impl->painter.clear();
  if (_impl->size.x() >= 1.0f && _impl->size.y() >= 1.0f)
    paint(_impl->painter, _impl->size);
  ++_impl->revision;
}

void PhControlLayerComponent::render2d(PhGpuCommandBuffer &cb,
                                       const PhMatrix4f &ortho,
                                       PhGpuTextureFormat colorFormat) {
  auto *node = layer();
  if (!node)
    return;
  // The list is in pixels from the top-left, y down; the layer's own frame is
  // about its pivot, y up.
  PhMatrix4f place = PhMatrix4f::Identity();
  place(1, 1) = -1.0f;
  place(0, 3) = -node->pivot().x() * _impl->size.x();
  place(1, 3) = (1.0f - node->pivot().y()) * _impl->size.y();
  _impl->painter.draw(cb, ortho * node->worldMatrix() * place,
                      node->drawnOpacity(), colorFormat);
}

float PhControlLayerComponent::letters(const PhVector2f &size) const {
  if (_impl->textSize > 0.0f)
    return _impl->textSize;
  return std::clamp(std::min(size.x(), size.y()) * 0.32f, 9.0f, 28.0f);
}

PhColor PhControlLayerComponent::mix(const PhColor &from, const PhColor &to,
                                     float amount) {
  return from.lerp(to, amount);
}

std::string PhControlLayerComponent::numberText(double value, double minimum,
                                                double maximum, double step) {
  // As many digits as tell a hundredth of the way from the next, or one step.
  const double finest = step > 0.0 ? step : std::abs(maximum - minimum) / 100.0;
  int digits = 0;
  for (double unit = finest;
       digits < 5 && unit > 0.0 && std::abs(unit - std::round(unit)) > 1e-6 &&
       (step > 0.0 || unit < 1.0);
       unit *= 10.0)
    ++digits;
  std::string text = std::format("{:.{}f}", value, digits);
  if (text.starts_with('-') &&
      text.find_first_not_of("-0.") == std::string::npos)
    text.erase(0, 1);
  return text;
}

// ── Of one number ───────────────────────────────────────────────────────────

double PhNumberControlLayerComponent::value() const {
  const double low = std::min(_minimum, _maximum);
  const double high = std::max(_minimum, _maximum);
  double value = _value;
  if (_step > 0.0)
    value = _minimum + std::round((value - _minimum) / _step) * _step;
  return std::clamp(value, low, high);
}

void PhNumberControlLayerComponent::changed(double before) {
  touch();
  if (value() != before)
    tell("value", PhVariant(value()));
}

void PhNumberControlLayerComponent::setValue(double value) {
  if (!std::isfinite(value) || _value == value)
    return;
  const double before = this->value();
  _value = value;
  changed(before);
}

#define PH_CONTROL_NUMBER(Set, field, name, accepted)                          \
  void PhNumberControlLayerComponent::Set(double given) {                      \
    if (!std::isfinite(given) || field == (accepted))                          \
      return;                                                                  \
    const double before = value();                                             \
    field = (accepted);                                                        \
    changed(before);                                                           \
    notifyPropertyChanged(name);                                               \
  }

PH_CONTROL_NUMBER(setMinimum, _minimum, "minimum", given)
PH_CONTROL_NUMBER(setMaximum, _maximum, "maximum", given)
PH_CONTROL_NUMBER(setStep, _step, "step", std::max(0.0, given))
PH_CONTROL_NUMBER(setInitial, _initial, "initial", given)

#undef PH_CONTROL_NUMBER

float PhNumberControlLayerComponent::part() const {
  const double span = _maximum - _minimum;
  return span == 0.0 ? 0.0f : static_cast<float>((value() - _minimum) / span);
}

void PhNumberControlLayerComponent::setPart(double part) {
  setValue(_minimum + std::clamp(part, 0.0, 1.0) * (_maximum - _minimum));
}

std::string PhNumberControlLayerComponent::valueText() const {
  return numberText(value(), _minimum, _maximum, _step);
}

void PhNumberControlLayerComponent::pointed(const PhLayerPointer &pointer) {
  using Phase = PhScenePointer::Phase;
  switch (pointer.phase) {
  case Phase::Press:
    // One hand at a time.
    if (_pointer != -1)
      return;
    if (isSecondPress()) {
      setValue(_initial);
      return;
    }
    _pointer = pointer.pointer;
    _from = pointer.at;
    _begun = part();
    if (const double to = partAt(pointer); to >= 0.0)
      setPart(to);
    break;
  case Phase::Move:
    if (_pointer != pointer.pointer)
      return;
    if (const double to = partAt(pointer); to >= 0.0)
      setPart(to);
    else
      // Up and to the right is more; all of it is 200 pixels.
      setPart(_begun + (static_cast<double>(_from.y() - pointer.at.y()) +
                        static_cast<double>(pointer.at.x() - _from.x())) /
                           200.0);
    break;
  case Phase::Release:
  case Phase::Cancel:
    if (_pointer == pointer.pointer)
      _pointer = -1;
    break;
  case Phase::Scroll: {
    const double span = std::abs(_maximum - _minimum);
    const double by = std::max(_step, span / 100.0);
    setValue(value() + static_cast<double>(pointer.scroll.y()) * by);
    break;
  }
  }
}

void PhNumberControlLayerComponent::onStop() {
  _pointer = -1;
  PhControlLayerComponent::onStop();
}

PH_REGISTRATION {
  PhType<PhControlLayerComponent>("ControlLayerComponent")
      .module("SceneComposite")
      .base<PhLayerComponent>()
      .property("label", &PhControlLayerComponent::label,
                &PhControlLayerComponent::setLabel)
      .property("color", &PhControlLayerComponent::color,
                &PhControlLayerComponent::setColor)
      .meta(PhMeta::Description, "Of what is on, filled, or at the value.")
      .property("background", &PhControlLayerComponent::background,
                &PhControlLayerComponent::setBackground)
      .property("textColor", &PhControlLayerComponent::textColor,
                &PhControlLayerComponent::setTextColor)
      .property("font", &PhControlLayerComponent::font,
                &PhControlLayerComponent::setFont)
      .meta(PhMeta::Description, "With none, one that the machine has.")
      .property("textSize", &PhControlLayerComponent::textSize,
                &PhControlLayerComponent::setTextSize)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Description,
            "How high the letters are, in pixels. 0 goes by the size of the "
            "layer.");

  PhType<PhNumberControlLayerComponent>("NumberControlLayerComponent")
      .module("SceneComposite")
      .base<PhControlLayerComponent>()
      .property("value", &PhNumberControlLayerComponent::value,
                &PhNumberControlLayerComponent::setValue)
      .meta(PhMeta::Description,
            "Link another property to this one, and it moves with it.")
      .property("minimum", &PhNumberControlLayerComponent::minimum,
                &PhNumberControlLayerComponent::setMinimum)
      .meta(PhMeta::Description,
            "The value at the low end. It may be the larger of the two.")
      .property("maximum", &PhNumberControlLayerComponent::maximum,
                &PhNumberControlLayerComponent::setMaximum)
      .property("step", &PhNumberControlLayerComponent::step,
                &PhNumberControlLayerComponent::setStep)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Description, "Only every so much; 0 is any value.")
      .property("initial", &PhNumberControlLayerComponent::initial,
                &PhNumberControlLayerComponent::setInitial)
      .meta(PhMeta::Description, "Where a double click takes it back to.");
}
