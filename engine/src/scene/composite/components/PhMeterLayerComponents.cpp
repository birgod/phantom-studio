#include "scene/composite/components/PhMeterLayerComponents.hpp"

#include "PhEngine.hpp"
#include "audio/device/PhAudioServer.hpp"
#include "audio/device/PhBusEar.hpp"
#include "core/PhShowClock.hpp"
#include "reflection/PhReflection.hpp"
#include "render/PhPanelPainter.hpp"
#include "scene/PhPointerRouting.hpp"
#include "scene/PhSceneMeta.hpp"

#include <algorithm>
#include <cmath>
#include <deque>
#include <format>
#include <span>
#include <vector>

namespace {

constexpr float kQuietest = -60.0f; // dB, the bottom of a meter
constexpr float kFalls = 26.0f;     // dB a second
constexpr double kPeakStays = 1.2;  // seconds

PhAudioServer *mixer() {
  return PhEngine::instance().findSubsystem<PhAudioServer>();
}

float cornerOf(const PhVector2f &size) {
  return std::min(6.0f, std::min(size.x(), size.y()) * 0.15f);
}

} // namespace

// ── How much ────────────────────────────────────────────────────────────────

struct PhMeterLayerComponent::Impl {
  struct Bar {
    float level = 0.0f; // 0 to 1
    float peak = 0.0f;
    double peakAge = 0.0;
  };
  double value = 0.0;
  double minimum = 0.0;
  double maximum = 1.0;
  std::string bus;
  std::vector<Bar> bars{Bar{}};
  int64_t last = PhShowClock::now();

  float part() const {
    const double span = maximum - minimum;
    return span == 0.0 ? 0.0f
                       : static_cast<float>(
                             std::clamp((value - minimum) / span, 0.0, 1.0));
  }
};

PhMeterLayerComponent::PhMeterLayerComponent()
    : _impl(std::make_unique<Impl>()) {}
PhMeterLayerComponent::~PhMeterLayerComponent() = default;

double PhMeterLayerComponent::value() const { return _impl->value; }
void PhMeterLayerComponent::setValue(double value) {
  if (!std::isfinite(value) || _impl->value == value)
    return;
  _impl->value = value;
  tell("value", PhVariant(value));
}

#define PH_METER(Class, Get, Set, field, accepted)                             \
  double Class::Get() const { return _impl->field; }                           \
  void Class::Set(double given) {                                              \
    if (!std::isfinite(given) || _impl->field == (accepted))                   \
      return;                                                                  \
    _impl->field = (accepted);                                                 \
    touch();                                                                   \
    notifyPropertyChanged(#field);                                             \
  }

PH_METER(PhMeterLayerComponent, minimum, setMinimum, minimum, given)
PH_METER(PhMeterLayerComponent, maximum, setMaximum, maximum, given)

const std::string &PhMeterLayerComponent::bus() const { return _impl->bus; }
void PhMeterLayerComponent::setBus(const std::string &bus) {
  if (_impl->bus == bus)
    return;
  _impl->bus = bus;
  _impl->bars.assign(1, {});
  touch();
  notifyPropertyChanged("bus");
}
std::string PhMeterLayerComponent::busOptions() const {
  return PhBusEar::options();
}

bool PhMeterLayerComponent::hasLiveContent() const {
  return !_impl->bus.empty();
}

void PhMeterLayerComponent::onUpdateContent() {
  const int64_t now = PhShowClock::now();
  const double passed =
      std::min(0.5, static_cast<double>(now - _impl->last) * 1e-9);
  _impl->last = now;
  if (_impl->bus.empty()) {
    if (_impl->bars.size() != 1 || _impl->bars[0].level != _impl->part()) {
      _impl->bars.assign(1, {_impl->part(), 0.0f, 0.0});
      touch();
    }
  } else {
    const auto *audio = mixer();
    std::vector<float> levels =
        audio ? audio->getBusLevels(PhBusEar::nameOf(_impl->bus))
              : std::vector<float>();
    if (levels.empty())
      levels.assign(1, 0.0f);
    if (_impl->bars.size() != levels.size()) {
      _impl->bars.assign(levels.size(), {});
      touch();
    }
    for (size_t i = 0; i < levels.size(); ++i) {
      Impl::Bar &bar = _impl->bars[i];
      const Impl::Bar before = bar;
      const float decibels = 20.0f * std::log10(std::max(levels[i], 1e-6f));
      const float level =
          std::clamp((decibels - kQuietest) / -kQuietest, 0.0f, 1.0f);
      const float fallen =
          bar.level - kFalls / -kQuietest * static_cast<float>(passed);
      bar.level = std::max(level, std::max(0.0f, fallen));
      bar.peakAge += passed;
      if (bar.level >= bar.peak || bar.peakAge > kPeakStays) {
        bar.peak = bar.level;
        bar.peakAge = 0.0;
      }
      if (bar.level != before.level || bar.peak != before.peak)
        touch();
    }
  }
  PhControlLayerComponent::onUpdateContent();
}

void PhMeterLayerComponent::paint(PhPanelPainter &painter,
                                  const PhVector2f &size) const {
  painter.rect({0.0f, 0.0f, size.x(), size.y()}, background(), cornerOf(size));
  const bool standing = size.y() > size.x();
  const float height = letters(size);
  const float line = label().empty() ? 0.0f : height * 1.5f;
  const float pad = 3.0f;
  const PhRectf area{pad, pad, size.x() - 2.0f * pad,
                     size.y() - 2.0f * pad - line};
  if (area.width() <= 1.0f || area.height() <= 1.0f)
    return;
  const auto many = static_cast<float>(_impl->bars.size());
  const float each = (standing ? area.width() : area.height()) / many;
  const float gap = each > 5.0f ? 1.5f : 0.0f;
  const PhColor warm{1.0f, 0.75f, 0.2f, 1.0f};
  const PhColor hot{1.0f, 0.32f, 0.27f, 1.0f};
  const auto stretch = [&](size_t bar, float from, float to,
                           const PhColor &color) {
    if (to <= from)
      return;
    const float at = static_cast<float>(bar) * each + gap * 0.5f;
    if (standing)
      painter.rect({area.x() + at, area.y() + (1.0f - to) * area.height(),
                    each - gap, (to - from) * area.height()},
                   color);
    else
      painter.rect({area.x() + from * area.width(), area.y() + at,
                    (to - from) * area.width(), each - gap},
                   color);
  };
  const bool sound = !_impl->bus.empty();
  // From -12 dB and from -3, where a sound gets close to too loud.
  const float first = sound ? 0.8f : 1.0f;
  const float second = sound ? 0.95f : 1.0f;
  for (size_t i = 0; i < _impl->bars.size(); ++i) {
    const auto &bar = _impl->bars[i];
    stretch(i, 0.0f, 1.0f, mix(background(), textColor(), 0.06f));
    stretch(i, 0.0f, std::min(bar.level, first), color());
    stretch(i, first, std::min(bar.level, second), warm);
    stretch(i, second, bar.level, hot);
    if (sound && bar.peak > 0.01f)
      stretch(i, std::max(0.0f, bar.peak - 0.01f), bar.peak,
              bar.peak > second ? hot : textColor());
  }
  painter.text(label(),
               {2.0f, size.y() - line - pad * 0.5f, size.x() - 4.0f, line},
               height, textColor());
}

// ── Over time ───────────────────────────────────────────────────────────────

struct PhScopeLayerComponent::Impl {
  struct Moment {
    double time;
    double value;
  };
  double value = 0.0;
  double minimum = -1.0;
  double maximum = 1.0;
  double seconds = 4.0;
  std::string bus;

  double time = 0.0;
  std::deque<Moment> moments;

  // The bus as it is heard.
  PhBusWave wave;
};

PhScopeLayerComponent::PhScopeLayerComponent()
    : _impl(std::make_unique<Impl>()) {}
PhScopeLayerComponent::~PhScopeLayerComponent() = default;

double PhScopeLayerComponent::value() const { return _impl->value; }
void PhScopeLayerComponent::setValue(double value) {
  if (!std::isfinite(value) || _impl->value == value)
    return;
  _impl->value = value;
  tell("value", PhVariant(value));
}

PH_METER(PhScopeLayerComponent, minimum, setMinimum, minimum, given)
PH_METER(PhScopeLayerComponent, maximum, setMaximum, maximum, given)
PH_METER(PhScopeLayerComponent, seconds, setSeconds, seconds,
         std::clamp(given, 0.001, 600.0))

const std::string &PhScopeLayerComponent::bus() const { return _impl->bus; }
void PhScopeLayerComponent::setBus(const std::string &bus) {
  if (_impl->bus == bus)
    return;
  _impl->bus = bus;
  touch();
  notifyPropertyChanged("bus");
}
std::string PhScopeLayerComponent::busOptions() const {
  return PhBusEar::options();
}

bool PhScopeLayerComponent::hasLiveContent() const {
  return !_impl->bus.empty();
}

void PhScopeLayerComponent::onStart() {
  PhControlLayerComponent::onStart();
  _impl->time = 0.0;
  _impl->moments.clear();
  touch();
}

void PhScopeLayerComponent::onUpdate(double deltaTime) {
  PhControlLayerComponent::onUpdate(deltaTime);
  if (!_impl->bus.empty())
    return;
  _impl->time += deltaTime;
  // One before the beginning stays, for the line to come in from there. And no
  // more of them than a screen is wide.
  if (_impl->moments.size() < 2 ||
      _impl->time - _impl->moments[_impl->moments.size() - 2].time >
          _impl->seconds / 2000.0)
    _impl->moments.push_back({_impl->time, _impl->value});
  else
    _impl->moments.back() = {_impl->time, _impl->value};
  while (_impl->moments.size() > 2 &&
         _impl->moments[1].time < _impl->time - _impl->seconds)
    _impl->moments.pop_front();
  touch();
}

void PhScopeLayerComponent::onUpdateContent() {
  if (_impl->wave.listen(_impl->bus, _impl->seconds))
    touch();
  PhControlLayerComponent::onUpdateContent();
}

void PhScopeLayerComponent::paint(PhPanelPainter &painter,
                                  const PhVector2f &size) const {
  painter.rect({0.0f, 0.0f, size.x(), size.y()}, background(), cornerOf(size));
  const double span = _impl->maximum - _impl->minimum;
  const float thick = 2.0f;
  const auto high = [&](double value) {
    const double part =
        span == 0.0 ? 0.0
                    : std::clamp((value - _impl->minimum) / span, 0.0, 1.0);
    return thick +
           (1.0f - static_cast<float>(part)) * (size.y() - 2.0f * thick);
  };
  if ((_impl->minimum < 0.0) != (_impl->maximum < 0.0))
    painter.line({{0.0f, high(0.0)}, {size.x(), high(0.0)}}, 1.0f,
                 mix(background(), textColor(), 0.15f));
  std::vector<PhVector2f> line;
  if (_impl->bus.empty()) {
    for (const auto &moment : _impl->moments)
      line.push_back(
          {std::max(0.0f, size.x() * static_cast<float>(
                                         1.0 - (_impl->time - moment.time) /
                                                   _impl->seconds)),
           high(moment.value)});
  } else if (const auto wave = _impl->wave.shown(_impl->seconds);
             !wave.empty()) {
    const size_t shown = wave.size();
    // For each column the lowest and the highest, so that nothing is missed.
    const auto columns =
        static_cast<size_t>(std::clamp(size.x() * 0.5f, 16.0f, 1024.0f));
    if (shown <= columns * 2) {
      for (size_t i = 0; i < shown; ++i)
        line.push_back(
            {size.x() * static_cast<float>(i) / static_cast<float>(shown - 1),
             high(wave[i])});
    } else {
      for (size_t c = 0; c < columns; ++c) {
        const auto begin =
            wave.begin() + static_cast<std::ptrdiff_t>(c * shown / columns);
        const auto end = wave.begin() +
                         static_cast<std::ptrdiff_t>((c + 1) * shown / columns);
        const auto [low, top] = std::minmax_element(begin, end);
        const float x =
            size.x() * static_cast<float>(c) / static_cast<float>(columns - 1);
        const bool rises = low < top;
        line.push_back({x, high(rises ? *low : *top)});
        line.push_back({x, high(rises ? *top : *low)});
      }
    }
  }
  if (line.size() > 1)
    painter.line(std::move(line), thick, color());
  const float height = textSize() > 0.0f
                           ? textSize()
                           : std::clamp(size.y() * 0.12f, 9.0f, 20.0f);
  painter.text(label(), {8.0f, 4.0f, size.x() - 16.0f, height * 1.5f}, height,
               textColor(), PhTextAlign::Left);
  if (_impl->bus.empty())
    painter.text(std::format("{:.3g}", _impl->value),
                 {8.0f, 4.0f, size.x() - 16.0f, height * 1.5f}, height,
                 mix(background(), textColor(), 0.7f), PhTextAlign::Right);
}

// ── At each height ──────────────────────────────────────────────────────────

namespace {

std::string hertzText(double hertz) {
  return hertz >= 1000.0 ? std::format("{:.3g} kHz", hertz / 1000.0)
                         : std::format("{:.0f} Hz", hertz);
}

} // namespace

struct PhSpectrumLayerComponent::Impl {
  std::string bus = PhBusEar::Master;
  PhSpectrumStyle style = PhSpectrumStyle::Curve;
  int bands = 60;
  double lowest = 20.0;
  double highest = 20000.0;
  double minimum = -90.0;
  double maximum = 0.0;

  PhBusSpectrum heard;

  int finger = -1;
  float at = 0.0f; // of the way across, where it is

  double hertzAt(double part) const {
    return lowest * std::pow(highest / lowest, part);
  }

  // Whether it looks another now.
  bool listen() {
    return heard.listen({.bus = bus,
                         .bands = bands,
                         .lowest = lowest,
                         .highest = highest,
                         .quietest = minimum,
                         .falls = kFalls});
  }
};

PhSpectrumLayerComponent::PhSpectrumLayerComponent()
    : _impl(std::make_unique<Impl>()) {}
PhSpectrumLayerComponent::~PhSpectrumLayerComponent() = default;

const std::string &PhSpectrumLayerComponent::bus() const { return _impl->bus; }
void PhSpectrumLayerComponent::setBus(const std::string &bus) {
  if (_impl->bus == bus)
    return;
  _impl->bus = bus;
  touch();
  notifyPropertyChanged("bus");
}
std::string PhSpectrumLayerComponent::busOptions() const {
  return PhBusEar::options();
}
PhSpectrumStyle PhSpectrumLayerComponent::style() const { return _impl->style; }
void PhSpectrumLayerComponent::setStyle(PhSpectrumStyle style) {
  if (_impl->style == style)
    return;
  _impl->style = style;
  touch();
  notifyPropertyChanged("style");
}
int PhSpectrumLayerComponent::bands() const { return _impl->bands; }
void PhSpectrumLayerComponent::setBands(int bands) {
  bands = std::clamp(bands, 2, PhBusSpectrum::MostBands);
  if (_impl->bands == bands)
    return;
  _impl->bands = bands;
  touch();
  notifyPropertyChanged("bands");
}

PH_METER(PhSpectrumLayerComponent, lowest, setLowest, lowest,
         std::clamp(given, 1.0, 96000.0))
PH_METER(PhSpectrumLayerComponent, highest, setHighest, highest,
         std::clamp(given, 1.0, 96000.0))
PH_METER(PhSpectrumLayerComponent, minimum, setMinimum, minimum, given)
PH_METER(PhSpectrumLayerComponent, maximum, setMaximum, maximum, given)

#undef PH_METER

const std::vector<double> &PhSpectrumLayerComponent::levels() const {
  return _impl->heard.levels();
}

bool PhSpectrumLayerComponent::hasLiveContent() const {
  return !_impl->bus.empty();
}

void PhSpectrumLayerComponent::onUpdateContent() {
  if (_impl->listen())
    touch();
  PhControlLayerComponent::onUpdateContent();
}

void PhSpectrumLayerComponent::pointed(const PhLayerPointer &pointer) {
  using Phase = PhScenePointer::Phase;
  switch (pointer.phase) {
  case Phase::Press:
    if (_impl->finger != -1)
      return;
    _impl->finger = pointer.pointer;
    break;
  case Phase::Move:
    break;
  case Phase::Release:
  case Phase::Cancel:
    if (_impl->finger == pointer.pointer) {
      _impl->finger = -1;
      touch();
    }
    return;
  case Phase::Scroll:
    return;
  }
  if (_impl->finger != pointer.pointer)
    return;
  _impl->at = std::clamp(pointer.at.x() / pointer.size.x(), 0.0f, 1.0f);
  touch();
}

void PhSpectrumLayerComponent::onStop() {
  _impl->finger = -1;
  PhControlLayerComponent::onStop();
}

void PhSpectrumLayerComponent::paint(PhPanelPainter &painter,
                                     const PhVector2f &size) const {
  painter.rect({0.0f, 0.0f, size.x(), size.y()}, background(), cornerOf(size));
  const double octaves = std::log(_impl->highest / _impl->lowest);
  const double span = _impl->maximum - _impl->minimum;
  const float height = textSize() > 0.0f
                           ? textSize()
                           : std::clamp(size.y() * 0.08f, 9.0f, 16.0f);
  const PhColor faint = mix(background(), textColor(), 0.12f);
  const PhColor pale = mix(background(), textColor(), 0.5f);
  const float bottom = size.y() - height * 1.5f;
  if (octaves == 0.0 || span == 0.0 || bottom <= 4.0f)
    return;
  const auto high = [&](double decibels) {
    const double part =
        std::clamp((decibels - _impl->minimum) / span, 0.0, 1.0);
    return 2.0f + (1.0f - static_cast<float>(part)) * (bottom - 2.0f);
  };
  for (const double hertz : {10.0, 100.0, 1000.0, 10000.0}) {
    const auto x = static_cast<float>(std::log(hertz / _impl->lowest) /
                                      octaves * size.x());
    if (x <= 1.0f || x >= size.x() - 1.0f)
      continue;
    painter.line({{x, 0.0f}, {x, bottom}}, 1.0f, faint);
    painter.text(hertz >= 1000.0 ? std::format("{:.0f}k", hertz / 1000.0)
                                 : std::format("{:.0f}", hertz),
                 {x - height * 2.0f, bottom, height * 4.0f, height * 1.5f},
                 height, pale);
  }
  const double least = std::min(_impl->minimum, _impl->maximum);
  const double most = std::max(_impl->minimum, _impl->maximum);
  // Every 20 dB, or fewer when that is many.
  const double every = 20.0 * std::ceil((most - least) / 200.0);
  for (double line = std::ceil(least / every) * every; line < most;
       line += every)
    if (line > least)
      painter.line({{0.0f, high(line)}, {size.x(), high(line)}}, 1.0f, faint);

  const std::vector<double> &levels = _impl->heard.levels();
  const float wide =
      size.x() / static_cast<float>(std::max<size_t>(1, levels.size()));
  if (_impl->style == PhSpectrumStyle::Bars) {
    const float gap = wide > 6.0f ? 2.0f : wide > 3.0f ? 1.0f : 0.0f;
    for (size_t i = 0; i < levels.size(); ++i)
      painter.rect({static_cast<float>(i) * wide + gap * 0.5f, high(levels[i]),
                    wide - gap, bottom - high(levels[i])},
                   color());
  } else if (levels.size() > 1) {
    std::vector<PhVector2f> line;
    for (size_t i = 0; i < levels.size(); ++i)
      line.push_back({(static_cast<float>(i) + 0.5f) * wide, high(levels[i])});
    line.insert(line.begin(), {0.0f, line.front().y()});
    line.push_back({size.x(), line.back().y()});
    painter.line(std::move(line), 2.0f, color());
  }

  painter.text(label(), {8.0f, 4.0f, size.x() - 16.0f, height * 1.5f}, height,
               textColor(), PhTextAlign::Left);
  if (_impl->finger == -1 || levels.empty())
    return;
  const float x = _impl->at * size.x();
  painter.line({{x, 0.0f}, {x, bottom}}, 1.0f, textColor());
  const size_t band =
      std::min(static_cast<size_t>(x / wide), levels.size() - 1);
  painter.text(
      std::format("{}  {:.0f} dB",
                  hertzText(_impl->hertzAt(static_cast<double>(_impl->at))),
                  levels[band]),
      {8.0f, 4.0f, size.x() - 16.0f, height * 1.5f}, height, textColor(),
      PhTextAlign::Right);
}

PH_REGISTRATION {
  PhEnum<PhSpectrumStyle>("SpectrumStyle")
      .module("SceneComposite")
      .value("Curve", PhSpectrumStyle::Curve)
      .value("Bars", PhSpectrumStyle::Bars);

  using Spectrum = PhSpectrumLayerComponent;
  PhType<Spectrum>("SpectrumLayerComponent")
      .module("SceneComposite")
      .constructor<>()
      .base<PhControlLayerComponent>()
      .typeMeta(PhMeta::NodePreset, "Spectrum")
      .typeMeta(PhMeta::PresetCategory, "Control")
      .property("bus", &Spectrum::bus, &Spectrum::setBus)
      .meta(PhMeta::OptionsMethod, "busOptions")
      .meta(PhMeta::Widget, "editableOptions")
      .meta(PhMeta::Description,
            "The bus of the mix to look at. Master is what reaches the "
            "speakers.")
      .property("style", &Spectrum::style, &Spectrum::setStyle)
      .property("bands", &Spectrum::bands, &Spectrum::setBands)
      .meta(PhMeta::Min, 2)
      .meta(PhMeta::Max, PhBusSpectrum::MostBands)
      .meta(PhMeta::Description,
            "Into how many it is divided, each as wide as another to the ear.")
      .property("lowest", &Spectrum::lowest, &Spectrum::setLowest)
      .meta(PhMeta::Unit, "Hz")
      .meta(PhMeta::Description, "At the left.")
      .property("highest", &Spectrum::highest, &Spectrum::setHighest)
      .meta(PhMeta::Unit, "Hz")
      .meta(PhMeta::Description, "At the right.")
      .property("minimum", &Spectrum::minimum, &Spectrum::setMinimum)
      .meta(PhMeta::Unit, "dB")
      .meta(PhMeta::Description, "At the bottom.")
      .property("maximum", &Spectrum::maximum, &Spectrum::setMaximum)
      .meta(PhMeta::Unit, "dB")
      .meta(PhMeta::Description, "At the top. A sine as loud as can be is 0.")
      .method("busOptions", &Spectrum::busOptions)
      .meta(PhMeta::ReadOnly);

  PhType<PhMeterLayerComponent>("MeterLayerComponent")
      .module("SceneComposite")
      .constructor<>()
      .base<PhControlLayerComponent>()
      .typeMeta(PhMeta::NodePreset, "Meter")
      .typeMeta(PhMeta::PresetCategory, "Control")
      .property("value", &PhMeterLayerComponent::value,
                &PhMeterLayerComponent::setValue)
      .meta(PhMeta::Description,
            "What it shows with no bus: link it to what is to be read.")
      .property("minimum", &PhMeterLayerComponent::minimum,
                &PhMeterLayerComponent::setMinimum)
      .property("maximum", &PhMeterLayerComponent::maximum,
                &PhMeterLayerComponent::setMaximum)
      .property("bus", &PhMeterLayerComponent::bus,
                &PhMeterLayerComponent::setBus)
      .meta(PhMeta::OptionsMethod, "busOptions")
      .meta(PhMeta::Widget, "editableOptions")
      .meta(PhMeta::Description,
            "How loud a bus of the mix is, instead: each of its channels, from "
            "-60 dB to 0. Master is what reaches the speakers.")
      .method("busOptions", &PhMeterLayerComponent::busOptions)
      .meta(PhMeta::ReadOnly);

  PhType<PhScopeLayerComponent>("ScopeLayerComponent")
      .module("SceneComposite")
      .constructor<>()
      .base<PhControlLayerComponent>()
      .typeMeta(PhMeta::NodePreset, "Scope")
      .typeMeta(PhMeta::PresetCategory, "Control")
      .property("value", &PhScopeLayerComponent::value,
                &PhScopeLayerComponent::setValue)
      .meta(PhMeta::Description,
            "What it follows with no bus: link it to what is to be read.")
      .property("minimum", &PhScopeLayerComponent::minimum,
                &PhScopeLayerComponent::setMinimum)
      .property("maximum", &PhScopeLayerComponent::maximum,
                &PhScopeLayerComponent::setMaximum)
      .property("seconds", &PhScopeLayerComponent::seconds,
                &PhScopeLayerComponent::setSeconds)
      .meta(PhMeta::Min, 0.001)
      .meta(PhMeta::Max, 600)
      .meta(PhMeta::Description,
            "How much time there is across it. Of a bus 1 at most, and best "
            "around 0.02.")
      .property("bus", &PhScopeLayerComponent::bus,
                &PhScopeLayerComponent::setBus)
      .meta(PhMeta::OptionsMethod, "busOptions")
      .meta(PhMeta::Widget, "editableOptions")
      .meta(PhMeta::Description,
            "The wave of a bus of the mix, instead. Master is what reaches the "
            "speakers.")
      .method("busOptions", &PhScopeLayerComponent::busOptions)
      .meta(PhMeta::ReadOnly);
}
