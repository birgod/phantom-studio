#include "scene/composite/PhLayerPainter.hpp"

#include "PhEngine.hpp"
#include "core/PhStepProfile.hpp"
#include "gpu/PhGpuCommandBuffer.hpp"
#include "gpu/PhGpuDevice.hpp"
#include "gpu/PhGpuServer.hpp"
#include "gpu/PhGpuTexture.hpp"
#include "render/PhPictureMix.hpp"
#include "render/PhTexturePool.hpp"
#include "scene/composite/PhLayer.hpp"
#include "scene/composite/PhLayerComponent.hpp"
#include "scene/composite/PhLayerRenderTarget.hpp"
#include "scene/composite/components/PhBlurLayerComponent.hpp"
#include "scene/composite/components/PhCanvasLayerComponent.hpp"
#include "scene/composite/components/PhGlowLayerComponent.hpp"
#include "scene/composite/components/PhGroupLayerComponent.hpp"
#include "scene/composite/components/PhMotionBlurLayerComponent.hpp"
#include "scene/composite/components/PhRendererLayerComponent.hpp"
#include "scene/composite/components/PhShineLayerComponent.hpp"
#include "scene/composite/components/PhWipeLayerComponent.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <memory>
#include <optional>
#include <set>
#include <span>
#include <unordered_map>
#include <utility>

#include <Eigen/Dense>

namespace {

using Blend = PhPictureMix::Blend;
using Paint = PhPictureMix::Paint;
using PhLayerPainter::Covers;
using Taken = PhTexturePool::Taken;
// Whole pixels of a picture, with nothing on it outside of them.
using Area = PhVectorCanvas2d::Box;

// Groups in groups: each keeps textures of its own while it is drawn.
constexpr size_t kDeepest = 16;
// Of one target. A matte may have groups with mattes, and those too: what is
// drawn doubles with each.
constexpr size_t kMostGroups = 4096;

struct Group;

// A layer's own content, or a group with all in it.
struct Item {
  PhLayer *layer = nullptr;
  std::unique_ptr<Group> group;
};

struct Group {
  PhLayer *layer = nullptr;
  PhGroupLayerComponent *how = nullptr; // null: one for its blur or glow alone
  std::vector<Item> items;
  bool isCut = false; // by what `matte` draws
  std::vector<Item> matte;
};

bool isWithin(const PhLayer *layer, const PhLayer *other) {
  for (; layer; layer = layer->parent())
    if (layer == other)
      return true;
  return false;
}

// What is drawn into what, from the layers in their order.
class Plan {
public:
  explicit Plan(const std::vector<PhLayer *> &nodes) : _all(nodes) {
    items = build(nodes);
  }

  std::vector<Item> items;
  // Each layer that is drawn, once.
  const std::vector<PhLayer *> &all() const { return _all; }

private:
  std::vector<Item> build(const std::vector<PhLayer *> &nodes) {
    std::vector<Item> top;
    std::unordered_map<const PhLayer *, Group *> groups;
    // Not drawn, with all in them: the mattes of the groups they are in, and
    // the groups whose matte this is.
    std::set<const PhLayer *> left;
    for (PhLayer *node : nodes) {
      Group *in = nullptr;
      bool isLeft = false;
      // What is open is over everything, whatever it is in.
      if (!phIsLayerOpen(*node))
        for (const PhLayer *at = node; at && !isLeft; at = at->parent()) {
          isLeft = left.contains(at);
          if (const auto it = groups.find(at); !in && it != groups.end())
            in = it->second;
        }
      if (isLeft)
        continue;
      std::vector<Item> &into = in ? in->items : top;
      if (!node->isDrawnAsOne() || _open.size() >= kDeepest ||
          _groups >= kMostGroups) {
        into.push_back({node, nullptr});
        continue;
      }
      if (_open.contains(node)) {
        left.insert(node);
        continue;
      }
      ++_groups;
      auto group = std::make_unique<Group>();
      Group &made = *group;
      made.layer = node;
      made.how = node->getEnabledComponent<PhGroupLayerComponent>();
      made.items.push_back({node, nullptr});
      groups[node] = &made;
      into.push_back({node, std::move(group)});
      if (PhLayer *matte = made.how ? made.how->matteLayer() : nullptr) {
        if (matte != node && isWithin(matte, node))
          left.insert(matte);
        _open.insert(node);
        std::vector<PhLayer *> drawn;
        phCollectSourceLayers(*matte, drawn);
        made.matte = build(drawn);
        made.isCut = true;
        _open.erase(node);
        for (PhLayer *each : drawn)
          if (std::ranges::find(_all, each) == _all.end())
            _all.push_back(each);
      }
    }
    return top;
  }

  std::vector<PhLayer *> _all;
  std::set<const PhLayer *> _open; // whose mattes are being looked at
  size_t _groups = 0;
};

// What layers are drawn on, in one or more passes.
struct Surface {
  PhGpuTexture *picture = nullptr;
  PhGpuTexture *samples = nullptr;
  PhColor clear{0.0f, 0.0f, 0.0f, 0.0f};
  // Whoever still reads its last picture keeps it.
  bool isShown = false;
  bool isBegun = false;
  Area area; // what has been drawn on
};

// What is on its way over a group.
struct Passing {
  std::vector<PhPictureMix::Wipe> wipes;
  std::vector<PhPictureMix::Shine> shines;
  bool isNone() const { return wipes.empty() && shines.empty(); }
};

// A group as a picture, to be put over what is under it. Or layers that are
// painted over, which have no group.
struct Ready {
  const Group *group = nullptr;
  Paint paint = Paint::None;
  Taken picture;
  Area area;
  Taken matte;
  Taken under;
  Passing passing;
};

// Pixels of a target, Y down.
struct Box {
  double left = std::numeric_limits<double>::max(), top = left;
  double right = std::numeric_limits<double>::lowest(), bottom = right;
  void include(const Eigen::Vector2d &at) {
    left = std::min(left, at.x());
    right = std::max(right, at.x());
    top = std::min(top, at.y());
    bottom = std::max(bottom, at.y());
  }
  bool isEmpty() const { return !(left < right && top < bottom); }
  std::array<Eigen::Vector2d, 4> corners() const {
    return {{{left, top}, {right, top}, {left, bottom}, {right, bottom}}};
  }
  Box within(const Box &other) const {
    return {std::max(left, other.left), std::max(top, other.top),
            std::min(right, other.right), std::min(bottom, other.bottom)};
  }
};

// From a pixel of the target to what of the layer is seen there at a moment, as
// a pixel of where that is now.
using Moment = Eigen::Matrix3d;

Eigen::Matrix3d flat(const PhMatrix4f &matrix) {
  Eigen::Matrix3d made;
  made << matrix(0, 0), matrix(0, 1), matrix(0, 3), matrix(1, 0), matrix(1, 1),
      matrix(1, 3), 0.0, 0.0, 1.0;
  return made;
}

// How a group moved while the shutter was open.
class Smear {
public:
  Smear(const PhMotionBlurLayerComponent &blur, const PhLayer *within,
        const PhMatrix4f &toPixels)
      : _blur(blur), _within(within), _toPixels(flat(toPixels)),
        _now(_toPixels * flat(blur.worldAt(0.0f, within))) {}

  // Nothing where it was too small to be seen.
  std::optional<Moment> at(double back) const {
    const Eigen::Matrix3d was =
        _toPixels * flat(_blur.worldAt(static_cast<float>(back), _within));
    const double area = was.topLeftCorner<2, 2>().determinant();
    if (!(std::abs(area) > 1e-9))
      return std::nullopt;
    const Moment made = _now * was.inverse();
    return made.allFinite() ? std::optional(made) : std::nullopt;
  }

  // The longest way any point of `box` came.
  double way(const Box &box) const {
    constexpr int kParts = 8;
    double longest = 0.0;
    for (const Eigen::Vector2d &corner : box.corners()) {
      double sum = 0.0;
      Eigen::Vector3d from = corner.homogeneous();
      for (int i = 1; i <= kParts; ++i)
        if (const auto moment = at(static_cast<double>(i) / kParts)) {
          const Eigen::Vector3d to = *moment * corner.homogeneous();
          sum += (to - from).norm();
          from = to;
        }
      longest = std::max(longest, sum);
    }
    return longest;
  }

private:
  const PhMotionBlurLayerComponent &_blur;
  const PhLayer *_within;
  Eigen::Matrix3d _toPixels, _now;
};

class Drawing {
public:
  Drawing(PhGpuCommandBuffer &commands, const PhLayerPainter::Target &target,
          const PhMatrix4f &ortho, PhLayerPainter::Tools &tools,
          const Covers *covers)
      : Drawing(commands, target.picture->width(), target.picture->height(),
                target.picture->format(),
                target.samples ? target.samples->sampleCount()
                               : PhGpuSampleCount::Count1,
                ortho, tools, covers) {}

  Drawing(PhGpuCommandBuffer &commands, uint32_t width, uint32_t height,
          PhGpuTextureFormat format, PhGpuSampleCount samples,
          const PhMatrix4f &ortho, PhLayerPainter::Tools &tools,
          const Covers *covers)
      : _commands(commands), _ortho(ortho), _tools(tools), _covers(covers),
        _width(width), _height(height), _format(format), _samples(samples) {
    // From NDC, whose Y goes up, to pixels.
    PhMatrix4f pixels = PhMatrix4f::Identity();
    pixels(0, 0) = pixels(0, 3) = static_cast<float>(_width) * 0.5f;
    pixels(1, 3) = static_cast<float>(_height) * 0.5f;
    pixels(1, 1) = -pixels(1, 3);
    _toPixels = pixels * _ortho;
  }

  bool draw(Surface &on, const std::vector<Item> &items) {
    if (_covers)
      return drawCovers(on, items);
    std::optional<Ready> ready;
    size_t next = 0;
    for (;;) {
      const size_t from = next;
      while (next < items.size() && !isSeenGroup(items[next]))
        ++next;
      const Group *then =
          next < items.size() ? items[next].group.get() : nullptr;
      const bool reads =
          then && then->how && PhPictureMix::readsUnder(then->how->blendMode());
      Taken under;
      if (reads && !(under = take()))
        return false;
      // Nothing to draw yet, and nobody to look at it.
      const bool isIdle = then && !reads && !ready && from == next;
      if (!isIdle) {
        if (!drawRun(on, std::span(items).subspan(from, next - from),
                     ready ? &*ready : nullptr, !then, under.get()))
          return false;
        if (reads && !on.samples)
          _commands.blitTexture(*on.picture, *under, 0, 0,
                                static_cast<int>(_width),
                                static_cast<int>(_height), under->clearColor());
      }
      ready.reset();
      if (!then)
        return true;
      ready = drawGroup(*then);
      if (ready)
        ready->under = std::move(under);
      ++next;
    }
  }

private:
  static bool isSeenGroup(const Item &item) {
    return item.group != nullptr && item.layer->opacity() > 0.0f &&
           std::ranges::none_of(
               item.layer->allComponents(), [](const auto *component) {
                 const auto *wipe =
                     dynamic_cast<const PhWipeLayerComponent *>(component);
                 return wipe && wipe->isEnabled() && wipe->leavesNothing();
               });
  }

  Paint paintOf(const Item &item) const {
    const auto found = _covers->paints.find(item.layer);
    return found == _covers->paints.end() ? Paint::Black : found->second;
  }

  // Neighbours in one paint are drawn at once, and painted over then.
  bool drawCovers(Surface &on, const std::vector<Item> &items) {
    for (size_t next = 0; next < items.size();) {
      std::optional<Ready> ready;
      if (isSeenGroup(items[next])) {
        ready = drawGroup(*items[next++].group);
      } else {
        const size_t from = next;
        const Paint paint = paintOf(items[from]);
        while (next < items.size() && !isSeenGroup(items[next]) &&
               paintOf(items[next]) == paint)
          ++next;
        const auto run = std::span(items).subspan(from, next - from);
        ready.emplace().paint = paint;
        ready->picture = pictureBy(
            [&](Surface &own) {
              return drawRun(own, run, nullptr, true, nullptr);
            },
            &ready->area);
        if (!ready->picture)
          return false;
      }
      if (ready && !ready->area.empty() &&
          !drawRun(on, {}, &*ready, false, nullptr))
        return false;
    }
    return drawRun(on, {}, nullptr, true, nullptr);
  }

  Taken take(PhGpuSampleCount samples = PhGpuSampleCount::Count1) const {
    return PhTexturePool::take(_width, _height, _format, samples);
  }

  // Neighbours that are drawn in one pass: paths, or anything else.
  struct Stretch {
    PhVectorCanvas2d *paths = nullptr;
    std::vector<PhLayerComponent *> components;
  };

  // Which of `items` go together. What paths there are is taken down.
  std::vector<Stretch> stretchesOf(std::span<const Item> items) {
    std::vector<Stretch> found;
    PhVectorCanvas2d *next = nullptr; // nothing is on it yet
    for (const Item &item : items) {
      if (item.group) // one that is faded to nothing
        continue;
      for (auto *component : item.layer->allComponents()) {
        if (!component->isEnabled() || !component->draws2d())
          continue;
        PhStepProfile::Work work(*component, PhStepWork::Drawing);
        const bool goesOn = !found.empty() && found.back().paths;
        if (!goesOn && !next)
          next = takeCanvas();
        if (component->drawPaths2d(goesOn ? *found.back().paths : *next,
                                   _toPixels)) {
          if (!goesOn)
            found.push_back({std::exchange(next, nullptr), {}});
        } else if (found.empty() || goesOn) {
          found.emplace_back();
        }
        found.back().components.push_back(component);
      }
    }
    if (next)
      --_canvases;
    return found;
  }

  PhVectorCanvas2d *takeCanvas() {
    if (_tools.canvases.size() <= _canvases)
      _tools.canvases.emplace_back(1, 1);
    PhVectorCanvas2d &canvas = _tools.canvases[_canvases++];
    canvas.reset(static_cast<int>(_width), static_cast<int>(_height),
                 phHoldsLinearLight(_format)
                     ? PhVectorCanvas2d::Terms::LinearLight
                     : PhVectorCanvas2d::Terms::Signal);
    return &canvas;
  }

  // `ready` and then `items`, which are no groups. See targetOf.
  bool drawRun(Surface &on, std::span<const Item> items, const Ready *ready,
               bool last, PhGpuTexture *under) {
    const size_t before = _canvases;
    std::vector<Stretch> stretches = stretchesOf(items);
    if (stretches.empty() || (ready && stretches.front().paths))
      stretches.emplace(stretches.begin());
    for (size_t i = 0; i < stretches.size(); ++i) {
      const Stretch &stretch = stretches[i];
      const bool ends = i + 1 == stretches.size();
      const PhGpuColorTargetInfo color =
          targetOf(on, last && ends, ends ? under : nullptr);
      // Where the renderer has no way to, they are drawn as anything else is.
      if (!stretch.paths ||
          !_tools.paths.drawOver(_commands, *stretch.paths, color)) {
        if (!open(color))
          return false;
        if (ready && i == 0) {
          show(*ready);
          on.area = on.area.with(ready->area);
        }
        for (PhLayerComponent *component : stretch.components) {
          PhStepProfile::Work work(*component, PhStepWork::Drawing);
          component->render2d(_commands, _ortho, _format);
          on.area = all(); // it does not say where
        }
        _commands.endRenderPass();
      } else {
        const PhVectorCanvas2d &paths = *stretch.paths;
        for (const auto &op : paths.pass(paths.passCount() - 1).ops)
          on.area = on.area.with(op.box);
      }
      on.isBegun = true;
    }
    _canvases = before;
    return true;
  }

  // `last`: its picture is done with this pass. Else more is drawn on it, and
  // `under` gets what there is by then.
  static PhGpuColorTargetInfo targetOf(const Surface &on, bool last,
                                       PhGpuTexture *under) {
    PhGpuColorTargetInfo color;
    color.texture = on.samples ? on.samples : on.picture;
    color.clear = !on.isBegun;
    color.clearColor = on.clear;
    if (on.samples) {
      color.resolveTexture = last ? on.picture : under;
      color.keepSamples = !last;
      color.cycleResolveTexture = last && on.isShown;
    }
    color.cycle = !on.isBegun && on.isShown;
    return color;
  }

  bool open(const PhGpuColorTargetInfo &color) {
    if (!_commands.beginRenderPass(&color, 1, nullptr))
      return false;
    _commands.setViewport(
        {0.0f, 0.0f, static_cast<float>(_width), static_cast<float>(_height)});
    _commands.setScissor(
        {0, 0, static_cast<int>(_width), static_cast<int>(_height)});
    return true;
  }

  Area all() const {
    return {0, 0, static_cast<int>(_width), static_cast<int>(_height)};
  }

  void show(const Ready &ready) {
    const Area area = ready.area.cut(all());
    if (area.empty())
      return;
    _commands.setScissor({area.x0, area.y0, area.width(), area.height()});
    PhPictureMix::Mix mix;
    mix.picture = ready.picture.get();
    // One that adds its light does so as well while something goes over it.
    if (!_covers && !ready.passing.isNone() && !ready.group->how)
      if (const auto *own =
              ready.group->layer
                  ->getEnabledComponent<PhRendererLayerComponent>();
          own && own->blendMode() == PhBlendMode2d::Additive)
        mix.blend = PhPictureMix::Blend::Add;
    mix.paint = ready.paint;
    if (ready.group)
      mix.opacity = ready.group->layer->opacity();
    if (const auto *how = ready.group ? ready.group->how : nullptr) {
      if (!_covers)
        mix.blend = how->blendMode();
      if (ready.matte) {
        mix.matteMode = how->matteMode();
        mix.matte = ready.matte.get();
      }
    }
    mix.under = ready.under.get();
    mix.wipes = ready.passing.wipes;
    mix.shines = ready.passing.shines;
    PhPictureMix::draw(_commands, mix, _format, _samples);
    _commands.setScissor(
        {0, 0, static_cast<int>(_width), static_cast<int>(_height)});
  }

  // Of `items`, on nothing. Null when it could not be drawn.
  Taken pictureOf(const std::vector<Item> &items, Area *area = nullptr) {
    return pictureBy([&](Surface &on) { return draw(on, items); }, area);
  }
  template <typename Draw> Taken pictureBy(const Draw &draw, Area *area) {
    Taken picture = take();
    Taken samples =
        _samples == PhGpuSampleCount::Count1 ? nullptr : take(_samples);
    if (!picture || (!samples && _samples != PhGpuSampleCount::Count1))
      return nullptr;
    Surface on;
    on.picture = picture.get();
    on.samples = samples.get();
    if (!draw(on))
      return nullptr;
    if (area)
      *area = on.area;
    return picture;
  }

  // Pixels of the target for each of the layer's.
  float scaleOf(const PhLayer &layer) const {
    const Eigen::Matrix4f to = (_ortho * layer.worldMatrix()).toEigen();
    const float area = std::abs(to.topLeftCorner<2, 2>().determinant()) *
                       static_cast<float>(_width) *
                       static_cast<float>(_height) * 0.25f;
    return std::sqrt(area);
  }

  // As pictureOf, with what is drawn into it moving with `layer`.
  Taken pictureIn(const PhLayer *layer, const std::vector<Item> &items,
                  Area *area = nullptr) {
    const PhLayer *const before = std::exchange(_smeared, layer);
    Taken picture = pictureOf(items, area);
    _smeared = before;
    return picture;
  }

  // What cuts a group out, in its own colours. Moving with `layer`.
  Taken matteOf(const Group &group, const PhLayer *layer) {
    const Covers *const before = std::exchange(_covers, nullptr);
    Taken picture = pictureIn(layer, group.matte);
    _covers = before;
    return picture;
  }

  // Where the layers of a group are, as far as they say.
  Box boundsOf(const std::vector<Item> &items) const {
    Box box;
    for (const Item &item : items) {
      const Box part = [&] {
        if (item.group)
          return boundsOf(item.group->items);
        Box own;
        const PhRectf bounds = item.layer->shownBounds();
        for (const float x : {bounds.min().x(), bounds.max().x()})
          for (const float y : {bounds.min().y(), bounds.max().y()})
            own.include(
                (flat(_toPixels) * Eigen::Vector3d(x, y, 1.0)).head<2>());
        return own;
      }();
      for (const Eigen::Vector2d &corner : part.corners())
        if (!part.isEmpty())
          box.include(corner);
    }
    return box;
  }
  Box whole() const {
    return {0.0, 0.0, static_cast<double>(_width),
            static_cast<double>(_height)};
  }

  // What of `items` there is to be seen, as far as they say, in the places
  // `inside` takes the scene's to.
  Box shownOf(const std::vector<Item> &items,
              const Eigen::Matrix3d &inside) const {
    Box box;
    const auto include = [&](const Box &part) {
      if (!part.isEmpty())
        for (const Eigen::Vector2d &corner : part.corners())
          box.include(corner);
    };
    for (const Item &item : items) {
      if (item.group) {
        include(shownOf(*item.group, inside, true));
        continue;
      }
      double beyond = 0.0;
      bool draws = false;
      for (const auto *component : item.layer->allComponents())
        if (component->isEnabled()) {
          draws = draws || component->draws2d();
          beyond = std::max<double>(beyond, component->shownBeyond());
        }
      if (!draws)
        continue;
      const Eigen::Matrix3d world = flat(item.layer->worldMatrix());
      for (const PhVectorTransform &part : item.layer->shownParts()) {
        Eigen::Matrix3d to;
        to << part[0], part[2], part[4], part[1], part[3], part[5], 0.0, 0.0,
            1.0;
        const auto more = [&](int side) {
          const double length = to.col(side).norm();
          return length > 1e-9 ? beyond * world.col(side).norm() / length : 0.0;
        };
        const double x = more(0), y = more(1);
        Box own;
        for (const Eigen::Vector2d &corner :
             Box{-x, -y, 1.0 + x, 1.0 + y}.corners())
          own.include((inside * to * corner.homogeneous()).head<2>());
        include(own);
      }
    }
    return box;
  }
  Box shownOf(const Group &group, const Eigen::Matrix3d &inside,
              bool withGlow) const {
    Box box = shownOf(group.items, inside);
    if (box.isEmpty())
      return box;
    const auto grow = [&](double by, const Eigen::Matrix3d &to) {
      by *= std::sqrt(std::abs(to.topLeftCorner<2, 2>().determinant()));
      if (std::isfinite(by))
        box = {box.left - by, box.top - by, box.right + by, box.bottom + by};
    };
    const PhLayer &layer = *group.layer;
    if (const auto *blur = layer.getEnabledComponent<PhBlurLayerComponent>())
      grow(3.0 * blur->sigma(), inside * flat(layer.worldMatrix()));
    if (const auto *glow = layer.getEnabledComponent<PhGlowLayerComponent>();
        withGlow && glow && glow->glows())
      grow(kGlowReach * _height, inside * flat(_toPixels).inverse());
    using Matte = PhPictureMix::Matte;
    const Matte mode = group.isCut ? group.how->matteMode() : Matte::None;
    if (mode != Matte::Alpha && mode != Matte::Luma)
      return box;
    const Box within = box.within(shownOf(group.matte, inside));
    return within.isEmpty() ? box : within;
  }

  // What there is to be seen of a group. Nothing where that is too small.
  std::optional<PhPictureMix::Extent> extentOf(const Group &group) const {
    const PhLayer &layer = *group.layer;
    const Eigen::Matrix3d world = flat(layer.worldMatrix());
    Eigen::Matrix3d fromPixels = (flat(_toPixels) * world).inverse();
    if (!fromPixels.allFinite())
      return std::nullopt;
    Box box = shownOf(group, world.inverse(), false);
    if (box.isEmpty()) {
      const PhRectf own = layer.localBounds();
      box = {own.min().x(), own.min().y(), own.max().x(), own.max().y()};
    }
    // From the middle.
    fromPixels(0, 2) -= (box.left + box.right) * 0.5;
    fromPixels(1, 2) -= (box.top + box.bottom) * 0.5;
    PhPictureMix::Extent extent;
    for (int i = 0; i < 6; ++i)
      extent.place[static_cast<size_t>(i)] =
          static_cast<float>(fromPixels(i / 3, i % 3));
    extent.width = static_cast<float>(box.right - box.left);
    extent.height = static_cast<float>(box.bottom - box.top);
    return extent;
  }

  // The edges and lights on their way over a group. Light does not change how
  // much of it there is.
  Passing passingOver(const Group &group) const {
    Passing passing;
    for (const auto *component : group.layer->allComponents()) {
      if (!component->isEnabled())
        continue;
      if (const auto *wipe =
              dynamic_cast<const PhWipeLayerComponent *>(component);
          wipe && !wipe->leavesAll()) {
        PhPictureMix::Wipe &made = passing.wipes.emplace_back();
        made.kind = wipe->kind();
        made.angle = wipe->angle();
        made.progress = wipe->progress();
        made.softness = wipe->softness();
        made.bands = wipe->bands();
        made.isReversed = wipe->reverse();
        made.isLeaving = wipe->leaving();
      }
      if (const auto *shine =
              dynamic_cast<const PhShineLayerComponent *>(component);
          shine && shine->shines() && !_covers) {
        PhPictureMix::Shine &made = passing.shines.emplace_back();
        made.angle = shine->angle();
        made.progress = shine->progress();
        made.band = shine->width();
        made.softness = shine->softness();
        const PhColor color = shine->color();
        const float strength = shine->intensity() * color.a;
        made.color = PhColor(color.r * strength, color.g * strength,
                             color.b * strength, 1.0f);
        made.dim = shine->dim();
      }
    }
    if (passing.isNone())
      return passing;
    const auto extent = extentOf(group);
    if (!extent)
      return {};
    for (PhPictureMix::Extent &each : passing.wipes)
      each = *extent;
    for (PhPictureMix::Extent &each : passing.shines)
      each = *extent;
    return passing;
  }

  // Whether a glow is worked out in it, whose reach goes by the size of the
  // picture.
  static bool glows(const Group &group) {
    const auto *glow = group.layer->getEnabledComponent<PhGlowLayerComponent>();
    return (glow && glow->glows()) ||
           std::ranges::any_of(group.items, [](const Item &item) {
             return item.group && glows(*item.group);
           });
  }

  // The group's own work on its picture, but for what is done as it is put over
  // what is under it. Answers whether what goes over it is among that.
  bool finish(const Group &group, Taken &picture, Area &area) {
    const auto pass = [&](const auto &work) {
      Taken into = take();
      Area spread = area;
      if (!into || !work(*picture, *into, spread))
        return;
      picture = std::move(into);
      area = spread;
    };
    if (auto *blur = group.layer->getEnabledComponent<PhBlurLayerComponent>())
      if (const float sigma = blur->sigma() * scaleOf(*group.layer);
          sigma >= 0.05f)
        pass([&](PhGpuTexture &from, PhGpuTexture &into, Area &spread) {
          return PhPictureMix::blur(_commands, from, into, sigma, &spread);
        });
    if (auto *glow = group.layer->getEnabledComponent<PhGlowLayerComponent>();
        glow && glow->glows() && !_covers) {
      // Only what is there glows, and what is lit does more.
      const bool isPassed = cut(group, false, true, picture);
      pass([&](PhGpuTexture &from, PhGpuTexture &into, Area &spread) {
        return glow->render(_commands, from, into, &spread);
      });
      return isPassed;
    }
    return false;
  }

  // Cut out by a matte that moves with it, and with what goes over it.
  bool cut(const Group &group, bool byMatte, bool isPassed, Taken &picture) {
    Passing passing;
    if (isPassed)
      passing = passingOver(group);
    if (!byMatte && passing.isNone())
      return true;
    Taken matte = byMatte ? matteOf(group, group.layer) : nullptr;
    Taken into = take();
    if ((byMatte && !matte) || !into)
      return false;
    PhGpuColorTargetInfo color;
    color.texture = into.get();
    color.clear = true;
    color.clearColor = into->clearColor();
    if (!open(color))
      return false;
    PhPictureMix::Mix mix;
    mix.picture = picture.get();
    if (byMatte)
      mix.matteMode = group.how->matteMode();
    mix.matte = matte.get();
    mix.wipes = passing.wipes;
    mix.shines = passing.shines;
    PhPictureMix::draw(_commands, mix, _format, PhGpuSampleCount::Count1);
    _commands.endRenderPass();
    picture = std::move(into);
    return true;
  }

  std::optional<Ready> drawGroup(const Group &group) {
    Ready ready;
    ready.group = &group;
    const PhLayer &layer = *group.layer;
    const bool isCutWithin =
        group.isCut && isWithin(group.how->matteLayer(), &layer);
    if (const auto *blur =
            layer.getEnabledComponent<PhMotionBlurLayerComponent>();
        blur && blur->moves()) {
      const Smear smear(*blur, isWithin(&layer, _smeared) ? _smeared : nullptr,
                        _toPixels);
      ready.picture = drawSmeared(group, smear, isCutWithin, ready.area);
    }
    const bool isCut = ready.picture && isCutWithin;
    // Where that cannot be done it is sharp.
    if (!ready.picture) {
      ready.picture = pictureOf(group.items, &ready.area);
      if (!ready.picture)
        return std::nullopt;
      if (!finish(group, ready.picture, ready.area))
        ready.passing = passingOver(group);
    }
    // One elsewhere has nothing to do with how this one moves.
    if (group.isCut && !isCut &&
        !(ready.matte = matteOf(group, isCutWithin ? _smeared : nullptr)))
      return std::nullopt;
    return ready;
  }

  // The picture of a group drawn out along its way, after what goes over it and
  // a matte that comes along.
  Taken drawSmeared(const Group &group, const Smear &smear, bool isCutWithin,
                    Area &area) {
    const Box bounds = boundsOf(group.items);
    // What is seen of it at any of the moments: with what is outside of the
    // target now and was inside.
    constexpr int kLooks = 8;
    Box seen;
    for (int i = 0; i <= kLooks; ++i)
      if (const auto moment = smear.at(static_cast<double>(i) / kLooks))
        for (const Eigen::Vector2d &corner : whole().corners())
          seen.include((*moment * corner.homogeneous()).head<2>());
    seen = bounds.isEmpty() ? whole() : seen.within(bounds);
    const double way = seen.isEmpty() ? 0.0 : smear.way(seen);

    // Room for that. ⚠️ Of one size, or each picture would be another for the
    // pool to keep.
    Drawing *by = this;
    std::optional<Drawing> wider;
    PhMatrix4f ortho = _ortho;
    double left = 0.0, top = 0.0;
    if (way >= kLeastWay && !seen.isEmpty() && !glows(group)) {
      const auto room = [](double before, double after, uint32_t &size) {
        before = std::max(before, 0.0);
        after = std::max(after, 0.0);
        if (before + after < 0.5)
          return 0.0;
        const uint32_t more = (size + 3) / 4;
        size += more;
        return std::floor(more * before / (before + after));
      };
      uint32_t width = _width, height = _height;
      left = room(-seen.left, seen.right - _width, width);
      top = room(-seen.top, seen.bottom - _height, height);
      if (width != _width || height != _height) {
        const double w = _width, h = _height;
        PhMatrix4f moved = PhMatrix4f::Identity();
        moved(0, 0) = static_cast<float>(w / width);
        moved(0, 3) = static_cast<float>((w + 2.0 * left) / width - 1.0);
        moved(1, 1) = static_cast<float>(h / height);
        moved(1, 3) = static_cast<float>(1.0 - (h + 2.0 * top) / height);
        ortho = moved * _ortho;
        by = &wider.emplace(_commands, width, height, _format, _samples, ortho,
                            _tools, _covers);
      }
    }

    Taken picture = by->pictureIn(group.layer, group.items, &area);
    if (!picture)
      return nullptr;
    const bool isPassed = by->finish(group, picture, area);
    if (!by->cut(group, isCutWithin, !isPassed, picture))
      return nullptr;
    if (way < kLeastWay)
      return picture;

    // A moment for each pixel of the way, `each` of them over a short part of
    // it. A long one is that drawn out once more, `times` one after the other.
    constexpr size_t kMost = PhPictureMix::kMostMoments;
    const auto moments = static_cast<size_t>(std::clamp(
        std::ceil(way) + 1.0, 2.0, static_cast<double>(kMost * kMost)));
    size_t each = moments, times = 1;
    if (moments > kMost) {
      each = static_cast<size_t>(
          std::ceil(std::sqrt(static_cast<double>(moments))));
      times = (moments + each - 1) / each;
    }
    const auto step = [&](size_t count, double from, double apart,
                          PhGpuTexture &source, PhGpuTexture &target) {
      // Where the target's own first pixel is in what is drawn into.
      const bool isRoomy =
          target.width() != _width || target.height() != _height;
      const double x = isRoomy ? left : 0.0, y = isRoomy ? top : 0.0;
      std::vector<PhPictureMix::Place> places;
      for (size_t i = 0; i < count; ++i)
        if (const auto moment =
                smear.at(from + apart * static_cast<double>(i))) {
          const Moment &m = *moment;
          const auto along = [&](int row, double to) {
            return static_cast<float>(m(row, 2) - m(row, 0) * x -
                                      m(row, 1) * y + to);
          };
          places.push_back({static_cast<float>(m(0, 0)),
                            static_cast<float>(m(0, 1)), along(0, left),
                            static_cast<float>(m(1, 0)),
                            static_cast<float>(m(1, 1)), along(1, top)});
        }
      // Where there is more of it than there was room for.
      std::array<bool, 4> goesOn;
      goesOn[0] = bounds.left + left < -0.5;
      goesOn[1] = bounds.top + top < -0.5;
      goesOn[2] = bounds.right + left > source.width() + 0.5;
      goesOn[3] = bounds.bottom + top > source.height() + 0.5;
      const Area on{0, 0, static_cast<int>(target.width()),
                    static_cast<int>(target.height())};
      area = std::ranges::find(goesOn, true) != goesOn.end()
                 ? on
                 : areaOf(area, places, on);
      return PhPictureMix::smear(_commands, source, target, places, count,
                                 goesOn, area);
    };
    const double part = 1.0 / static_cast<double>(times);
    const double apart = part / static_cast<double>(each);
    if (times > 1) {
      // Finer than 8 bits, or the steps between would show.
      Taken shorter = PhTexturePool::take(picture->width(), picture->height(),
                                          PhGpuTextureFormat::RGBA16F);
      if (!shorter || !step(each, 0.5 * apart, apart, *picture, *shorter))
        return nullptr;
      picture = std::move(shorter);
    }
    Taken into = take();
    const bool isDrawn =
        into && (times > 1 ? step(times, 0.0, part, *picture, *into)
                           : step(each, 0.5 * apart, apart, *picture, *into));
    return isDrawn ? into : nullptr;
  }

  // Where in `on` anything of `area` is seen at any of the moments.
  static Area areaOf(const Area &area,
                     const std::vector<PhPictureMix::Place> &places,
                     const Area &on) {
    if (area.empty())
      return {};
    // A pixel more all round, for what is between two of them.
    const Box wide{area.x0 - 1.0, area.y0 - 1.0, area.x1 + 1.0, area.y1 + 1.0};
    Box seen;
    for (const PhPictureMix::Place &place : places) {
      Eigen::Matrix2d turn;
      turn << place[0], place[1], place[3], place[4];
      const Eigen::Matrix2d back = turn.inverse();
      const Eigen::Vector2d from(place[2], place[5]);
      for (const Eigen::Vector2d &corner : wide.corners()) {
        const Eigen::Vector2d at = back * (corner - from);
        if (!at.allFinite())
          return on;
        seen.include(at);
      }
    }
    seen = seen.within({on.x0 - 1.0, on.y0 - 1.0, on.x1 + 1.0, on.y1 + 1.0});
    if (seen.isEmpty())
      return {};
    return Area{static_cast<int>(std::floor(seen.left)),
                static_cast<int>(std::floor(seen.top)),
                static_cast<int>(std::ceil(seen.right)),
                static_cast<int>(std::ceil(seen.bottom))}
        .cut(on);
  }

  // About how far a glow is seen, as a part of the height of the picture.
  static constexpr double kGlowReach = 0.08;
  // Shorter ways, in pixels, are none.
  static constexpr double kLeastWay = 0.25;

  PhGpuCommandBuffer &_commands;
  const PhMatrix4f &_ortho;
  PhMatrix4f _toPixels;
  PhLayerPainter::Tools &_tools;
  const Covers *_covers; // null: in their own colours
  size_t _canvases = 0;  // of them in use
  uint32_t _width, _height;
  PhGpuTextureFormat _format;
  PhGpuSampleCount _samples;
  // The layer that all being drawn is drawn out along the way of, if any.
  const PhLayer *_smeared = nullptr;
};

} // namespace

bool PhLayerPainter::draw(PhGpuCommandBuffer &commands, const Target &target,
                          const PhMatrix4f &ortho,
                          const std::vector<PhLayer *> &nodes, Tools &tools,
                          const Covers *covers) {
  if (!target.picture)
    return false;
  Plan plan(nodes);
  Surface on;
  on.picture = target.picture;
  on.samples = target.samples;
  on.clear = target.clear;
  on.isShown = true;
  Drawing drawing(commands, target, ortho, tools, covers);
  if (covers)
    return drawing.draw(on, plan.items);
  for (PhLayer *node : plan.all())
    for (auto *component : node->allComponents())
      if (component->isEnabled()) {
        PhStepProfile::Work work(*component, PhStepWork::Drawing);
        component->renderOffscreen2d(commands);
      }
  if (!tools.uploads)
    if (auto *gpu = PhEngine::instance().findSubsystem<PhGpuServer>();
        gpu && gpu->device())
      tools.uploads = gpu->device()->newUploads();
  if (tools.uploads) {
    for (PhLayer *node : plan.all())
      for (auto *component : node->allComponents())
        if (component->isEnabled() && component->draws2d()) {
          PhStepProfile::Work work(*component, PhStepWork::Drawing);
          component->upload2d(*tools.uploads);
        }
    tools.uploads->send();
  }
  PhTexturePool::dropUnused();
  return drawing.draw(on, plan.items);
}
