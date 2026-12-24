#include "scene/composite/PhLayerPainter.hpp"

#include "core/PhStepProfile.hpp"
#include "gpu/PhGpuCommandBuffer.hpp"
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

#include <algorithm>
#include <cmath>
#include <memory>
#include <optional>
#include <set>
#include <unordered_map>
#include <utility>

namespace {

using Blend = PhPictureMix::Blend;
using Taken = PhTexturePool::Taken;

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
};

// A group as a picture, to be put over what is under it.
struct Ready {
  const Group *group = nullptr;
  Taken picture;
  Taken matte;
  Taken under;
};

class Drawing {
public:
  Drawing(PhGpuCommandBuffer &commands, const PhLayerPainter::Target &target,
          const PhMatrix4f &ortho)
      : _commands(commands), _ortho(ortho), _width(target.picture->width()),
        _height(target.picture->height()), _format(target.picture->format()),
        _samples(target.samples ? target.samples->sampleCount()
                                : PhGpuSampleCount::Count1) {}

  bool draw(Surface &on, const std::vector<Item> &items) {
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
        if (!open(on, !then, under.get()))
          return false;
        if (ready)
          show(*ready);
        for (size_t i = from; i < next; ++i)
          drawOne(items[i]);
        _commands.endRenderPass();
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
    return item.group != nullptr && item.layer->opacity() > 0.0f;
  }

  Taken take(PhGpuSampleCount samples = PhGpuSampleCount::Count1) const {
    return PhTexturePool::take(_width, _height, _format, samples);
  }

  // `last`: its picture is done with this pass. Else more is drawn on it, and
  // `under` gets what there is by then.
  bool open(Surface &on, bool last, PhGpuTexture *under) {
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
    if (!_commands.beginRenderPass(&color, 1, nullptr))
      return false;
    on.isBegun = true;
    _commands.setViewport(
        {0.0f, 0.0f, static_cast<float>(_width), static_cast<float>(_height)});
    _commands.setScissor(
        {0, 0, static_cast<int>(_width), static_cast<int>(_height)});
    return true;
  }

  void drawOne(const Item &item) {
    if (item.group) // one that is faded to nothing
      return;
    for (auto *component : item.layer->allComponents())
      if (component->isEnabled()) {
        PhStepProfile::Work work(*component, PhStepWork::Drawing);
        component->render2d(_commands, _ortho, _format);
      }
  }

  void show(const Ready &ready) {
    PhPictureMix::Mix mix;
    mix.picture = ready.picture.get();
    mix.opacity = ready.group->layer->opacity();
    if (const auto *how = ready.group->how) {
      mix.blend = how->blendMode();
      if (ready.matte) {
        mix.matteMode = how->matteMode();
        mix.matte = ready.matte.get();
      }
    }
    mix.under = ready.under.get();
    PhPictureMix::draw(_commands, mix, _format, _samples);
  }

  // Of `items`, on nothing. Null when it could not be drawn.
  Taken pictureOf(const std::vector<Item> &items) {
    Taken picture = take();
    Taken samples =
        _samples == PhGpuSampleCount::Count1 ? nullptr : take(_samples);
    if (!picture || (!samples && _samples != PhGpuSampleCount::Count1))
      return nullptr;
    Surface on;
    on.picture = picture.get();
    on.samples = samples.get();
    return draw(on, items) ? picture : nullptr;
  }

  // Pixels of the target for each of the layer's.
  float scaleOf(const PhLayer &layer) const {
    const Eigen::Matrix4f to = (_ortho * layer.worldMatrix()).toEigen();
    const float area = std::abs(to.topLeftCorner<2, 2>().determinant()) *
                       static_cast<float>(_width) *
                       static_cast<float>(_height) * 0.25f;
    return std::sqrt(area);
  }

  std::optional<Ready> drawGroup(const Group &group) {
    Ready ready;
    ready.group = &group;
    ready.picture = pictureOf(group.items);
    if (!ready.picture)
      return std::nullopt;
    const auto pass = [&](const auto &work) {
      Taken into = take();
      if (into && work(*ready.picture, *into))
        ready.picture = std::move(into);
    };
    if (auto *blur = group.layer->getEnabledComponent<PhBlurLayerComponent>())
      if (const float sigma = blur->sigma() * scaleOf(*group.layer);
          sigma >= 0.05f)
        pass([&](PhGpuTexture &from, PhGpuTexture &into) {
          return PhPictureMix::blur(_commands, from, into, sigma);
        });
    if (auto *glow = group.layer->getEnabledComponent<PhGlowLayerComponent>();
        glow && glow->glows())
      pass([&](PhGpuTexture &from, PhGpuTexture &into) {
        return glow->render(_commands, from, into);
      });
    if (group.isCut && !(ready.matte = pictureOf(group.matte)))
      return std::nullopt;
    return ready;
  }

  PhGpuCommandBuffer &_commands;
  const PhMatrix4f &_ortho;
  uint32_t _width, _height;
  PhGpuTextureFormat _format;
  PhGpuSampleCount _samples;
};

} // namespace

bool PhLayerPainter::draw(PhGpuCommandBuffer &commands, const Target &target,
                          const PhMatrix4f &ortho,
                          const std::vector<PhLayer *> &nodes) {
  if (!target.picture)
    return false;
  Plan plan(nodes);
  for (PhLayer *node : plan.all())
    for (auto *component : node->allComponents())
      if (component->isEnabled()) {
        PhStepProfile::Work work(*component, PhStepWork::Drawing);
        component->renderOffscreen2d(commands);
      }
  PhTexturePool::dropUnused();
  Surface on;
  on.picture = target.picture;
  on.samples = target.samples;
  on.clear = target.clear;
  on.isShown = true;
  return Drawing(commands, target, ortho).draw(on, plan.items);
}
