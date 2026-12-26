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

#include <algorithm>
#include <cmath>
#include <numbers>
#include <optional>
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

static constexpr float kWayPx = 1.5f;
static constexpr float kRimPx = 1.0f;
static constexpr float kEndPx = 12.0f;
static constexpr float kSidePx = 9.0f;
static constexpr float kHaloPx = 2.0f; // around everything, on each side

static const PhColor kLineColor{1.0f, 1.0f, 1.0f, 1.0f};
static const PhColor kHotColor{1.0f, 0.9f, 0.2f, 1.0f};
static const PhColor kHaloColor{0.0f, 0.0f, 0.0f, 0.5f};
static const PhColor kOtherColor{1.0f, 1.0f, 1.0f, 0.5f};
static const PhColor kOtherHaloColor{0.0f, 0.0f, 0.0f, 0.25f};

namespace {

using Fill = PhShapeLayerComponent::Fill;
using Handle = PhGradientEditLayerComponent::Handle;

// What has a gradient.
using Source =
    std::variant<PhShapeLayerComponent *, PhShapeFillLayerComponent *,
                 PhShapeLineLayerComponent *>;

PhLayerComponent *componentOf(const Source &source) {
  return std::visit(
      [](auto *of) { return static_cast<PhLayerComponent *>(of); }, source);
}

PhVector2f product(const PhVector2f &a, const PhVector2f &b) {
  return {a.x() * b.x(), a.y() * b.y()};
}
PhVector2f leftOf(const PhVector2f &way) { return {-way.y(), way.x()}; }

// Where a gradient is, as its properties have it.
struct Places {
  PhVector2f start{0.0f, 0.0f}, end{1.0f, 0.0f}, focus{0.0f, 0.0f};
  float aspect = 1.0f;

  static Places of(const Source &source) {
    return std::visit(
        [](auto *it) {
          return Places{it->gradientStart(), it->gradientEnd(),
                        it->gradientFocus(), it->gradientAspect()};
        },
        source);
  }
  void applyTo(const Source &source) const {
    std::visit(
        [this](auto *it) {
          it->setGradientStart(start);
          it->setGradientEnd(end);
          it->setGradientFocus(focus);
          it->setGradientAspect(aspect);
        },
        source);
  }

  // From its start to its end, in pixels of a layer of that size.
  PhVector2f way(const PhVector2f &size) const {
    return product(PhVector2f(end - start), size);
  }
  // A place in the gradient, 1 being its end and 1 to the left as far as it
  // reaches there, as one of the layer.
  PhVector2f inLayer(const PhVector2f &place, const PhVector2f &size) const {
    const PhVector2f along = way(size);
    const PhVector2f pixels(along * place.x() +
                            leftOf(along) * (aspect * place.y()));
    return start + PhVector2f(pixels.x() / size.x(), pixels.y() / size.y());
  }
  // The other way round. The middle for a gradient that goes nowhere.
  PhVector2f inGradient(const PhVector2f &local, const PhVector2f &size) const {
    const PhVector2f along = way(size);
    const float square = along.squaredNorm();
    if (!(square > 0.0f))
      return {0.0f, 0.0f};
    const PhVector2f pixels = product(PhVector2f(local - start), size);
    return {pixels.dot(along) / square,
            pixels.dot(leftOf(along)) / (square * aspect)};
  }
};

float distanceToLine(const PhVector2f &p, const PhVector2f &a,
                     const PhVector2f &b) {
  const PhVector2f ab(b - a);
  const float square = ab.squaredNorm();
  const float at =
      square > 0.0f ? std::clamp(PhVector2f(p - a).dot(ab) / square, 0.0f, 1.0f)
                    : 0.0f;
  return PhVector2f(a + ab * at - p).norm();
}

PhColor opaque(PhColor color) {
  color.a = 1.0f;
  return color;
}

} // namespace

struct PhGradientEditLayerComponent::Impl {
  // A handle of the gradient that a component has.
  struct Taken {
    std::string id;
    Handle handle = Handle::None;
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
  Places before;

  void letGo() {
    drag = Handle::None;
    dragMoved = false;
    takenUp = false;
  }

  // The gradients of a node, the one in front first.
  static std::vector<Source> sourcesOf(const PhLayer *node) {
    std::vector<Source> sources;
    if (!node || !node->getEnabledComponent<PhShapeLayerComponent>() ||
        !(node->size().x() > 0.0f) || !(node->size().y() > 0.0f))
      return sources;
    const auto take = [&](auto *of) {
      if (of && of->isEnabled() && of->hasGradient())
        sources.push_back(of);
      return of != nullptr;
    };
    for (PhLayerComponent *component : node->allComponents())
      take(dynamic_cast<PhShapeLayerComponent *>(component)) ||
          take(dynamic_cast<PhShapeFillLayerComponent *>(component)) ||
          take(dynamic_cast<PhShapeLineLayerComponent *>(component));
    std::ranges::reverse(sources);
    return sources;
  }
  std::optional<Source> active(const PhLayer *node) const {
    const std::vector<Source> sources = sourcesOf(node);
    for (const Source &source : sources)
      if (componentOf(source)->id() == activeId)
        return source;
    return sources.empty() ? std::nullopt : std::optional(sources.front());
  }

  static std::vector<Handle> handlesOf(const Source &source) {
    return std::visit(
        [](auto *of) {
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
  // What of the gradient is under the mouse: a handle, the nearest one, or the
  // way. One that is not the active has its ends only.
  Handle hit(const PhGradientEditLayerComponent &tool, const Source &source,
             bool isActive, const PhVector2f &mouse) const;
  Taken hitAny(const PhGradientEditLayerComponent &tool,
               const PhVector2f &mouse) const;
  // Onto the edges and the middles of the layer itself, or what else there is.
  PhVector2f snapped(const PhGradientEditLayerComponent &tool,
                     const PhVector2f &local, bool disableSnap) const;
};

PhVector2f PhGradientEditLayerComponent::Impl::place(
    const PhGradientEditLayerComponent &tool, const Source &source,
    Handle handle) const {
  const Places places = Places::of(source);
  const PhVector2f size = tool.layer()->size();
  switch (handle) {
  case Handle::End:
    return places.end;
  case Handle::Aspect:
    return places.inLayer({0.0f, 1.0f}, size);
  case Handle::Focus: {
    const PhVector2f focus = places.inLayer(places.focus, size);
    if (drag == Handle::Focus && dragMoved)
      return focus;
    const PhVector2f middle = tool.localToViewport(places.start);
    PhVector2f out(tool.localToViewport(focus) - middle);
    const float off = out.norm();
    if (off >= kFocusApartPx)
      return focus;
    // In the middle there is no way to it: opposite of the end then.
    if (off < 0.5f)
      out = middle - tool.localToViewport(places.end);
    const float has = out.norm();
    out = has > 0.0f ? PhVector2f(out * (kFocusApartPx / has))
                     : PhVector2f(-kFocusApartPx, 0.0f);
    const PhVector2f at(middle + out);
    return tool.viewportToLocal(at.x(), at.y());
  }
  default:
    return places.start;
  }
}

Handle PhGradientEditLayerComponent::Impl::hit(
    const PhGradientEditLayerComponent &tool, const Source &source,
    bool isActive, const PhVector2f &mouse) const {
  Handle best = Handle::None;
  float nearest = kHandleHitPx;
  for (const Handle handle : handlesOf(source)) {
    if (!isActive && handle != Handle::Start && handle != Handle::End)
      continue;
    const float off =
        PhVector2f(tool.localToViewport(place(tool, source, handle)) - mouse)
            .norm();
    if (off <= nearest) {
      nearest = off;
      best = handle;
    }
  }
  if (best != Handle::None)
    return best;
  const Places places = Places::of(source);
  return distanceToLine(mouse, tool.localToViewport(places.start),
                        tool.localToViewport(places.end)) <= kWayHitPx
             ? Handle::Way
             : Handle::None;
}

PhGradientEditLayerComponent::Impl::Taken
PhGradientEditLayerComponent::Impl::hitAny(
    const PhGradientEditLayerComponent &tool, const PhVector2f &mouse) const {
  const std::optional<Source> first = active(tool.layer());
  if (!first)
    return {};
  // The one with the handles before those that lie over it.
  if (const Handle handle = hit(tool, *first, true, mouse);
      handle != Handle::None)
    return {componentOf(*first)->id(), handle};
  for (const Source &source : sourcesOf(tool.layer()))
    if (source != *first)
      if (const Handle handle = hit(tool, source, false, mouse);
          handle != Handle::None)
        return {componentOf(source)->id(), handle};
  return {};
}

PhVector2f PhGradientEditLayerComponent::Impl::snapped(
    const PhGradientEditLayerComponent &tool, const PhVector2f &local,
    bool disableSnap) const {
  auto *scene = dynamic_cast<PhSceneComposite *>(tool.layer()->scene());
  if (disableSnap || !scene || !scene->isSnapEnabled())
    return local;
  PhVector2f at = tool.snapLocalToLines(local, false);
  const PhVector2f origin = tool.localToViewport({0.0f, 0.0f});
  for (int axis = 0; axis < 2; ++axis) {
    PhVector2f unit(0.0f, 0.0f);
    unit[axis] = 1.0f;
    const float pixels = PhVector2f(tool.localToViewport(unit) - origin).norm();
    float nearest = kSnapPx;
    for (const float line : {0.0f, 0.5f, 1.0f})
      if (const float off = std::abs(local[axis] - line) * pixels;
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

PhCursorShape PhGradientEditLayerComponent::desiredCursor() const {
  return isDragging() || _impl->hot.handle != Handle::None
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
    if (taken.handle == Handle::None)
      return false;
    d.takenUp = componentOf(*d.active(layer()))->id() != taken.id;
    d.activeId = taken.id;
    const Source source = *d.active(layer());
    d.drag = taken.handle;
    d.dragMoved = false;
    d.pressViewport = mouse;
    d.pressLocal = viewportToLocal(e.x, e.y);
    d.grip = d.place(*this, source, taken.handle) - d.pressLocal;
    d.before = Places::of(source);
    return true;
  }

  if (e.action != PhMouseButtonEvent::Action::Release || !isDragging())
    return false;
  if (d.dragMoved || d.takenUp) {
    finish();
    return true;
  }
  finish();
  // A click where another gradient lies under this one goes on to that.
  const std::vector<Source> sources = Impl::sourcesOf(layer());
  const auto at = std::ranges::find(sources, d.activeId, [](const Source &of) {
    return componentOf(of)->id();
  });
  if (at == sources.end())
    return true;
  const auto first = static_cast<size_t>(at - sources.begin());
  for (size_t i = 1; i < sources.size(); ++i) {
    const Source &next = sources[(first + i) % sources.size()];
    if (d.hit(*this, next, false, mouse) == Handle::None)
      continue;
    d.activeId = componentOf(next)->id();
    break;
  }
  return true;
}

void PhGradientEditLayerComponent::finish() {
  auto &d = *_impl;
  const std::optional<Source> source = d.active(layer());
  const bool moved = isDragging() && d.dragMoved;
  d.letGo();
  // Another one is there to be edited once the one that was dragged is gone.
  if (!moved || !source || componentOf(*source)->id() != d.activeId)
    return;
  auto *cs = PhEngine::instance().findSubsystem<PhCommandServer>();
  if (!cs)
    return; // nothing to record it in: the drag simply stands

  // Back to where the drag began, so the commands carry the whole change and
  // undo returns to it.
  const Places after = Places::of(*source);
  const Places &before = d.before;
  before.applyTo(*source);
  std::vector<std::unique_ptr<PhCommand>> commands;
  PhLayerComponent *target = componentOf(*source);
  const auto set = [&](const char *name, PhVariant from, PhVariant to) {
    commands.push_back(std::make_unique<PhSetPropertyCommand>(
        target, name, std::move(from), std::move(to)));
  };
  const auto setPlace = [&](const char *name, const PhVector2f &from,
                            const PhVector2f &to) {
    if (from != to)
      set(name, PhVariant(std::make_shared<PhVector2f>(from)),
          PhVariant(std::make_shared<PhVector2f>(to)));
  };
  setPlace("gradientStart", before.start, after.start);
  setPlace("gradientEnd", before.end, after.end);
  setPlace("gradientFocus", before.focus, after.focus);
  if (before.aspect != after.aspect)
    set("gradientAspect", PhVariant(before.aspect), PhVariant(after.aspect));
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
  if (!source || componentOf(*source)->id() != d.activeId) {
    d.letGo();
    return false;
  }
  // A press that barely moves is a click, and leaves everything as it was.
  if (!d.dragMoved &&
      PhVector2f(mouse - d.pressViewport).norm() <= kDragDeadZonePx)
    return true;
  d.dragMoved = true;

  const PhVector2f size = layer()->size();
  const PhVector2f local = viewportToLocal(e.x, e.y);
  const PhVector2f wanted(local + d.grip);
  const bool shift = e.modifiers & PhModShift;
  const bool alt = e.modifiers & PhModAlt;
  const bool round =
      std::visit([](auto *of) { return of->isGradientRound(); }, *source);
  // An end of it, turned about the other one in steps with Shift.
  const auto endAt = [&](const PhVector2f &other) -> PhVector2f {
    if (!shift)
      return d.snapped(*this, wanted, alt);
    const PhVector2f way = product(PhVector2f(wanted - other), size);
    const float angle =
        std::round(std::atan2(way.y(), way.x()) / kAngleStep) * kAngleStep;
    const PhVector2f along(std::cos(angle), std::sin(angle));
    const PhVector2f turned(along * way.dot(along));
    return other + PhVector2f(turned.x() / size.x(), turned.y() / size.y());
  };

  Places now = d.before;
  if (d.drag == Handle::End) {
    now.end = endAt(now.start);
  } else if (d.drag == Handle::Start && !round) {
    now.start = endAt(now.end);
  } else if (d.drag == Handle::Focus) {
    now.focus = now.inGradient(wanted, size);
    const float off =
        PhVector2f(localToViewport(wanted) - localToViewport(now.start)).norm();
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
        PhVector2f(localToViewport(now.inLayer({0.0f, 1.0f}, size)) -
                   localToViewport(now.start))
            .norm();
    const bool circle = !alt && std::abs(reach - 1.0f) * pixels <= kFocusSnapPx;
    now.aspect = circle ? 1.0f : std::max(reach, 0.01f);
  } else {
    // All of it, by its start.
    PhVector2f by(local - d.pressLocal);
    if (shift) {
      const PhVector2f pixels = product(by, size);
      by[std::abs(pixels.x()) > std::abs(pixels.y()) ? 1 : 0] = 0.0f;
    }
    now.start = d.snapped(*this, PhVector2f(d.before.start + by), alt || shift);
    now.end = d.before.end + PhVector2f(now.start - d.before.start);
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
  const auto seen = [&](const PhVector2f &local) {
    const PhVector2f p = localToViewport(local);
    return PhVector3f(p.x(), p.y(), 0.0f);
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
    const bool isHot = _impl->hot.id == componentOf(source)->id();
    const PhColor &color = isHot ? kHotColor : kOtherColor;
    const Places places = Places::of(source);
    line(seen(places.start), seen(places.end), kRimPx, color, kOtherHaloColor);
    point(seen(places.start), kSidePx * 0.6f, color, kOtherHaloColor);
    point(seen(places.end), kSidePx * 0.6f, color, kOtherHaloColor);
  }

  const Places places = Places::of(*active);
  const PhVector2f size = node->size();
  const std::vector<Handle> handles = Impl::handlesOf(*active);
  const auto has = [&](Handle handle) {
    return std::ranges::find(handles, handle) != handles.end();
  };
  const Handle hot = isDragging() ? _impl->drag
                     : _impl->hot.id == componentOf(*active)->id()
                         ? _impl->hot.handle
                         : Handle::None;
  const auto colorOf = [&](Handle handle) {
    return handle == hot ? kHotColor : kLineColor;
  };

  // The rim of a round one, as far as it reaches each way.
  if (has(Handle::Aspect)) {
    std::vector<PhVector3f> rim;
    for (int i = 0; i < kRimPieces; ++i) {
      const float angle = 2.0f * std::numbers::pi_v<float> *
                          static_cast<float>(i) /
                          static_cast<float>(kRimPieces);
      rim.push_back(
          seen(places.inLayer({std::cos(angle), std::sin(angle)}, size)));
    }
    // Cut off at their ends: round ones would lie over one another, and show
    // as beads in what can be seen through.
    for (const auto &[width, color] :
         {std::pair(kRimPx + 2.0f * kHaloPx, kOtherHaloColor),
          std::pair(kRimPx, kOtherColor)})
      for (size_t i = 0; i < rim.size(); ++i)
        batch.addLine(rim[i], rim[(i + 1) % rim.size()], width, color,
                      PhGpuLineCap::Butt);
  }
  const PhVector3f start = seen(places.start), end = seen(places.end);
  line(start, end, kWayPx, colorOf(Handle::Way), kHaloColor);

  if (has(Handle::Focus))
    line(start, seen(_impl->place(*this, *active, Handle::Focus)), kRimPx,
         kLineColor, kHaloColor);
  // Both ends in the colours that are there.
  const PhGradient colors = std::visit(
      [](auto *of) {
        if constexpr (requires { of->lineGradient(); })
          return of->lineGradient();
        else
          return of->fillGradient();
      },
      *active);
  const auto swatch = [&](const PhVector3f &at, Handle handle, float along) {
    point(at, kEndPx, colorOf(handle), kHaloColor);
    batch.addPoint(at, kEndPx - 5.0f, opaque(colors.color(along)));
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

  batch.flush(cb, pixels, vpW, vpH);
}

PH_REGISTRATION {
  PhType<PhGradientEditLayerComponent>("GradientEditLayerComponent")
      .module("SceneComposite")
      .constructor<>()
      .base<PhLayerComponent>()
      .typeMeta(PhMeta::EditorOnly);
}
