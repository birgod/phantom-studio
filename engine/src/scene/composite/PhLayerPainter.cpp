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
// Whole pixels of all there is to draw.
using Area = PhVectorCanvas2d::Box;
using PhPictureMix::Corner;

Corner cornerOf(const Area &part) { return {part.x0, part.y0}; }
Area shifted(const Area &area, int x, int y) {
  return {area.x0 + x, area.y0 + y, area.x1 + x, area.y1 + y};
}

// Something drawn on its own.
struct Picture {
  Taken texture;
  Area part; // what of all there is to draw it holds
  Area area; // where in that there is anything
  // Around `fine` there is only smooth light, and all of that is here
  // (PhBloom::Glow): `area` goes beyond the part then.
  Taken wide = nullptr;
  Area fine = {};
  explicit operator bool() const { return texture != nullptr; }
};

// What a picture has to have room for beside what is drawn into it.
struct Room {
  int around = 0; // pixels all round
  // Its first pixel is one of so many. ⚠️ At least 2: of two by two pixels the
  // GPU works out which mip to look at.
  int step = 2;
};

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
  Area part; // what of all there is to draw it holds
  Area area; // what of that has been drawn on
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
  Picture picture;
  Picture matte;
  Taken under; // as large as what it is put on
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

  Area all() const {
    return {0, 0, static_cast<int>(_width), static_cast<int>(_height)};
  }

  bool draw(Surface &on, const std::vector<Item> &items) {
    if (_covers)
      return drawCovers(on, items);
    std::optional<Ready> ready;
    // What was under the last one whose blend had to read that, and where
    // something has been drawn since: another one reads the same picture as
    // long as it is nowhere there.
    Taken under;
    std::vector<Area> since;
    size_t next = 0;
    for (;;) {
      const size_t from = next;
      while (next < items.size() && !isSeenGroup(items[next]))
        ++next;
      const auto run = std::span(items).subspan(from, next - from);
      const Group *then =
          next < items.size() ? items[next].group.get() : nullptr;
      const bool reads =
          then && then->how &&
          PhPictureMix::readsUnder(then->how->blendMode(), _format);
      const size_t canvases = _canvases, measures = _order.size();
      // Drawn first, to know where it is.
      std::optional<Ready> after;
      if (reads)
        after = drawGroup(*then);
      if (under && then) {
        if (ready)
          since.push_back(ready->picture.area);
        for (const Stretch &stretch : kept(run))
          since.push_back(stretch.area);
      }
      Taken fresh;
      if (after && (!under || std::ranges::any_of(since, [&](const Area &area) {
            return !area.cut(after->picture.area).empty();
          }))) {
        fresh = take(on.part);
        if (!fresh)
          return false;
      }
      // Nothing to draw yet, and nobody to look at it.
      const bool isIdle = then && !fresh && !ready && run.empty();
      if (!isIdle) {
        if (!drawRun(on, run, ready ? &*ready : nullptr, !then, fresh.get()))
          return false;
        if (fresh && !on.samples)
          _commands.blitTexture(*on.picture, *fresh, 0, 0, on.part.width(),
                                on.part.height(), fresh->clearColor());
      }
      forget(measures, canvases);
      ready.reset();
      if (!then)
        return true;
      if (fresh) {
        under = std::move(fresh);
        since.clear();
      }
      ready = reads ? std::move(after) : drawGroup(*then);
      if (ready && reads)
        ready->under = under;
      ++next;
    }
  }

private:
  static bool isSeenGroup(const Item &item) {
    return item.group != nullptr && item.layer->opacity() > 0.0f &&
           std::ranges::none_of(
               item.layer->eachComponent(), [](const auto *component) {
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
        ready->picture = pictureBy(all(), [&](Surface &own) {
          return drawRun(own, run, nullptr, true, nullptr);
        });
        if (!ready->picture)
          return false;
      }
      if (ready && !ready->picture.area.empty() &&
          !drawRun(on, {}, &*ready, false, nullptr))
        return false;
    }
    return drawRun(on, {}, nullptr, true, nullptr);
  }

  Taken take(const Area &part,
             PhGpuSampleCount samples = PhGpuSampleCount::Count1) const {
    return PhTexturePool::take(static_cast<uint32_t>(part.width()),
                               static_cast<uint32_t>(part.height()), _format,
                               samples);
  }

  // The part of it all a picture is to be of that has something in `area` and
  // room around that. There is a pixel of nothing at each of its edges that is
  // not one of it all. ⚠️ Of few sizes, or each picture would be another for the
  // pool to keep: all of it, a half, a quarter or an eighth, each way.
  Area partFor(const Area &area, const Room &room = {}) const {
    if (area.empty())
      return partFor({0, 0, 1, 1}, room);
    const auto side = [&](int first, int last, int size) {
      const int from = std::max(first - room.around - 1, 0);
      const int to = std::min(last + room.around + 1, size);
      // For one at the far edge to begin at a step too.
      constexpr int kEven = 16;
      for (int halved = 3; halved > 0; --halved) {
        const int most = size - (size + (1 << halved) - 1) / (1 << halved);
        const int length = size - most / kEven * kEven;
        const int at = std::min(from - from % room.step, size - length);
        if (at + length >= to)
          return std::pair(at, at + length);
      }
      return std::pair(0, size);
    };
    const auto [x0, x1] = side(area.x0, area.x1, static_cast<int>(_width));
    const auto [y0, y1] = side(area.y0, area.y1, static_cast<int>(_height));
    return {x0, y0, x1, y1};
  }

  // Neighbours that are drawn alike: paths, or anything else.
  struct Stretch {
    PhVectorCanvas2d *paths = nullptr;
    std::vector<PhLayerComponent *> components;
    Area area;                 // where they draw
    bool isBesidePaths = true; // may be in one pass with some
    bool wantsStencil = false; // and would rather be in one like that
  };

  // Which of `items` go together. What paths there are is taken down. Where
  // anything else draws is asked for `exactly`, or it is said to be anywhere.
  std::vector<Stretch> stretchesOf(std::span<const Item> items, bool exactly) {
    std::vector<Stretch> found;
    PhVectorCanvas2d *next = nullptr; // nothing is on it yet
    for (const Item &item : items) {
      if (item.group) // one that is faded to nothing
        continue;
      for (auto *component : item.layer->eachComponent()) {
        if (!component->isEnabled() || !component->draws2d())
          continue;
        PhStepProfile::Work work(*component, PhStepWork::Drawing);
        const bool goesOn = !found.empty() && found.back().paths;
        if (!goesOn && !next)
          next = takeCanvas();
        if (component->drawPaths2d(goesOn ? *found.back().paths : *next,
                                   _toPixels)) {
          if (!goesOn)
            found.emplace_back().paths = std::exchange(next, nullptr);
          found.back().components.push_back(component);
          continue;
        }
        const bool isBeside = component->drawsBesidePaths2d();
        if (found.empty() || goesOn || found.back().isBesidePaths != isBeside)
          found.emplace_back().isBesidePaths = isBeside;
        found.back().components.push_back(component);
        if (isBeside && component->wantsStencil2d())
          found.back().wantsStencil = true;
        found.back().area = found.back().area.with(
            exactly ? pixelsOf(component->drawnWithin2d(_toPixels)) : all());
      }
    }
    if (next)
      --_canvases;
    for (Stretch &stretch : found)
      if (const auto *paths = stretch.paths)
        for (const auto &op : paths->pass(paths->passCount() - 1).ops)
          stretch.area = stretch.area.with(op.box);
    return found;
  }

  Area pixelsOf(const std::optional<PhRectf> &within) const {
    if (!within)
      return all();
    const PhVector2f from = within->min(), to = within->max();
    const auto pixel = [](float at, uint32_t size) {
      return static_cast<int>(
          std::clamp(at, -1.0f, static_cast<float>(size) + 1.0f));
    };
    // What is as thin as nothing is nothing, and else a pixel more all round.
    if (!(from.x() < to.x() && from.y() < to.y()))
      return {};
    return Area{pixel(std::floor(from.x()) - 1.0f, _width),
                pixel(std::floor(from.y()) - 1.0f, _height),
                pixel(std::ceil(to.x()) + 1.0f, _width),
                pixel(std::ceil(to.y()) + 1.0f, _height)}
        .cut(all());
  }

  // Where `items` draw. Their stretches are kept for when they do.
  Area measured(const std::vector<Item> &items) {
    Area area;
    for (size_t next = 0; next < items.size();) {
      if (isSeenGroup(items[next])) {
        area = area.with(measured(*items[next++].group));
        continue;
      }
      const size_t from = next;
      while (next < items.size() && !isSeenGroup(items[next]))
        ++next;
      for (const Stretch &stretch :
           kept(std::span(items).subspan(from, next - from)))
        area = area.with(stretch.area);
    }
    return area;
  }
  // The stretches of neighbours, for when they are drawn.
  std::span<const Stretch> kept(std::span<const Item> items) {
    if (items.empty())
      return {};
    auto [at, isNew] = _measured.try_emplace(items.data());
    if (isNew) {
      _order.push_back(items.data());
      at->second = stretchesOf(items, true);
    }
    return at->second;
  }
  // Those that came after the first `measures`, with their canvases.
  void forget(size_t measures, size_t canvases) {
    for (; _order.size() > measures; _order.pop_back())
      _measured.erase(_order.back());
    _canvases = canvases;
  }
  // As drawGroup() leaves it.
  Area measured(const Group &group) {
    const PhLayer &layer = *group.layer;
    const auto *moving =
        layer.getEnabledComponent<PhMotionBlurLayerComponent>();
    const auto *glow = layer.getEnabledComponent<PhGlowLayerComponent>();
    if ((moving && moving->moves()) || (glow && glow->glows()))
      return all();
    const Area area = measured(group.items);
    const int by = roomOf(group).around;
    return area.empty()
               ? area
               : Area{area.x0 - by, area.y0 - by, area.x1 + by, area.y1 + by}
                     .cut(all());
  }

  // How far out of focus a group is, in pixels.
  float sigmaOf(const Group &group) const {
    const auto *blur = group.layer->getEnabledComponent<PhBlurLayerComponent>();
    const float sigma = blur ? blur->sigma() * scaleOf(*group.layer) : 0.0f;
    return sigma >= 0.05f ? sigma : 0.0f;
  }
  // What finish() takes. A blur is worked out on smaller pictures, whose pixels
  // are to be those of one of it all.
  Room roomOf(const Group &group) const {
    const float sigma = sigmaOf(group);
    return sigma > 0.0f ? Room{PhPictureMix::blurReach(sigma), 16} : Room{};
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
    std::vector<Stretch> stretches;
    if (const auto known = items.empty() || _covers
                               ? _measured.end()
                               : _measured.find(items.data());
        known != _measured.end()) {
      stretches = std::move(known->second);
      _measured.erase(known);
    } else {
      stretches = stretchesOf(items, false);
    }
    if (stretches.empty())
      stretches.emplace_back();
    // ⚠️ As few passes as there can be: each takes as long as many layers do.
    for (size_t from = 0, to = 0; from < stretches.size(); from = to) {
      bool hasPaths = false, isBeside = true;
      for (; to < stretches.size(); ++to) {
        const bool paths =
            hasPaths || stretches[to].paths || stretches[to].wantsStencil;
        const bool beside = isBeside && stretches[to].isBesidePaths;
        if (paths && !beside)
          break;
        hasPaths = paths;
        isBeside = beside;
      }
      const bool ends = to == stretches.size();
      if (!drawPass(on, std::span(stretches).subspan(from, to - from),
                    from == 0 ? ready : nullptr,
                    targetOf(on, last && ends, ends ? under : nullptr)))
        return false;
    }
    _canvases = before;
    return true;
  }

  bool drawPass(Surface &on, std::span<const Stretch> stretches,
                const Ready *ready, const PhGpuColorTargetInfo &color) {
    std::vector<const PhVectorCanvas2d *> pictures;
    for (const Stretch &stretch : stretches)
      if (stretch.paths)
        pictures.push_back(stretch.paths);
    // Where the renderer has no way to, they are drawn as anything else is.
    PhGpuTexture *noted =
        pictures.empty()
            ? nullptr
            : _tools.paths.begin(_commands, pictures, *color.texture, &on.part);
    const bool hasPictures = noted != nullptr;
    if (!noted && std::ranges::any_of(stretches, &Stretch::wantsStencil))
      noted = PhVectorRenderer2d::stencilFor(*color.texture);
    const PhGpuDepthStencilTargetInfo stencil =
        PhVectorRenderer2d::stencilTarget(noted);
    const bool isOpen =
        open(color, on.part, stencil.texture ? &stencil : nullptr);
    if (isOpen) {
      if (ready) {
        show(on, *ready);
        on.area = on.area.with(ready->picture.area.cut(on.part));
      }
      const PhMatrix4f ortho = orthoOf(on.part);
      for (const Stretch &stretch : stretches) {
        if (stretch.paths && hasPictures) {
          _tools.paths.drawNext(_commands);
          _commands.setScissor({0, 0, on.part.width(), on.part.height()});
        } else {
          for (PhLayerComponent *component : stretch.components) {
            PhStepProfile::Work work(*component, PhStepWork::Drawing);
            component->render2d(_commands, ortho, _format);
          }
        }
        on.area = on.area.with(stretch.area.cut(on.part));
      }
      _commands.endRenderPass();
      on.isBegun = true;
    }
    if (hasPictures)
      _tools.paths.end();
    return isOpen;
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

  bool open(const PhGpuColorTargetInfo &color, const Area &part,
            const PhGpuDepthStencilTargetInfo *stencil = nullptr) {
    if (!_commands.beginRenderPass(&color, 1, stencil))
      return false;
    _commands.setViewport({0.0f, 0.0f, static_cast<float>(part.width()),
                           static_cast<float>(part.height())});
    _commands.setScissor({0, 0, part.width(), part.height()});
    return true;
  }

  // From the scene's places to the NDC of a part of it all: each comes out on
  // the same pixel.
  PhMatrix4f orthoOf(const Area &part) const {
    if (part == all())
      return _ortho;
    const double w = _width, h = _height;
    const double width = part.width(), height = part.height();
    PhMatrix4f to = PhMatrix4f::Identity();
    to(0, 0) = static_cast<float>(w / width);
    to(0, 3) = static_cast<float>((w - 2.0 * part.x0) / width - 1.0);
    to(1, 1) = static_cast<float>(h / height);
    to(1, 3) = static_cast<float>(1.0 - (h - 2.0 * part.y0) / height);
    return to * _ortho;
  }

  void show(const Surface &on, const Ready &ready) {
    const Area area = ready.picture.area.cut(on.part);
    if (area.empty())
      return;
    PhPictureMix::Mix mix;
    mix.at = cornerOf(on.part);
    mix.picture = ready.picture.texture.get();
    mix.pictureAt = cornerOf(ready.picture.part);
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
        mix.matte = ready.matte.texture.get();
        mix.matteAt = cornerOf(ready.matte.part);
      }
    }
    mix.under = ready.under.get();
    mix.wipes = ready.passing.wipes;
    mix.shines = ready.passing.shines;
    const auto drawIn = [&](const Area &seen) {
      if (seen.empty())
        return;
      _commands.setScissor({seen.x0 - on.part.x0, seen.y0 - on.part.y0,
                            seen.width(), seen.height()});
      PhPictureMix::draw(_commands, mix, _format, _samples);
    };
    if (const Picture &picture = ready.picture; picture.wide) {
      drawIn(area.cut(picture.fine));
      mix.picture = picture.wide.get();
      mix.lit = {_width, _height};
      mix.without = picture.fine;
    }
    drawIn(area);
    _commands.setScissor({0, 0, on.part.width(), on.part.height()});
  }

  // Of `items`, on nothing, no larger than it takes. None when it could not be
  // drawn.
  Picture pictureOf(const std::vector<Item> &items, const Room &room = {}) {
    const size_t canvases = _canvases, measures = _order.size();
    const Area part = _covers ? all() : partFor(measured(items), room);
    Picture made =
        pictureBy(part, [&](Surface &on) { return draw(on, items); });
    forget(measures, canvases);
    return made;
  }
  template <typename Draw>
  Picture pictureBy(const Area &part, const Draw &draw) {
    Taken picture = take(part);
    Taken samples =
        _samples == PhGpuSampleCount::Count1 ? nullptr : take(part, _samples);
    if (!picture || (!samples && _samples != PhGpuSampleCount::Count1))
      return {};
    Surface on;
    on.picture = picture.get();
    on.samples = samples.get();
    on.part = part;
    if (!draw(on))
      return {};
    return {std::move(picture), part, on.area};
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
  Picture pictureIn(const PhLayer *layer, const std::vector<Item> &items,
                    const Room &room = {}) {
    const PhLayer *const before = std::exchange(_smeared, layer);
    Picture picture = pictureOf(items, room);
    _smeared = before;
    return picture;
  }

  // What cuts a group out, in its own colours. Moving with `layer`.
  Picture matteOf(const Group &group, const PhLayer *layer) {
    const Covers *const before = std::exchange(_covers, nullptr);
    Picture picture = pictureIn(layer, group.matte);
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
  // what is under it. Answers whether what goes over it is among that. A glow
  // may come in two parts where the picture is only shown after that.
  bool finish(const Group &group, Picture &picture, bool isShownNext) {
    if (const float sigma = sigmaOf(group); sigma > 0.0f) {
      const Corner at = cornerOf(picture.part);
      Area spread = shifted(picture.area, -at.x, -at.y);
      if (Taken into = take(picture.part);
          into && PhPictureMix::blur(_commands, *picture.texture, *into, sigma,
                                     &spread))
        picture = {std::move(into), picture.part, shifted(spread, at.x, at.y)};
    }
    if (auto *glow = group.layer->getEnabledComponent<PhGlowLayerComponent>();
        glow && glow->glows() && !_covers) {
      // Only what is there glows, and what is lit does more.
      const bool isPassed = cut(group, false, true, picture);
      if (isShownNext && lightNear(*glow, picture))
        return isPassed;
      // How far it goes is by how large it all is.
      Area spread = picture.area;
      if (Taken into = take(all());
          into && glow->render(_commands, *picture.texture, *into, &spread,
                               cornerOf(picture.part)))
        picture = {std::move(into), all(), spread};
      return isPassed;
    }
    return false;
  }

  bool lightNear(PhGlowLayerComponent &glow, Picture &picture) {
    PhBloom::Glow light{.area = picture.area,
                        .fine =
                            PhBloom::nearOf(picture.area, {_width, _height})};
    const Area part = partFor(light.fine);
    // Most of it is near.
    if (light.fine.empty() || (part.width() == static_cast<int>(_width) &&
                               part.height() == static_cast<int>(_height)))
      return false;
    Taken into = take(part);
    if (!into || !glow.renderNear(
                     _commands, {picture.texture.get(), cornerOf(picture.part)},
                     {into.get(), cornerOf(part)}, {_width, _height}, light))
      return false;
    picture = {std::move(into), part, light.area, std::move(light.wide),
               light.fine};
    return true;
  }

  // Cut out by a matte that moves with it, and with what goes over it.
  bool cut(const Group &group, bool byMatte, bool isPassed, Picture &picture) {
    Passing passing;
    if (isPassed)
      passing = passingOver(group);
    if (!byMatte && passing.isNone())
      return true;
    const Picture matte = byMatte ? matteOf(group, group.layer) : Picture{};
    Taken into = take(picture.part);
    if ((byMatte && !matte) || !into)
      return false;
    PhGpuColorTargetInfo color;
    color.texture = into.get();
    color.clear = true;
    color.clearColor = into->clearColor();
    if (!open(color, picture.part))
      return false;
    PhPictureMix::Mix mix;
    mix.at = mix.pictureAt = cornerOf(picture.part);
    mix.picture = picture.texture.get();
    if (byMatte)
      mix.matteMode = group.how->matteMode();
    mix.matte = matte.texture.get();
    mix.matteAt = cornerOf(matte.part);
    mix.wipes = passing.wipes;
    mix.shines = passing.shines;
    PhPictureMix::draw(_commands, mix, _format, PhGpuSampleCount::Count1);
    _commands.endRenderPass();
    picture.texture = std::move(into);
    if (byMatte)
      cutArea(group, matte, picture.area);
    return true;
  }

  // Most mattes leave nothing where they have nothing.
  static void cutArea(const Group &group, const Picture &matte, Area &area) {
    using Matte = PhPictureMix::Matte;
    const Matte mode = group.how->matteMode();
    if (mode == Matte::Alpha || mode == Matte::Luma)
      area = area.cut(matte.area);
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
      ready.picture = drawSmeared(group, smear, isCutWithin);
    }
    const bool isCut = ready.picture && isCutWithin;
    // Where that cannot be done it is sharp.
    if (!ready.picture) {
      ready.picture = pictureOf(group.items, roomOf(group));
      if (!ready.picture)
        return std::nullopt;
      if (!finish(group, ready.picture, true))
        ready.passing = passingOver(group);
    }
    if (ready.picture.area.empty())
      return std::nullopt;
    // One elsewhere has nothing to do with how this one moves.
    if (group.isCut && !isCut) {
      ready.matte = matteOf(group, isCutWithin ? _smeared : nullptr);
      if (!ready.matte)
        return std::nullopt;
      cutArea(group, ready.matte, ready.picture.area);
    }
    return ready;
  }
  // The picture of a group drawn out along its way, after what goes over it and
  // a matte that comes along.
  Picture drawSmeared(const Group &group, const Smear &smear,
                      bool isCutWithin) {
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
    // pool to keep (partFor).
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
        const int x = -static_cast<int>(left), y = -static_cast<int>(top);
        ortho = orthoOf(
            {x, y, x + static_cast<int>(width), y + static_cast<int>(height)});
        by = &wider.emplace(_commands, width, height, _format, _samples, ortho,
                            _tools, _covers);
        by->_canvases = _canvases; // those before are in use
      }
    }

    Picture picture =
        by->pictureIn(group.layer, group.items, by->roomOf(group));
    if (!picture)
      return {};
    const bool isPassed = by->finish(group, picture, false);
    if (!by->cut(group, isCutWithin, !isPassed, picture))
      return {};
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
                          const Picture &source, const Drawing &target,
                          PhGpuTextureFormat format) -> Picture {
      // Where the target's own first pixel is in what is drawn into.
      const bool isRoomy = &target != this;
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
      goesOn[2] = bounds.right + left > by->_width + 0.5;
      goesOn[3] = bounds.bottom + top > by->_height + 0.5;
      const Area area = std::ranges::find(goesOn, true) != goesOn.end()
                            ? target.all()
                            : areaOf(source.area, places, target.all());
      const Area part = target.partFor(area);
      Taken into =
          PhTexturePool::take(static_cast<uint32_t>(part.width()),
                              static_cast<uint32_t>(part.height()), format);
      // From a pixel of the one part to one of the other.
      for (PhPictureMix::Place &place : places)
        for (const size_t row : {size_t{0}, size_t{3}})
          place[row + 2] = static_cast<float>(
              static_cast<double>(place[row]) * part.x0 +
              static_cast<double>(place[row + 1]) * part.y0 + place[row + 2] -
              (row == 0 ? source.part.x0 : source.part.y0));
      if (!into ||
          !PhPictureMix::smear(_commands, *source.texture, *into, places, count,
                               goesOn, shifted(area, -part.x0, -part.y0)))
        return {};
      return {std::move(into), part, area};
    };
    const double share = 1.0 / static_cast<double>(times);
    const double apart = share / static_cast<double>(each);
    if (times == 1)
      return step(each, 0.5 * apart, apart, picture, *this, _format);
    // Finer than 8 bits, or the steps between would show.
    picture = step(each, 0.5 * apart, apart, picture, *by,
                   PhGpuTextureFormat::RGBA16F);
    return picture ? step(times, 0.0, share, picture, *this, _format)
                   : Picture{};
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
  // Of neighbours in a group, by the first of them, until they are drawn. And
  // those in the order they came.
  std::unordered_map<const Item *, std::vector<Stretch>> _measured;
  std::vector<const Item *> _order;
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
  on.part = drawing.all();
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
      for (auto *component : node->eachComponent())
        if (component->isEnabled() && component->draws2d()) {
          PhStepProfile::Work work(*component, PhStepWork::Drawing);
          component->upload2d(*tools.uploads);
        }
    tools.uploads->send();
  }
  PhTexturePool::dropUnused();
  return drawing.draw(on, plan.items);
}
