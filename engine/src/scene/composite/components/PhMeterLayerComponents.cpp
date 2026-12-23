#include "scene/composite/components/PhMeterLayerComponents.hpp"

#include "PhEngine.hpp"
#include "audio/device/PhAudioBus.hpp"
#include "audio/device/PhAudioServer.hpp"
#include "reflection/PhReflection.hpp"
#include "render/PhPanelPainter.hpp"
#include "scene/PhSceneMeta.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <deque>
#include <format>
#include <vector>

namespace {

// What the mix that reaches the speakers is called here, where no name at all
// is no bus.
constexpr const char *kMaster = "Master";
constexpr float kQuietest = -60.0f; // dB, the bottom of a meter
constexpr float kFalls = 26.0f;     // dB a second
constexpr double kPeakStays = 1.2;  // seconds

PhAudioServer *mixer() {
  return PhEngine::instance().findSubsystem<PhAudioServer>();
}

std::string busCalled(const std::string &name) {
  return name == kMaster ? std::string() : name;
}

std::string busesThereAre() {
  std::string names = kMaster;
  if (const auto *audio = mixer())
    for (const std::string &name : audio->busNames())
      if (!name.empty() && name != kMaster)
        names += "\n" + name;
  return names;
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
  std::chrono::steady_clock::time_point last = std::chrono::steady_clock::now();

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
  return busesThereAre();
}

bool PhMeterLayerComponent::hasLiveContent() const {
  return !_impl->bus.empty();
}

void PhMeterLayerComponent::onUpdateContent() {
  const auto now = std::chrono::steady_clock::now();
  const double passed =
      std::min(0.5, std::chrono::duration<double>(now - _impl->last).count());
  _impl->last = now;
  if (_impl->bus.empty()) {
    if (_impl->bars.size() != 1 || _impl->bars[0].level != _impl->part()) {
      _impl->bars.assign(1, {_impl->part(), 0.0f, 0.0});
      touch();
    }
  } else {
    const auto *audio = mixer();
    std::vector<float> levels = audio
                                    ? audio->getBusLevels(busCalled(_impl->bus))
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

  // The bus as it is heard, all channels as one.
  std::unique_ptr<PhAudioTap> tap;
  std::string tapped;
  uint64_t layout = 0;
  std::vector<float> wave;
  std::vector<float> read;

  void let() {
    if (tap)
      if (auto *audio = mixer())
        audio->removeTap(tap.get());
    tap.reset();
    wave.clear();
  }

  size_t frames() const {
    return tap ? static_cast<size_t>(std::clamp(
                     std::min(seconds, 1.0) * tap->sampleRate(), 32.0, 96000.0))
               : 0;
  }

  bool listen() {
    auto *audio = mixer();
    if (!audio || bus.empty()) {
      const bool had = tap != nullptr;
      let();
      return had;
    }
    if (!tap || tapped != bus || layout != audio->mixLayoutVersion()) {
      let();
      tapped = bus;
      layout = audio->mixLayoutVersion();
      const std::string name = busCalled(bus);
      tap = std::make_unique<PhAudioTap>(audio->sampleRate(),
                                         std::max(1, audio->busChannels(name)));
      audio->addTap(tap.get(), name);
    }
    const auto width = static_cast<size_t>(tap->channels());
    read.resize(1024 * width);
    bool heard = false;
    for (int turn = 0; turn < 128; ++turn) {
      const int got = tap->read(read.data(), 1024);
      if (got <= 0)
        break;
      heard = true;
      for (int f = 0; f < got; ++f) {
        float sum = 0.0f;
        for (size_t c = 0; c < width; ++c)
          sum += read[static_cast<size_t>(f) * width + c];
        wave.push_back(sum / static_cast<float>(width));
      }
    }
    // Twice what is shown, for a crossing to be looked for.
    if (const size_t most = frames() * 2; wave.size() > most)
      wave.erase(wave.begin(), wave.end() - static_cast<std::ptrdiff_t>(most));
    return heard;
  }
};

PhScopeLayerComponent::PhScopeLayerComponent()
    : _impl(std::make_unique<Impl>()) {}
PhScopeLayerComponent::~PhScopeLayerComponent() { _impl->let(); }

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

#undef PH_METER

const std::string &PhScopeLayerComponent::bus() const { return _impl->bus; }
void PhScopeLayerComponent::setBus(const std::string &bus) {
  if (_impl->bus == bus)
    return;
  _impl->bus = bus;
  touch();
  notifyPropertyChanged("bus");
}
std::string PhScopeLayerComponent::busOptions() const {
  return busesThereAre();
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
  if (_impl->listen())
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
  } else if (const size_t shown =
                 std::min(_impl->frames(), _impl->wave.size() / 2);
             shown > 1) {
    const std::vector<float> &wave = _impl->wave;
    // The last crossing upwards that has all of it still after it.
    size_t from = wave.size() - shown;
    for (size_t i = from; i > 0; --i)
      if (wave[i - 1] < 0.0f && wave[i] >= 0.0f) {
        from = i;
        break;
      }
    // For each column the lowest and the highest, so that nothing is missed.
    const auto columns =
        static_cast<size_t>(std::clamp(size.x() * 0.5f, 16.0f, 1024.0f));
    if (shown <= columns * 2) {
      for (size_t i = 0; i < shown; ++i)
        line.push_back(
            {size.x() * static_cast<float>(i) / static_cast<float>(shown - 1),
             high(wave[from + i])});
    } else {
      for (size_t c = 0; c < columns; ++c) {
        const auto begin = wave.begin() + static_cast<std::ptrdiff_t>(
                                              from + c * shown / columns);
        const auto end = wave.begin() + static_cast<std::ptrdiff_t>(
                                            from + (c + 1) * shown / columns);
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

PH_REGISTRATION {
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
