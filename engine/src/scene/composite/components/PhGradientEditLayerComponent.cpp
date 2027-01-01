#include "scene/composite/components/PhGradientEditLayerComponent.hpp"

#include "PhEngine.hpp"
#include "command/PhCommandServer.hpp"
#include "command/property/PhSetPropertyCommand.hpp"
#include "core/PhGradient.hpp"
#include "gpu/PhGpuCommandBuffer.hpp"
#include "math/PhMatrix.hpp"
#include "reflection/PhReflection.hpp"
#include "render/PhPrimitiveBatch.hpp"
#include "scene/PhSceneMeta.hpp"
#include "scene/composite/PhLayer.hpp"
#include "scene/composite/PhSceneComposite.hpp"
#include "scene/composite/components/PhShapeLayerComponent.hpp"
#include "scene/composite/components/PhShapePartLayerComponents.hpp"
#include "scene/composite/components/PhTextLayerComponent.hpp"
#include "scene/composite/components/PhTextOutlineLayerComponent.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>
#include <optional>
#include <ranges>
#include <string>
#include <utility>
#include <variant>
#include <vector>

static constexpr float kHandleHitPx = 9.0f;
static constexpr float kWayHitPx = 6.0f;
static constexpr float kDragDeadZonePx = 3.0f;
static constexpr float kSnapPx = 10.0f; // as the base has it for other lines
// The focus is usually in the middle, where the start is: it is shown at least
// this far from there, so that both can be taken hold of.
static constexpr float kFocusApartPx = 18.0f;
static constexpr float kFocusSnapPx = 8.0f;
static constexpr float kAngleStep = std::numbers::pi_v<float> / 12.0f;
static constexpr int kRimPieces = 96;
// The colours are this far beside the way, clear of its ends, and those of an
// angular one this far off the place where it ends and begins anew.
static constexpr float kStopApartPx = 20.0f;
static constexpr float kSeamPx = 8.0f;
static constexpr float kStopSnapPx = 5.0f; // onto another one
static constexpr float kStopStep = 0.05f;
static constexpr size_t kLeastStops = 2; // else it is no gradient

static constexpr float kWayPx = 1.5f;
static constexpr float kRimPx = 1.0f;
static constexpr float kEndPx = 12.0f;
static constexpr float kSidePx = 9.0f;
static constexpr float kStopPx = 12.0f;
static constexpr float kHaloPx = 2.0f; // around everything, on each side

static const PhColor kLineColor{1.0f, 1.0f, 1.0f, 1.0f};
static const PhColor kHotColor{1.0f, 0.9f, 0.2f, 1.0f};
static const PhColor kChosenColor{0.25f, 0.65f, 1.0f, 1.0f};
static const PhColor kHaloColor{0.0f, 0.0f, 0.0f, 0.5f};
static const PhColor kOtherColor{1.0f, 1.0f, 1.0f, 0.5f};
static const PhColor kOtherHaloColor{0.0f, 0.0f, 0.0f, 0.25f};

namespace {

using Fill = PhShapeLayerComponent::Fill;
using Handle = PhGradientEditLayerComponent::Handle;

// The line around the letters of a text, as one of a shape would be.
struct TextOutline {
  PhTextLayerComponent *text;

  bool operator==(const TextOutline &) const = default;
  const TextOutline *operator->() const { return this; }
  operator PhLayerComponent *() const { return text; }

  bool isGradientRound() const { return text->isOutlineGradientRound(); }
  bool hasGradientEnds() const { return text->hasOutlineGradientEnds(); }
  PhGradient lineGradient() const { return text->outlineGradient(); }
  void setLineGradient(const PhGradient &gradient) const {
    text->setOutlineGradient(gradient);
  }
  PhVector2f gradientStart() const { return text->outlineGradientStart(); }
  void setGradientStart(const PhVector2f &at) const {
    text->setOutlineGradientStart(at);
  }
  PhVector2f gradientEnd() const { return text->outlineGradientEnd(); }
  void setGradientEnd(const PhVector2f &at) const {
    text->setOutlineGradientEnd(at);
  }
  PhVector2f gradientFocus() const { return text->outlineGradientFocus(); }
  void setGradientFocus(const PhVector2f &at) const {
    text->setOutlineGradientFocus(at);
  }
  float gradientAspect() const { return text->outlineGradientAspect(); }
  void setGradientAspect(float aspect) const {
    text->setOutlineGradientAspect(aspect);
  }
  PhTextLayerComponent::GradientOver gradientOver() const {
    return text->outlineGradientOver();
  }
};

// What has a gradient.
using Source =
    std::variant<PhShapeLayerComponent *, PhShapeFillLayerComponent *,
                 PhShapeLineLayerComponent *, PhTextLayerComponent *,
                 TextOutline, PhTextOutlineLayerComponent *>;

PhLayerComponent *componentOf(const Source &source) {
  return std::visit(
      [](const auto &of) { return static_cast<PhLayerComponent *>(of); },
      source);
}
bool isOutline(const Source &source) {
  return std::holds_alternative<TextOutline>(source);
}
bool hasLine(const Source &source) {
  return std::visit(
      [](const auto &of) { return requires { of->lineGradient(); }; }, source);
}
// Another one for each of the two that a text has.
std::string idOf(const Source &source) {
  return componentOf(source)->id() + (isOutline(source) ? " outline" : "");
}

PhVector2f product(const PhVector2f &a, const PhVector2f &b) {
  return {a.x() * b.x(), a.y() * b.y()};
}
PhVector2f leftOf(const PhVector2f &way) { return {-way.y(), way.x()}; }

// What the places of a gradient are on: the layer, or a line or a letter of it,
// and how large what it is made for is in pixels.
struct Frame {
  PhRectf on{0.0f, 0.0f, 1.0f, 1.0f};
  PhVector2f size;

  static Frame of(const Source &source, const PhLayer &layer) {
    Frame frame{.size = layer.size()};
    std::visit(
        [&](const auto &it) {
          if constexpr (requires { it->gradientOver(); })
            if (const auto *text =
                    layer.getEnabledComponent<PhTextLayerComponent>())
              if (const auto part = text->gradientPart(it->gradientOver()))
                frame = {part->on, part->size};
        },
        source);
    return frame;
  }
  PhVector2f toLayer(const PhVector2f &place) const {
    return on.position + product(place, on.size);
  }
  PhVector2f fromLayer(const PhVector2f &local) const {
    return {(local.x() - on.x()) / on.width(),
            (local.y() - on.y()) / on.height()};
  }
};

// Where a gradient is, as its properties have it.
struct Places {
  PhVector2f start{0.0f, 0.0f}, end{1.0f, 0.0f}, focus{0.0f, 0.0f};
  float aspect = 1.0f;

  static Places of(const Source &source) {
    return std::visit(
        [](const auto &it) {
          return Places{it->gradientStart(), it->gradientEnd(),
                        it->gradientFocus(), it->gradientAspect()};
        },
        source);
  }
  void applyTo(const Source &source) const {
    std::visit(
        [this](const auto &it) {
          it->setGradientStart(start);
          it->setGradientEnd(end);
          it->setGradientFocus(focus);
          it->setGradientAspect(aspect);
        },
        source);
  }

  // From its start to its end, in pixels of a frame of that size.
  PhVector2f way(const PhVector2f &size) const {
    return product(PhVector2f(end - start), size);
  }
  // A place in the gradient, 1 being its end and 1 to the left as far as it
  // reaches there, as one of its frame.
  PhVector2f inFrame(const PhVector2f &place, const PhVector2f &size) const {
    const PhVector2f along = way(size);
    const PhVector2f pixels(along * place.x() +
                            leftOf(along) * (aspect * place.y()));
    return start + PhVector2f(pixels.x() / size.x(), pixels.y() / size.y());
  }
  // The other way round. The middle for a gradient that goes nowhere.
  PhVector2f inGradient(const PhVector2f &place, const PhVector2f &size) const {
    const PhVector2f along = way(size);
    const float square = along.squaredNorm();
    if (!(square > 0.0f))
      return {0.0f, 0.0f};
    const PhVector2f pixels = product(PhVector2f(place - start), size);
    return {pixels.dot(along) / square,
            pixels.dot(leftOf(along)) / (square * aspect)};
  }
};

// A gradient as it is drawn: where, and in which colours.
struct Look {
  Places places;
  PhGradient colors;

  static Look of(const Source &source) {
    return {Places::of(source),
            std::visit(
                [](const auto &it) {
                  if constexpr (requires { it->lineGradient(); })
                    return it->lineGradient();
                  else
                    return it->fillGradient();
                },
                source)};
  }
  void applyTo(const Source &source) const {
    places.applyTo(source);
    std::visit(
        [this](const auto &it) {
          if constexpr (requires { it->lineGradient(); })
            it->setLineGradient(colors);
          else
            it->setFillGradient(colors);
        },
        source);
  }
};

// Those stops, with one of them elsewhere, and which it is then. It goes past
// another one only once it is past its place: two at one place are a hard edge.
std::pair<PhGradient, int> movedStop(const PhGradient &from, int which,
                                     float position) {
  std::vector<PhGradientStop> stops = from.stops();
  PhGradientStop stop = stops[static_cast<size_t>(which)];
  if (position == stop.position)
    return {from, which};
  stops.erase(stops.begin() + which);
  const bool back = position < stop.position;
  stop.position = position;
  const auto at = back ? std::ranges::upper_bound(stops, position, {},
                                                  &PhGradientStop::position)
                       : std::ranges::lower_bound(stops, position, {},
                                                  &PhGradientStop::position);
  const int index = static_cast<int>(at - stops.begin());
  stops.insert(at, stop);
  return {PhGradient(std::move(stops)), index};
}

float distanceToLine(const PhVector2f &p, const PhVector2f &a,
                     const PhVector2f &b) {
  const PhVector2f ab(b - a);
  const float square = ab.squaredNorm();
  const float at =
      square > 0.0f ? std::clamp(PhVector2f(p - a).dot(ab) / square, 0.0f, 1.0f)
                    : 0.0f;
  return PhVector2f(a + ab * at - p).norm();
}

bool isAngular(const Source &source) {
  return std::visit(
      [](const auto &of) {
        return of->isGradientRound() && !of->hasGradientEnds();
      },
      source);
}

PhColor opaque(PhColor color) {
  color.a = 1.0f;
  return color;
}

} // namespace

struct PhGradientEditLayerComponent::Impl {
  struct Hit {
    Handle handle = Handle::None;
    int stop = -1; // of the colours

    bool operator==(const Hit &) const = default;
  };
  // Something of the gradient that a component has.
  struct Taken {
    std::string id;
    Hit hit;
  };

  PhPrimitiveBatch batch;
  std::string activeId; // none of the node's: the one in front
  Taken hot;

  Handle drag = Handle::None;
  bool dragMoved = false;
  bool takenUp = false; // by the press, and so not one to click away from
  PhVector2f pressViewport{0.0f, 0.0f};
  PhVector2f pressLocal{0.0f, 0.0f};
  PhVector2f grip{0.0f, 0.0f}; // from the mouse to the handle
  Look before;

  int chosen = -1; // of the colours of the active one
  // The colour that is dragged: which of those it was, or was made among, and
  // where the mouse has taken it, past the ends too.
  PhGradient dragStops;
  int dragStop = -1;
  float mouseAlong = 0.0f;
  float dragAlong = 0.0f;

  // The gradients that the last two presses were on: a click may have gone on
  // to another one before it turned out to be the first of two.
  std::string pressedId, pressedBeforeId;

  struct ColorRequest {
    std::string id;
    PhGradientStop stop;
  };
  std::optional<ColorRequest> asked; // not taken yet
  std::optional<ColorRequest> open;

  void letGo() {
    drag = Handle::None;
    dragMoved = false;
    takenUp = false;
    dragStop = -1;
  }
  void activate(const std::string &id) {
    if (activeId != id)
      chosen = -1;
    activeId = id;
  }

  // The gradients of a node, the one in front first.
  static std::vector<Source> sourcesOf(const PhLayer *node) {
    std::vector<Source> sources;
    if (!node ||
        !(node->getEnabledComponent<PhShapeLayerComponent>() ||
          node->getEnabledComponent<PhTextLayerComponent>()) ||
        !(node->size().x() > 0.0f) || !(node->size().y() > 0.0f))
      return sources;
    const auto take = [&](auto *of) {
      if (of && of->isEnabled() && of->hasGradient())
        sources.push_back(of);
      return of != nullptr;
    };
    const auto takeText = [&](PhTextLayerComponent *text) {
      if (!text)
        return;
      for (auto *around : std::views::reverse(
               node->getComponents<PhTextOutlineLayerComponent>()))
        take(around);
      const bool hasLine =
          text->isEnabled() && text->hasOutline() && text->hasOutlineGradient();
      if (hasLine && text->outlineBehind())
        sources.push_back(TextOutline{text});
      take(text);
      if (hasLine && !text->outlineBehind())
        sources.push_back(TextOutline{text});
    };
    for (PhLayerComponent *component : node->allComponents()) {
      take(dynamic_cast<PhShapeLayerComponent *>(component)) ||
          take(dynamic_cast<PhShapeFillLayerComponent *>(component)) ||
          take(dynamic_cast<PhShapeLineLayerComponent *>(component));
      takeText(dynamic_cast<PhTextLayerComponent *>(component));
    }
    std::ranges::reverse(sources);
    return sources;
  }
  std::optional<Source> active(const PhLayer *node) const {
    const std::vector<Source> sources = sourcesOf(node);
    for (const Source &source : sources)
      if (idOf(source) == activeId)
        return source;
    return sources.empty() ? std::nullopt : std::optional(sources.front());
  }

  static std::vector<Handle> handlesOf(const Source &source) {
    return std::visit(
        [](const auto &of) {
          std::vector<Handle> handles{Handle::Start};
          if (of->isGradientRound() && of->hasGradientEnds())
            handles.push_back(Handle::Focus);
          if (of->isGradientRound())
            handles.push_back(Handle::Aspect);
          handles.push_back(Handle::End);
          return handles;
        },
        source);
  }

  // Where a handle is seen, in the node's local frame.
  PhVector2f place(const PhGradientEditLayerComponent &tool,
                   const Source &source, Handle handle) const;
  // How far along the gradient the mouse is, which may be past its ends: along
  // its way, or as a clock goes around an angular one.
  static float along(const PhGradientEditLayerComponent &tool,
                     const Source &source, const PhVector2f &local);
  // Where a colour is seen beside the gradient and, if asked for, the place
  // that it is of. Both in the viewport.
  static PhVector2f stopPlace(const PhGradientEditLayerComponent &tool,
                              const Source &source, float position,
                              PhVector2f *of = nullptr);
  // How long it is there.
  static float pixelsAlong(const PhGradientEditLayerComponent &tool,
                           const Source &source);
  // The rim of a round one in the viewport.
  static std::vector<PhVector2f> rimOf(const PhGradientEditLayerComponent &tool,
                                       const Source &source);
  static float distanceToRim(const PhGradientEditLayerComponent &tool,
                             const Source &source, const PhVector2f &mouse);

  // What of the gradient is under the mouse: a handle or a colour, the nearest
  // one, or the way. One that is not the active has its ends only.
  Hit hit(const PhGradientEditLayerComponent &tool, const Source &source,
          bool isActive, const PhVector2f &mouse) const;
  Taken hitAny(const PhGradientEditLayerComponent &tool,
               const PhVector2f &mouse) const;
  // Onto the edges and the middles of what it is on, or what else there is.
  PhVector2f snapped(const PhGradientEditLayerComponent &tool,
                     const Frame &frame, const PhVector2f &place,
                     bool disableSnap) const;

  // What was done to a gradient, as one step to undo.
  static void commit(const Source &source, const Look &was);
};

float PhGradientEditLayerComponent::Impl::along(
    const PhGradientEditLayerComponent &tool, const Source &source,
    const PhVector2f &local) {
  const Frame frame = Frame::of(source, *tool.layer());
  const PhVector2f at =
      Places::of(source).inGradient(frame.fromLayer(local), frame.size);
  if (!isAngular(source))
    return at.x();
  const float turns =
      std::atan2(-at.y(), at.x()) / (2.0f * std::numbers::pi_v<float>);
  return turns < 0.0f ? turns + 1.0f : turns;
}

float PhGradientEditLayerComponent::Impl::pixelsAlong(
    const PhGradientEditLayerComponent &tool, const Source &source) {
  const Places places = Places::of(source);
  const Frame frame = Frame::of(source, *tool.layer());
  const float radius =
      PhVector2f(tool.localToViewport(frame.toLayer(places.end)) -
                 tool.localToViewport(frame.toLayer(places.start)))
          .norm();
  return isAngular(source) ? radius * 2.0f * std::numbers::pi_v<float> : radius;
}

PhVector2f PhGradientEditLayerComponent::Impl::stopPlace(
    const PhGradientEditLayerComponent &tool, const Source &source,
    float position, PhVector2f *of) {
  const Places places = Places::of(source);
  const Frame frame = Frame::of(source, *tool.layer());
  const auto seen = [&](const PhVector2f &inGradient) {
    return tool.localToViewport(
        frame.toLayer(places.inFrame(inGradient, frame.size)));
  };
  PhVector2f at, out;
  if (isAngular(source)) {
    // Its first and its last colour are at one place: each on its side of it.
    const float off =
        std::min(kSeamPx / std::max(pixelsAlong(tool, source), 1.0f), 0.25f);
    const float angle = -2.0f * std::numbers::pi_v<float> *
                        std::clamp(position, off, 1.0f - off);
    at = seen({std::cos(angle), std::sin(angle)});
    out = at - seen({0.0f, 0.0f});
  } else {
    at = seen({position, 0.0f});
    out = seen({position, -1.0f}) - at; // away from the handle at the side
  }
  if (of)
    *of = at;
  const float has = out.norm();
  return at + (has > 0.0f ? PhVector2f(out * (kStopApartPx / has))
                          : PhVector2f(0.0f, kStopApartPx));
}

std::vector<PhVector2f> PhGradientEditLayerComponent::Impl::rimOf(
    const PhGradientEditLayerComponent &tool, const Source &source) {
  const Places places = Places::of(source);
  const Frame frame = Frame::of(source, *tool.layer());
  std::vector<PhVector2f> rim;
  for (int i = 0; i < kRimPieces; ++i) {
    const float angle = 2.0f * std::numbers::pi_v<float> *
                        static_cast<float>(i) / static_cast<float>(kRimPieces);
    rim.push_back(tool.localToViewport(frame.toLayer(
        places.inFrame({std::cos(angle), std::sin(angle)}, frame.size))));
  }
  return rim;
}

float PhGradientEditLayerComponent::Impl::distanceToRim(
    const PhGradientEditLayerComponent &tool, const Source &source,
    const PhVector2f &mouse) {
  const std::vector<PhVector2f> rim = rimOf(tool, source);
  float nearest = distanceToLine(mouse, rim.back(), rim.front());
  for (size_t i = 1; i < rim.size(); ++i)
    nearest = std::min(nearest, distanceToLine(mouse, rim[i - 1], rim[i]));
  return nearest;
}

PhVector2f PhGradientEditLayerComponent::Impl::place(
    const PhGradientEditLayerComponent &tool, const Source &source,
    Handle handle) const {
  const Places places = Places::of(source);
  const Frame frame = Frame::of(source, *tool.layer());
  const PhVector2f start = frame.toLayer(places.start),
                   end = frame.toLayer(places.end);
  switch (handle) {
  case Handle::End:
    return end;
  case Handle::Aspect:
    return frame.toLayer(places.inFrame({0.0f, 1.0f}, frame.size));
  case Handle::Focus: {
    const PhVector2f focus =
        frame.toLayer(places.inFrame(places.focus, frame.size));
    if (drag == Handle::Focus && dragMoved)
      return focus;
    const PhVector2f middle = tool.localToViewport(start);
    PhVector2f out(tool.localToViewport(focus) - middle);
    const float off = out.norm();
    if (off >= kFocusApartPx)
      return focus;
    // In the middle there is no way to it: opposite of the end then.
    if (off < 0.5f)
      out = middle - tool.localToViewport(end);
    const float has = out.norm();
    out = has > 0.0f ? PhVector2f(out * (kFocusApartPx / has))
                     : PhVector2f(-kFocusApartPx, 0.0f);
    const PhVector2f at(middle + out);
    return tool.viewportToLocal(at.x(), at.y());
  }
  default:
    return start;
  }
}

PhGradientEditLayerComponent::Impl::Hit PhGradientEditLayerComponent::Impl::hit(
    const PhGradientEditLayerComponent &tool, const Source &source,
    bool isActive, const PhVector2f &mouse) const {
  Hit best;
  float nearest = kHandleHitPx;
  for (const Handle handle : handlesOf(source)) {
    if (!isActive && handle != Handle::Start && handle != Handle::End)
      continue;
    const float off =
        PhVector2f(tool.localToViewport(place(tool, source, handle)) - mouse)
            .norm();
    if (off <= nearest) {
      nearest = off;
      best = {handle};
    }
  }
  const Look look = Look::of(source);
  if (isActive) {
    const auto &stops = look.colors.stops();
    for (int i = 0; i < static_cast<int>(stops.size()); ++i) {
      const float position = stops[static_cast<size_t>(i)].position;
      const float off =
          PhVector2f(stopPlace(tool, source, position) - mouse).norm();
      // Of those at one place, the one that is chosen.
      if (off < nearest || (off == nearest && i == chosen)) {
        nearest = off;
        best = {Handle::Stop, i};
      }
    }
  }
  if (best.handle != Handle::None)
    return best;
  const bool onWay =
      distanceToLine(mouse,
                     tool.localToViewport(place(tool, source, Handle::Start)),
                     tool.localToViewport(place(tool, source, Handle::End))) <=
          kWayHitPx ||
      (isActive && isAngular(source) &&
       distanceToRim(tool, source, mouse) <= kWayHitPx);
  return {onWay ? Handle::Way : Handle::None};
}

PhGradientEditLayerComponent::Impl::Taken
PhGradientEditLayerComponent::Impl::hitAny(
    const PhGradientEditLayerComponent &tool, const PhVector2f &mouse) const {
  const std::optional<Source> first = active(tool.layer());
  if (!first)
    return {};
  // The one with the handles before those that lie over it.
  if (const Hit on = hit(tool, *first, true, mouse); on.handle != Handle::None)
    return {idOf(*first), on};
  for (const Source &source : sourcesOf(tool.layer()))
    if (source != *first)
      if (const Hit on = hit(tool, source, false, mouse);
          on.handle != Handle::None)
        return {idOf(source), on};
  return {};
}

PhVector2f PhGradientEditLayerComponent::Impl::snapped(
    const PhGradientEditLayerComponent &tool, const Frame &frame,
    const PhVector2f &place, bool disableSnap) const {
  auto *scene = dynamic_cast<PhSceneComposite *>(tool.layer()->scene());
  if (disableSnap || !scene || !scene->isSnapEnabled())
    return place;
  PhVector2f at =
      frame.fromLayer(tool.snapLocalToLines(frame.toLayer(place), false));
  const auto seen = [&](const PhVector2f &there) {
    return tool.localToViewport(frame.toLayer(there));
  };
  const PhVector2f origin = seen({0.0f, 0.0f});
  for (int axis = 0; axis < 2; ++axis) {
    PhVector2f unit(0.0f, 0.0f);
    unit[axis] = 1.0f;
    const float pixels = PhVector2f(seen(unit) - origin).norm();
    float nearest = kSnapPx;
    for (const float line : {0.0f, 0.5f, 1.0f})
      if (const float off = std::abs(place[axis] - line) * pixels;
          off < nearest) {
        nearest = off;
        at[axis] = line;
      }
  }
  return at;
}

PhGradientEditLayerComponent::PhGradientEditLayerComponent()
    : _impl(std::make_unique<Impl>()) {
  setFlag(PhComponentFlag::EditorOnly);
}
PhGradientEditLayerComponent::~PhGradientEditLayerComponent() = default;

bool PhGradientEditLayerComponent::hasTarget() const {
  return _impl->active(layer()).has_value();
}

bool PhGradientEditLayerComponent::isDragging() const {
  return _impl->drag != Handle::None;
}

size_t PhGradientEditLayerComponent::highlighted() const {
  const auto &[id, hit] = _impl->hot;
  if (id.empty())
    return 0;
  return std::hash<std::string>{}(id) + static_cast<size_t>(hit.handle) * 1000 +
         static_cast<size_t>(hit.stop + 1);
}

PhCursorShape PhGradientEditLayerComponent::desiredCursor() const {
  return isDragging() || _impl->hot.hit.handle != Handle::None
             ? PhCursorShape::Move
             : PhCursorShape::Default;
}

PhLayerComponent *PhGradientEditLayerComponent::edited() const {
  const std::optional<Source> source = _impl->active(layer());
  return source ? componentOf(*source) : nullptr;
}

bool PhGradientEditLayerComponent::handleAt(Handle handle,
                                            PhVector2f &local) const {
  const std::optional<Source> source = _impl->active(layer());
  if (!source)
    return false;
  const std::vector<Handle> handles = Impl::handlesOf(*source);
  if (std::ranges::find(handles, handle) == handles.end())
    return false;
  local = _impl->place(*this, *source, handle);
  return true;
}

bool PhGradientEditLayerComponent::stopAt(int stop, PhVector2f &local) const {
  const std::optional<Source> source = _impl->active(layer());
  if (!source)
    return false;
  const PhGradient colors = Look::of(*source).colors;
  if (stop < 0 || static_cast<size_t>(stop) >= colors.stops().size())
    return false;
  const PhVector2f at = Impl::stopPlace(
      *this, *source, colors.stops()[static_cast<size_t>(stop)].position);
  local = viewportToLocal(at.x(), at.y());
  return true;
}

int PhGradientEditLayerComponent::selectedStop() const {
  const std::optional<Source> source = _impl->active(layer());
  // An undo may have taken it away.
  return source && idOf(*source) == _impl->activeId &&
                 _impl->chosen <
                     static_cast<int>(Look::of(*source).colors.stops().size())
             ? _impl->chosen
             : -1;
}

bool PhGradientEditLayerComponent::hasSelection() const {
  return selectedStop() >= 0;
}

std::vector<PhVector2f> PhGradientEditLayerComponent::controlPoints() const {
  std::vector<PhVector2f> points;
  if (const std::optional<Source> source = _impl->active(layer()))
    for (const Handle handle : Impl::handlesOf(*source))
      points.push_back(_impl->place(*this, *source, handle));
  return points;
}

void PhGradientEditLayerComponent::onStop() { _impl->batch.invalidate(); }

void PhGradientEditLayerComponent::onOwnerChanged() {
  _impl->letGo();
  _impl->hot = {};
  _impl->chosen = -1;
  _impl->asked.reset();
}

// ---------------------------------------------------------------------------
// Events
// ---------------------------------------------------------------------------
bool PhGradientEditLayerComponent::onMouseButton(const PhMouseButtonEvent &e) {
  if (e.button != PhMouseButtonEvent::Button::Left)
    return false;
  auto &d = *_impl;
  const PhVector2f mouse(e.x, e.y);

  if (e.action == PhMouseButtonEvent::Action::Press) {
    const Impl::Taken taken = d.hitAny(*this, mouse);
    d.hot = taken;
    d.chosen = taken.hit.stop;
    d.pressedBeforeId = std::exchange(d.pressedId, taken.id);
    if (taken.hit.handle == Handle::None)
      return false;
    d.takenUp = idOf(*d.active(layer())) != taken.id;
    d.activeId = taken.id;
    const Source source = *d.active(layer());
    d.drag = taken.hit.handle;
    d.dragMoved = false;
    d.pressViewport = mouse;
    d.pressLocal = viewportToLocal(e.x, e.y);
    d.grip = d.place(*this, source, taken.hit.handle) - d.pressLocal;
    d.before = Look::of(source);
    if (d.drag == Handle::Stop) {
      d.dragStops = d.before.colors;
      d.dragStop = taken.hit.stop;
      d.mouseAlong = Impl::along(*this, source, d.pressLocal);
      d.dragAlong =
          d.dragStops.stops()[static_cast<size_t>(d.dragStop)].position;
    }
    return true;
  }

  if (e.action != PhMouseButtonEvent::Action::Release || !isDragging())
    return false;
  const bool click = !d.dragMoved && !d.takenUp && d.drag != Handle::Stop;
  finish();
  if (!click)
    return true;
  // A click where another gradient lies under this one goes on to that.
  const std::vector<Source> sources = Impl::sourcesOf(layer());
  const auto at = std::ranges::find(sources, d.activeId,
                                    [](const Source &of) { return idOf(of); });
  if (at == sources.end())
    return true;
  const auto first = static_cast<size_t>(at - sources.begin());
  for (size_t i = 1; i < sources.size(); ++i) {
    const Source &next = sources[(first + i) % sources.size()];
    if (d.hit(*this, next, false, mouse).handle == Handle::None)
      continue;
    d.activate(idOf(next));
    break;
  }
  return true;
}

bool PhGradientEditLayerComponent::onDoubleClick(
    const PhVector2f &viewportMouse) {
  auto &d = *_impl;
  // The press of the second click is no drag of its own.
  d.letGo();
  if (!d.pressedBeforeId.empty())
    d.activate(d.pressedBeforeId);
  const std::optional<Source> source = d.active(layer());
  if (!source || idOf(*source) != d.activeId)
    return false;
  const Impl::Hit on = d.hit(*this, *source, true, viewportMouse);
  d.hot = {d.activeId, on};
  const Look look = Look::of(*source);
  if (on.handle == Handle::Stop) {
    d.chosen = on.stop;
    d.asked = {d.activeId, look.colors.stops()[static_cast<size_t>(on.stop)]};
    return true;
  }
  // The colours of an angular one are around it, and not along its way.
  if (on.handle != Handle::Way ||
      (isAngular(*source) &&
       Impl::distanceToRim(*this, *source, viewportMouse) > kWayHitPx))
    return false;

  // In the colour that is there already, and dragged on while it is held.
  const PhVector2f local =
      viewportToLocal(viewportMouse.x(), viewportMouse.y());
  const float at = std::clamp(Impl::along(*this, *source, local), 0.0f, 1.0f);
  std::vector<PhGradientStop> stops = look.colors.stops();
  const auto place =
      std::ranges::upper_bound(stops, at, {}, &PhGradientStop::position);
  d.chosen = static_cast<int>(place - stops.begin());
  stops.insert(place, {at, look.colors.color(at)});
  d.before = look;
  d.dragStops = PhGradient(std::move(stops));
  Look{look.places, d.dragStops}.applyTo(*source);
  d.drag = Handle::Stop;
  d.dragStop = d.chosen;
  d.pressViewport = viewportMouse;
  d.mouseAlong = d.dragAlong = at;
  d.hot = {d.activeId, {Handle::Stop, d.chosen}};
  return true;
}

void PhGradientEditLayerComponent::removeSelection() {
  auto &d = *_impl;
  const int chosen = selectedStop();
  if (chosen < 0 || isDragging())
    return;
  const Source source = *d.active(layer());
  const Look before = Look::of(source);
  std::vector<PhGradientStop> stops = before.colors.stops();
  if (stops.size() <= kLeastStops)
    return;
  stops.erase(stops.begin() + chosen);
  d.chosen = std::min(chosen, static_cast<int>(stops.size()) - 1);
  d.hot = {};
  Look{before.places, PhGradient(std::move(stops))}.applyTo(source);
  Impl::commit(source, before);
}

std::optional<PhColor> PhGradientEditLayerComponent::takeColorRequest() {
  auto &d = *_impl;
  if (!d.asked)
    return std::nullopt;
  d.open = std::exchange(d.asked, std::nullopt);
  return d.open->stop.color;
}

void PhGradientEditLayerComponent::answerColorRequest(const PhColor &color) {
  auto &d = *_impl;
  const auto request = std::exchange(d.open, std::nullopt);
  if (!request || isDragging())
    return;
  for (const Source &source : Impl::sourcesOf(layer())) {
    if (idOf(source) != request->id)
      continue;
    const Look before = Look::of(source);
    std::vector<PhGradientStop> stops = before.colors.stops();
    const auto at = std::ranges::find(stops, request->stop);
    if (at == stops.end())
      return;
    at->color = color;
    Look{before.places, PhGradient(std::move(stops))}.applyTo(source);
    Impl::commit(source, before);
    return;
  }
}

void PhGradientEditLayerComponent::leave() {
  if (!isDragging())
    _impl->hot = {};
}

void PhGradientEditLayerComponent::finish() {
  auto &d = *_impl;
  const std::optional<Source> source = d.active(layer());
  // A colour may also have been made by the two clicks that began it.
  const bool dragged = isDragging();
  d.letGo();
  // Another one is there to be edited once the one that was dragged is gone.
  if (dragged && source && idOf(*source) == d.activeId)
    Impl::commit(*source, d.before);
}

void PhGradientEditLayerComponent::Impl::commit(const Source &source,
                                                const Look &was) {
  auto *cs = PhEngine::instance().findSubsystem<PhCommandServer>();
  if (!cs)
    return; // nothing to record it in: the drag simply stands

  // Back to what it was, so the commands carry the whole change and
  // undo returns to it.
  const Look now = Look::of(source);
  was.applyTo(source);
  const Places &before = was.places, &after = now.places;
  std::vector<std::unique_ptr<PhCommand>> commands;
  PhLayerComponent *target = componentOf(source);
  const auto set = [&](const std::string &name, PhVariant from, PhVariant to) {
    commands.push_back(std::make_unique<PhSetPropertyCommand>(
        target, name, std::move(from), std::move(to)));
  };
  const auto setPlace = [&](const std::string &name, const PhVector2f &from,
                            const PhVector2f &to) {
    if (from != to)
      set(name, PhVariant(std::make_shared<PhVector2f>(from)),
          PhVariant(std::make_shared<PhVector2f>(to)));
  };
  const std::string of = isOutline(source) ? "outlineGradient" : "gradient";
  setPlace(of + "Start", before.start, after.start);
  setPlace(of + "End", before.end, after.end);
  setPlace(of + "Focus", before.focus, after.focus);
  if (before.aspect != after.aspect)
    set(of + "Aspect", PhVariant(before.aspect), PhVariant(after.aspect));
  if (was.colors != now.colors)
    set(isOutline(source) ? of
        : hasLine(source) ? "lineGradient"
                          : "fillGradient",
        PhVariant(std::make_shared<PhGradient>(was.colors)),
        PhVariant(std::make_shared<PhGradient>(now.colors)));
  PhCommandGroupScope group(cs, commands.size(), "Move Gradient");
  for (auto &command : commands)
    cs->execute(std::move(command));
}

bool PhGradientEditLayerComponent::onMouseMove(const PhMouseMoveEvent &e) {
  auto &d = *_impl;
  const PhVector2f mouse(e.x, e.y);
  if (!isDragging()) {
    d.hot = d.hitAny(*this, mouse);
    return false;
  }
  const std::optional<Source> source = d.active(layer());
  // What was dragged is gone: an undo took it, or it has no gradient now.
  if (!source || idOf(*source) != d.activeId) {
    d.letGo();
    return false;
  }
  // A press that barely moves is a click, and leaves everything as it was.
  if (!d.dragMoved &&
      PhVector2f(mouse - d.pressViewport).norm() <= kDragDeadZonePx)
    return true;
  d.dragMoved = true;

  const Frame frame = Frame::of(*source, *layer());
  const PhVector2f size = frame.size;
  const PhVector2f local = viewportToLocal(e.x, e.y);
  const PhVector2f wanted = frame.fromLayer(PhVector2f(local + d.grip));
  const auto seen = [&](const PhVector2f &place) {
    return localToViewport(frame.toLayer(place));
  };
  const bool shift = e.modifiers & PhModShift;
  const bool alt = e.modifiers & PhModAlt;
  const bool round =
      std::visit([](const auto &of) { return of->isGradientRound(); }, *source);
  // An end of it, turned about the other one in steps with Shift.
  const auto endAt = [&](const PhVector2f &other) -> PhVector2f {
    if (!shift)
      return d.snapped(*this, frame, wanted, alt);
    const PhVector2f way = product(PhVector2f(wanted - other), size);
    const float angle =
        std::round(std::atan2(way.y(), way.x()) / kAngleStep) * kAngleStep;
    const PhVector2f along(std::cos(angle), std::sin(angle));
    const PhVector2f turned(along * way.dot(along));
    return other + PhVector2f(turned.x() / size.x(), turned.y() / size.y());
  };

  if (d.drag == Handle::Stop) {
    float by = Impl::along(*this, *source, local);
    std::swap(by, d.mouseAlong);
    by = d.mouseAlong - by;
    // The shorter way past where an angular one begins anew.
    if (isAngular(*source))
      by -= std::round(by);
    d.dragAlong += by;
    float at = d.dragAlong;
    auto *scene = dynamic_cast<PhSceneComposite *>(layer()->scene());
    if (shift)
      at = std::round(at / kStopStep) * kStopStep;
    else if (!alt && scene && scene->isSnapEnabled()) {
      // Onto another one, which makes a hard edge of the two.
      float nearest =
          kStopSnapPx / std::max(Impl::pixelsAlong(*this, *source), 1.0f);
      const auto &stops = d.dragStops.stops();
      for (size_t i = 0; i < stops.size(); ++i)
        if (const float off = std::abs(stops[i].position - d.dragAlong);
            off < nearest && static_cast<int>(i) != d.dragStop) {
          nearest = off;
          at = stops[i].position;
        }
    }
    auto [colors, index] =
        movedStop(d.dragStops, d.dragStop, std::clamp(at, 0.0f, 1.0f));
    d.chosen = index;
    Look{d.before.places, std::move(colors)}.applyTo(*source);
    return true;
  }

  Places now = d.before.places;
  if (d.drag == Handle::End) {
    now.end = endAt(now.start);
  } else if (d.drag == Handle::Start && !round) {
    now.start = endAt(now.end);
  } else if (d.drag == Handle::Focus) {
    now.focus = now.inGradient(wanted, size);
    const float off = PhVector2f(seen(wanted) - seen(now.start)).norm();
    if (shift)
      now.focus.y() = 0.0f;
    if (!alt && off <= kFocusSnapPx)
      now.focus = {0.0f, 0.0f};
    // As far as the rim: the colours have nowhere to start past it.
    if (const float out = now.focus.norm(); out > 1.0f)
      now.focus = now.focus * (1.0f / out);
  } else if (d.drag == Handle::Aspect) {
    now.aspect = 1.0f;
    const float reach = std::abs(now.inGradient(wanted, size).y());
    const float pixels =
        PhVector2f(seen(now.inFrame({0.0f, 1.0f}, size)) - seen(now.start))
            .norm();
    const bool circle = !alt && std::abs(reach - 1.0f) * pixels <= kFocusSnapPx;
    now.aspect = circle ? 1.0f : std::max(reach, 0.01f);
  } else {
    // All of it, by its start.
    PhVector2f by(frame.fromLayer(local) - frame.fromLayer(d.pressLocal));
    if (shift) {
      const PhVector2f pixels = product(by, size);
      by[std::abs(pixels.x()) > std::abs(pixels.y()) ? 1 : 0] = 0.0f;
    }
    now.start = d.snapped(*this, frame, PhVector2f(d.before.places.start + by),
                          alt || shift);
    now.end =
        d.before.places.end + PhVector2f(now.start - d.before.places.start);
  }
  now.applyTo(*source);
  return true;
}

// ---------------------------------------------------------------------------
// Render
// ---------------------------------------------------------------------------
void PhGradientEditLayerComponent::renderOverlay(PhGpuCommandBuffer &cb,
                                                 const PhMatrix4f & /*ortho*/) {
  auto *node = layer();
  auto *scene = node ? static_cast<PhSceneComposite *>(node->scene()) : nullptr;
  const std::optional<Source> active = _impl->active(node);
  if (!scene || !active)
    return;
  const float vpW = static_cast<float>(scene->viewportWidth());
  const float vpH = static_cast<float>(scene->viewportHeight());
  if (vpW <= 0.0f || vpH <= 0.0f)
    return;

  // In viewport pixels, so that the handles are as large at any zoom and turn.
  PhMatrix4f pixels = PhMatrix4f::Identity();
  pixels(0, 0) = 2.0f / vpW;
  pixels(0, 3) = -1.0f;
  pixels(1, 1) = -2.0f / vpH;
  pixels(1, 3) = 1.0f;
  const auto flat = [](const PhVector2f &p) {
    return PhVector3f(p.x(), p.y(), 0.0f);
  };
  const auto seen = [&](const PhVector2f &local) {
    return flat(localToViewport(local));
  };

  auto &batch = _impl->batch;
  batch.setDepthFormat(PhGpuTextureFormat::Unknown);
  batch.clear();
  const auto line = [&](const PhVector3f &from, const PhVector3f &to,
                        float width, const PhColor &color,
                        const PhColor &halo) {
    batch.addLine(from, to, width + 2.0f * kHaloPx, halo);
    batch.addLine(from, to, width, color);
  };
  const auto point = [&](const PhVector3f &at, float width,
                         const PhColor &color, const PhColor &halo) {
    batch.addPoint(at, width + 2.0f * kHaloPx, halo);
    batch.addPoint(at, width, color);
  };

  // The others, by their ways.
  for (const Source &source : Impl::sourcesOf(node)) {
    if (source == *active)
      continue;
    const bool isHot = _impl->hot.id == idOf(source);
    const PhColor &color = isHot ? kHotColor : kOtherColor;
    const PhVector3f start = seen(_impl->place(*this, source, Handle::Start)),
                     end = seen(_impl->place(*this, source, Handle::End));
    line(start, end, kRimPx, color, kOtherHaloColor);
    point(start, kSidePx * 0.6f, color, kOtherHaloColor);
    point(end, kSidePx * 0.6f, color, kOtherHaloColor);
  }

  const PhGradient colors = Look::of(*active).colors;
  const std::vector<Handle> handles = Impl::handlesOf(*active);
  const auto has = [&](Handle handle) {
    return std::ranges::find(handles, handle) != handles.end();
  };
  const int chosen = selectedStop();
  Impl::Hit hot;
  if (isDragging())
    hot = {_impl->drag, _impl->drag == Handle::Stop ? chosen : -1};
  else if (_impl->hot.id == idOf(*active))
    hot = _impl->hot.hit;
  const auto colorOf = [&](Handle handle) {
    return handle == hot.handle ? kHotColor : kLineColor;
  };

  // The rim of a round one, as far as it reaches each way.
  if (has(Handle::Aspect)) {
    const std::vector<PhVector2f> rim = Impl::rimOf(*this, *active);
    // Cut off at their ends: round ones would lie over one another, and show
    // as beads in what can be seen through.
    for (const auto &[width, color] :
         {std::pair(kRimPx + 2.0f * kHaloPx, kOtherHaloColor),
          std::pair(kRimPx, kOtherColor)})
      for (size_t i = 0; i < rim.size(); ++i)
        batch.addLine(flat(rim[i]), flat(rim[(i + 1) % rim.size()]), width,
                      color, PhGpuLineCap::Butt);
  }
  const auto &stops = colors.stops();
  const auto frameOf = [&](int i) {
    return hot == Impl::Hit{Handle::Stop, i} ? kHotColor
           : i == chosen                     ? kChosenColor
                                             : kLineColor;
  };
  for (int i = 0; i < static_cast<int>(stops.size()); ++i) {
    PhVector2f of;
    const PhVector2f at = Impl::stopPlace(
        *this, *active, stops[static_cast<size_t>(i)].position, &of);
    line(flat(of), flat(at), kRimPx, frameOf(i), kOtherHaloColor);
  }
  const PhVector3f start = seen(_impl->place(*this, *active, Handle::Start)),
                   end = seen(_impl->place(*this, *active, Handle::End));
  line(start, end, kWayPx, colorOf(Handle::Way), kHaloColor);

  if (has(Handle::Focus))
    line(start, seen(_impl->place(*this, *active, Handle::Focus)), kRimPx,
         kLineColor, kHaloColor);
  // Both ends in the colours that are there.
  const auto swatch = [&, &ofGradient = colors](const PhVector3f &at,
                                                Handle handle, float along) {
    point(at, kEndPx, colorOf(handle), kHaloColor);
    batch.addPoint(at, kEndPx - 5.0f, opaque(ofGradient.color(along)));
  };
  swatch(start, Handle::Start, 0.0f);
  swatch(end, Handle::End, 1.0f);
  for (const Handle handle : {Handle::Aspect, Handle::Focus})
    if (has(handle)) {
      const PhVector3f at = seen(_impl->place(*this, *active, handle));
      point(at, kSidePx, colorOf(handle), kHaloColor);
      // Told from the one at the side by its middle.
      if (handle == Handle::Focus)
        batch.addPoint(at, kSidePx - 5.0f, opaque(colors.color(0.0f)));
    }

  // The colours, each a square on its stem, the chosen one over the others.
  const auto square = [&](const PhVector2f &at, float width,
                          const PhColor &color) {
    const PhVector2f half(width / 2.0f, 0.0f);
    batch.addLine(flat(at - half), flat(at + half), width, color,
                  PhGpuLineCap::Butt);
  };
  const auto stop = [&](int i) {
    const PhGradientStop &shown = stops[static_cast<size_t>(i)];
    const PhVector2f at = Impl::stopPlace(*this, *active, shown.position);
    square(at, kStopPx + 2.0f * kHaloPx, kHaloColor);
    square(at, kStopPx, frameOf(i));
    square(at, kStopPx - (i == chosen ? 5.0f : 3.0f), opaque(shown.color));
  };
  for (int i = 0; i < static_cast<int>(stops.size()); ++i)
    if (i != chosen)
      stop(i);
  if (chosen >= 0)
    stop(chosen);

  batch.flush(cb, pixels, vpW, vpH);
}

PH_REGISTRATION {
  PhType<PhGradientEditLayerComponent>("GradientEditLayerComponent")
      .module("SceneComposite")
      .constructor<>()
      .base<PhLayerComponent>()
      .typeMeta(PhMeta::EditorOnly);
}
