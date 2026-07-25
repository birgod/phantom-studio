#include "PhSequence.hpp"
#include "PhReflection.hpp"
#include <algorithm>

double PhSequenceItem::duration() const {
  const double scale = timeScale > 1e-9 ? timeScale : 1.0;
  return clip.effectiveDuration() / scale;
}

double PhSequenceItem::localTime(double time) const {
  const double scale = timeScale > 1e-9 ? timeScale : 1.0;
  return (time - start) * scale;
}

bool PhSequenceItem::activeAt(double time) const {
  const double dur = duration();
  if (time < start - 1e-9)
    return false;
  return dur <= 0.0 || time <= start + dur + 1e-9;
}

PhSequenceItem &PhSequence::addItem(PhAnimationClip clip, double start,
                                    double timeScale) {
  PhSequenceItem item;
  item.clip = std::move(clip);
  item.start = start;
  item.timeScale = timeScale;
  _items.push_back(std::move(item));
  return _items.back();
}

double PhSequence::effectiveDuration() const {
  if (_duration > 0.0)
    return _duration;
  double end = 0.0;
  for (const auto &item : _items)
    end = std::max(end, item.start + item.duration());
  return end;
}

std::vector<PhSequence::Sample> PhSequence::sampleAll(double time) const {
  std::vector<Sample> out;
  auto upsert = [&](const std::string &path, PhVariant value) {
    for (auto &s : out) {
      if (s.path == path) {
        s.value = std::move(value);
        return;
      }
    }
    out.push_back({path, std::move(value)});
  };

  for (const auto &item : _items) {
    if (!item.activeAt(time))
      continue;
    for (auto &s : item.clip.sampleAll(item.localTime(time)))
      upsert(s.path, s.value);
  }
  return out;
}

PH_REGISTRATION {
  PhType<PhSequenceItem>("PhSequenceItem")
      .module("Phantom.Animation")
      .constructor<>()
      .property(
          "clip", [](const PhSequenceItem &i) { return i.clip; },
          [](PhSequenceItem &i, const PhAnimationClip &c) { i.clip = c; })
      .property(
          "start", [](const PhSequenceItem &i) { return i.start; },
          [](PhSequenceItem &i, double v) { i.start = v; })
      .property(
          "timeScale", [](const PhSequenceItem &i) { return i.timeScale; },
          [](PhSequenceItem &i, double v) { i.timeScale = v; });
}

PH_REGISTRATION {
  PhType<PhSequence>("PhSequence")
      .module("Phantom.Animation")
      .constructor<>()
      .property("items", &PhSequence::getItems, &PhSequence::setItems)
      .property("duration", &PhSequence::duration, &PhSequence::setDuration);
}
