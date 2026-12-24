#include "scene/composite/components/PhWaveformLayerComponent.hpp"

#include "audio/PhAudioClip.hpp"
#include "reflection/PhReflection.hpp"
#include "render/PhPanelPainter.hpp"
#include "resource/audio/PhAudioClipResource.hpp"
#include "scene/PhControlBoard.hpp"
#include "scene/PhPointerRouting.hpp"
#include "scene/PhSceneMeta.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <format>
#include <future>
#include <utility>
#include <vector>

namespace {

struct Reach {
  float low = 0.0f;
  float high = 0.0f;
};

constexpr int64_t kBlock = 256; // frames
// So many are gone through at once; more, on another thread.
constexpr int64_t kShort = 1 << 18;
constexpr float kNear = 10.0f; // pixels, to an end that is taken

// Of all channels, from one frame to before another.
Reach reachOf(const PhAudioClip &clip, int64_t from, int64_t to) {
  from = std::clamp<int64_t>(from, 0, clip.frameCount());
  to = std::clamp<int64_t>(to, from, clip.frameCount());
  if (from == to)
    return {};
  const float *samples = clip.samples()->data();
  const auto [low, high] = std::minmax_element(samples + from * clip.channels(),
                                               samples + to * clip.channels());
  return {*low, *high};
}

std::vector<Reach> blocksOf(const PhAudioClip &clip) {
  std::vector<Reach> blocks;
  for (int64_t at = 0; at < clip.frameCount(); at += kBlock)
    blocks.push_back(reachOf(clip, at, at + kBlock));
  return blocks;
}

std::string timeText(double seconds) {
  const auto minutes = static_cast<int>(seconds / 60.0);
  return minutes > 0
             ? std::format("{}:{:06.3f}", minutes, seconds - minutes * 60.0)
             : std::format("{:.3f}", seconds);
}

} // namespace

struct PhWaveformLayerComponent::Impl {
  PhRef<PhAudioClipResource> clip;
  double start = 0.0;
  double end = 0.0;
  double position = 0.0;
  double viewStart = 0.0;
  double viewEnd = 0.0;

  std::shared_ptr<const PhAudioClip> shown; // null for none
  std::vector<Reach> blocks;
  bool isReady = false;
  std::future<std::vector<Reach>> coming;

  int finger = -1;
  double anchor = 0.0; // the end that stays
  float from = 0.0f;   // where the press was
  bool moves = false;  // it marks, rather than having only been pressed
  bool dragged = false;

  double duration() const { return shown ? shown->duration() : 0.0; }
  // Two ends as they are meant.
  std::pair<double, double> between(double a, double b) const {
    const double whole = duration();
    if (b <= 0.0)
      b = whole;
    a = std::clamp(a, 0.0, whole);
    b = std::clamp(b, 0.0, whole);
    return {std::min(a, b), std::max(a, b)};
  }
  std::pair<double, double> seen() const {
    const auto [from, to] = between(viewStart, viewEnd);
    return to > from ? std::pair(from, to) : std::pair(0.0, duration());
  }
  double timeAt(float part) const {
    const auto [from, to] = seen();
    return std::lerp(from, to,
                     static_cast<double>(std::clamp(part, 0.0f, 1.0f)));
  }
  float partAt(double time) const {
    const auto [from, to] = seen();
    return to > from ? static_cast<float>((time - from) / (to - from)) : 0.0f;
  }
  bool isPart() const { return start > 0.0 || end > 0.0; }

  Reach reach(int64_t from, int64_t to) const {
    if (to - from < kBlock * 2)
      return reachOf(*shown, from, to);
    Reach all = {1.0e9f, -1.0e9f};
    const auto last = std::min(static_cast<int64_t>(blocks.size()),
                               (to + kBlock - 1) / kBlock);
    for (int64_t i = from / kBlock; i < last; ++i) {
      const Reach &one = blocks[static_cast<size_t>(i)];
      all = {std::min(all.low, one.low), std::max(all.high, one.high)};
    }
    return all.low <= all.high ? all : Reach{};
  }
};

PhWaveformLayerComponent::PhWaveformLayerComponent()
    : _impl(std::make_unique<Impl>()) {}
PhWaveformLayerComponent::~PhWaveformLayerComponent() = default;

PhRef<PhAudioClipResource> PhWaveformLayerComponent::clip() const {
  return _impl->clip.shared();
}
void PhWaveformLayerComponent::setClip(PhRef<PhAudioClipResource> clip) {
  if (_impl->clip.shared() == clip.shared())
    return;
  _impl->clip = clip.shared();
  touch();
  notifyPropertyChanged("clip");
}

double PhWaveformLayerComponent::start() const { return _impl->start; }
double PhWaveformLayerComponent::end() const { return _impl->end; }
double PhWaveformLayerComponent::position() const { return _impl->position; }
double PhWaveformLayerComponent::viewStart() const { return _impl->viewStart; }
double PhWaveformLayerComponent::viewEnd() const { return _impl->viewEnd; }

void PhWaveformLayerComponent::setStart(double seconds) {
  mark(seconds, _impl->end);
}
void PhWaveformLayerComponent::setEnd(double seconds) {
  mark(_impl->start, seconds);
}
void PhWaveformLayerComponent::setViewStart(double seconds) {
  view(seconds, _impl->viewEnd);
}
void PhWaveformLayerComponent::setViewEnd(double seconds) {
  view(_impl->viewStart, seconds);
}
void PhWaveformLayerComponent::setPosition(double seconds) {
  if (!std::isfinite(seconds) || _impl->position == seconds)
    return;
  _impl->position = seconds;
  touch();
  notifyPropertyChanged("position");
}

PhVector2f PhWaveformLayerComponent::marked() const {
  const auto [from, to] = _impl->between(_impl->start, _impl->end);
  return {static_cast<float>(from), static_cast<float>(to)};
}

PhVariant PhWaveformLayerComponent::told() const {
  return PhVariant(std::make_shared<PhVector2f>(marked()));
}

bool PhWaveformLayerComponent::isReady() const { return _impl->isReady; }

bool PhWaveformLayerComponent::hasLiveContent() const {
  const auto resource = _impl->clip.shared();
  return _impl->coming.valid() ||
         (resource && (resource->loadStatus() == PhResourceStatus::Loading ||
                       (resource->isLoaded() && !_impl->shown &&
                        resource->clip()->frameCount() > 0)));
}

// Both at once: whoever hears of one finds the other in its place.
void PhWaveformLayerComponent::mark(double start, double end) {
  if (!std::isfinite(start) || !std::isfinite(end))
    return;
  start = std::max(0.0, start);
  end = std::max(0.0, end);
  const bool other = _impl->start != start, another = _impl->end != end;
  if (!other && !another)
    return;
  const PhVector2f before = marked();
  _impl->start = start;
  _impl->end = end;
  touch();
  if (marked() != before)
    state()->setValue(told());
  if (other)
    notifyPropertyChanged("start");
  if (another)
    notifyPropertyChanged("end");
}

void PhWaveformLayerComponent::view(double start, double end) {
  if (!std::isfinite(start) || !std::isfinite(end))
    return;
  start = std::max(0.0, start);
  end = std::max(0.0, end);
  const bool other = _impl->viewStart != start, another = _impl->viewEnd != end;
  _impl->viewStart = start;
  _impl->viewEnd = end;
  if (other || another)
    touch();
  if (other)
    notifyPropertyChanged("viewStart");
  if (another)
    notifyPropertyChanged("viewEnd");
}

void PhWaveformLayerComponent::onUpdateContent() {
  Impl &d = *_impl;
  const auto resource = d.clip.shared();
  auto clip = resource ? resource->clip() : nullptr;
  if (clip && (!clip->isValid() || clip->frameCount() == 0))
    clip = nullptr;
  if (clip != d.shown) {
    d.shown = std::move(clip);
    d.blocks.clear();
    d.isReady = false;
    d.coming = {};
    if (d.shown && d.shown->frameCount() <= kShort) {
      d.blocks = blocksOf(*d.shown);
      d.isReady = true;
    } else if (d.shown) {
      d.coming = std::async(std::launch::async,
                            [clip = d.shown] { return blocksOf(*clip); });
    }
    // Where it ends is known now. Nobody moved it.
    state()->begin(told());
    touch();
  }
  if (d.coming.valid() &&
      d.coming.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
    d.blocks = d.coming.get();
    d.isReady = true;
    touch();
  }
  PhControlLayerComponent::onUpdateContent();
}

void PhWaveformLayerComponent::pointed(const PhLayerPointer &pointer) {
  using Phase = PhScenePointer::Phase;
  Impl &d = *_impl;
  const double whole = d.duration();
  if (pointer.phase == Phase::Release || pointer.phase == Phase::Cancel) {
    if (d.finger == pointer.pointer)
      d.finger = -1;
    return;
  }
  if (whole <= 0.0)
    return;
  const float wide = std::max(pointer.size.x(), 1.0f);
  const double at = d.timeAt(pointer.at.x() / wide);
  if (pointer.phase == Phase::Scroll) {
    const auto [from, to] = d.seen();
    // No nearer than a few samples.
    const double span = std::clamp(
        (to - from) * std::pow(0.8, static_cast<double>(pointer.scroll.y())),
        std::min(whole, 32.0 / d.shown->sampleRate()), whole);
    // What is under the pointer stays there.
    const double begin =
        std::clamp(at - (at - from) / (to - from) * span -
                       static_cast<double>(pointer.scroll.x()) * span * 0.1,
                   0.0, whole - span);
    if (span >= whole)
      view(0.0, 0.0);
    else
      view(begin, begin + span);
    return;
  }
  if (pointer.phase == Phase::Press) {
    if (d.finger != -1)
      return;
    // One right after a short stroke is no double click with it.
    if (isSecondPress() && !std::exchange(d.dragged, false)) {
      // The whole; and once more, all of it to be seen.
      if (d.isPart())
        mark(0.0, 0.0);
      else
        view(0.0, 0.0);
      return;
    }
    d.finger = pointer.pointer;
    d.from = pointer.at.x();
    d.anchor = at;
    d.moves = false;
    d.dragged = false;
    if (d.isPart()) {
      const auto [from, to] = d.between(d.start, d.end);
      const float first = std::abs(d.partAt(from) * wide - d.from);
      const float last = std::abs(d.partAt(to) * wide - d.from);
      if (std::min(first, last) <= kNear) {
        d.anchor = first < last ? to : from;
        d.moves = true;
      }
    }
    return;
  }
  if (d.finger != pointer.pointer)
    return;
  // A tap marks nothing.
  d.dragged = d.dragged || std::abs(pointer.at.x() - d.from) > 4.0f;
  d.moves = d.moves || d.dragged;
  if (d.moves && at != d.anchor)
    mark(std::min(at, d.anchor), std::max(at, d.anchor));
}

void PhWaveformLayerComponent::onStop() {
  _impl->finger = -1;
  PhControlLayerComponent::onStop();
}

void PhWaveformLayerComponent::paint(PhPanelPainter &painter,
                                     const PhVector2f &size) const {
  const Impl &d = *_impl;
  painter.rect({0.0f, 0.0f, size.x(), size.y()}, background(),
               std::min(6.0f, std::min(size.x(), size.y()) * 0.15f));
  const float middle = size.y() * 0.5f;
  const auto [marksFrom, marksTo] = d.between(d.start, d.end);
  const float from = std::clamp(d.partAt(marksFrom), 0.0f, 1.0f) * size.x();
  const float to = std::clamp(d.partAt(marksTo), 0.0f, 1.0f) * size.x();
  const bool isPart = d.shown && d.isPart();
  if (isPart)
    painter.rect({from, 0.0f, to - from, size.y()},
                 mix(background(), color(), 0.22f));
  painter.line({{0.0f, middle}, {size.x(), middle}}, 1.0f,
               mix(background(), textColor(), 0.15f));

  if (d.shown && d.isReady) {
    const auto [first, last] = d.seen();
    const double rate = d.shown->sampleRate();
    const auto columns =
        static_cast<size_t>(std::clamp(size.x() * 0.5f, 16.0f, 1024.0f));
    const double each = (last - first) * rate / static_cast<double>(columns);
    const auto high = [&](float value) {
      return middle - std::clamp(value, -1.0f, 1.0f) * (middle - 3.0f);
    };
    std::vector<PhVector2f> line;
    bool inside = true;
    const auto draw = [&] {
      if (line.size() > 1)
        painter.line(line, 1.5f,
                     inside ? color() : mix(background(), color(), 0.45f));
    };
    for (size_t c = 0; c < columns; ++c) {
      const double begin = first * rate + static_cast<double>(c) * each;
      const auto frame = static_cast<int64_t>(begin);
      const Reach reach = d.reach(
          frame, std::max(frame + 1, static_cast<int64_t>(begin + each)));
      const float x = (static_cast<float>(c) + 0.5f) * size.x() /
                      static_cast<float>(columns);
      const bool now = !isPart || (x >= from && x <= to);
      if (now != inside) {
        draw();
        // From where the other one ended: no gap between them.
        if (!line.empty())
          line.erase(line.begin(), line.end() - 1);
        inside = now;
      }
      line.push_back({x, high(reach.low)});
      if (reach.high > reach.low)
        line.push_back({x, high(reach.high)});
    }
    draw();
  }

  if (isPart)
    for (const double end : {marksFrom, marksTo})
      if (const float part = d.partAt(end); part >= 0.0f && part <= 1.0f)
        painter.line({{part * size.x(), 0.0f}, {part * size.x(), size.y()}},
                     2.0f, color());
  if (const float part = d.partAt(d.position);
      d.shown && d.position > 0.0 && part >= 0.0f && part <= 1.0f)
    painter.line({{part * size.x(), 0.0f}, {part * size.x(), size.y()}}, 2.0f,
                 textColor());

  const float height = textSize() > 0.0f
                           ? textSize()
                           : std::clamp(size.y() * 0.12f, 9.0f, 18.0f);
  const PhRectf line{8.0f, 4.0f, size.x() - 16.0f, height * 1.5f};
  painter.text(label(), line, height, textColor(), PhTextAlign::Left);
  if (d.shown)
    painter.text(isPart ? timeText(marksFrom) + " - " + timeText(marksTo)
                        : timeText(d.duration()),
                 line, height, mix(background(), textColor(), 0.7f),
                 PhTextAlign::Right);
}

PH_REGISTRATION {
  using Wave = PhWaveformLayerComponent;
  PhType<Wave>("WaveformLayerComponent")
      .module("SceneComposite")
      .constructor<>()
      .base<PhControlLayerComponent>()
      .typeMeta(PhMeta::NodePreset, "Waveform")
      .typeMeta(PhMeta::PresetCategory, "Control")
      .property("clip", &Wave::clip, &Wave::setClip)
      .property("start", &Wave::start, &Wave::setStart)
      .meta(PhMeta::Unit, "s")
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Description,
            "Where what is marked begins. Link the loopStart of a Clip Player "
            "to it.")
      .property("end", &Wave::end, &Wave::setEnd)
      .meta(PhMeta::Unit, "s")
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Description,
            "Where it ends; 0 is the end of the clip. Link loopEnd to it.")
      .property("position", &Wave::position, &Wave::setPosition)
      .meta(PhMeta::Unit, "s")
      .meta(PhMeta::Transient)
      .meta(PhMeta::Description,
            "Where the clip is being played: a line there. Link it to the "
            "position of what plays it.")
      .property("viewStart", &Wave::viewStart, &Wave::setViewStart)
      .meta(PhMeta::Unit, "s")
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Description, "What is seen of it, from here on.")
      .property("viewEnd", &Wave::viewEnd, &Wave::setViewEnd)
      .meta(PhMeta::Unit, "s")
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Description, "And to here; 0 is the end of the clip.");
}
