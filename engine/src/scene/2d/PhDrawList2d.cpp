#include "scene/2d/PhDrawList2d.hpp"

#include "core/PhObjectChanges.hpp"
#include "core/PhRef.hpp"
#include "gpu/PhGpuTexture.hpp"
#include "resource/texture/PhTextureResource.hpp"
#include "scene/2d/PhComponent2d.hpp"
#include "scene/2d/PhNode2d.hpp"
#include "scene/2d/PhScene2d.hpp"
#include "scene/2d/components/PhColliderComponent2d.hpp"
#include "scene/2d/components/PhSpriteComponent2d.hpp"
#include "scene/PhSerialPlaces.hpp"

#include <algorithm>
#include <cmath>
#include <mutex>
#include <numeric>
#include <optional>
#include <typeinfo>
#include <unordered_map>

namespace {

constexpr uint32_t kNone = ~0u;

struct Box {
  float left = 0.0f, low = 0.0f, right = 0.0f, high = 0.0f;

  static Box of(const PhRectf &rect) {
    const PhVector2f lo = rect.min(), hi = rect.max();
    return {lo.x(), lo.y(), hi.x(), hi.y()};
  }
  PhRectf rect() const {
    return PhRectf::fromMinMax({left, low}, {right, high});
  }
  // Not where that cannot be said, of one that is nowhere.
  bool isApartFrom(const Box &other) const {
    return right < other.left || left > other.right || high < other.low ||
           low > other.high;
  }
  Box widened(float by) const {
    return {left - by, low - by, right + by, high + by};
  }
  void add(const Box &other) {
    left = std::min(left, other.left);
    low = std::min(low, other.low);
    right = std::max(right, other.right);
    high = std::max(high, other.high);
  }
};

// The part of the world that is seen, or a little more.
std::optional<Box> seenBy(const PhMatrix4f &m) {
  const float det = m(0, 0) * m(1, 1) - m(0, 1) * m(1, 0);
  if (!std::isfinite(1.0f / det) || m(3, 0) != 0.0f || m(3, 1) != 0.0f ||
      m(3, 3) != 1.0f)
    return std::nullopt;
  const float x = (m(0, 1) * m(1, 3) - m(1, 1) * m(0, 3)) / det;
  const float y = (m(1, 0) * m(0, 3) - m(0, 0) * m(1, 3)) / det;
  const float halfWidth =
      (std::fabs(m(1, 1)) + std::fabs(m(0, 1))) / std::fabs(det);
  const float halfHeight =
      (std::fabs(m(0, 0)) + std::fabs(m(1, 0))) / std::fabs(det);
  const Box box{x - halfWidth, y - halfHeight, x + halfWidth, y + halfHeight};
  // Far from the middle of the world places are rounded more.
  return box.widened(0.01f * std::max(halfWidth, halfHeight) +
                     1e-5f * std::max(std::fabs(x), std::fabs(y)));
}

// No script has a say in what is asked here.
template <typename T> bool isJust(const PhObject &object) {
  return typeid(object) == typeid(T);
}

} // namespace

PhRectf phWorldRect(const PhMatrix4f &world, const PhRectf &local) {
  const auto at = [&](float x, float y) -> PhVector2f {
    return {world(0, 0) * x + world(0, 1) * y + world(0, 3),
            world(1, 0) * x + world(1, 1) * y + world(1, 3)};
  };
  const PhVector2f lo = local.min(), hi = local.max();
  PhRectf bounds(at(lo.x(), lo.y()), PhVector2f(0.0f, 0.0f));
  bounds.expand(at(hi.x(), lo.y()));
  bounds.expand(at(hi.x(), hi.y()));
  bounds.expand(at(lo.x(), hi.y()));
  return bounds;
}

struct PhDrawList2d::Impl {
  struct Item {
    PhComponent2d *component = nullptr;
    uint32_t node = 0;
    uint32_t picture = kNone;
    int order = 0;
    bool draws = false;
    bool hasGizmo = false;
    // It tells of each change of what it covers, so that the box holds. Else
    // it is to be asked itself.
    bool isKnown = false;
    bool hasBox = false;
    Box box; // in the world
  };
  struct Node {
    PhNode2d *node = nullptr;
    uint32_t above = kNone;
    uint32_t end = 0; // one past the last that is under it
    uint32_t firstItem = 0, endItem = 0;
    PhMatrix4f world;
  };
  // A texture becomes another size without a word: as it is read, or as a
  // video goes on to the next.
  struct Picture {
    PhRef<PhTextureResource> texture;
    PhVector2i size{0, 0};
    bool isOther = false; // of another size than it was
  };
  struct Place {
    uint32_t at = 0;
    bool isNode = false;
  };

  std::mutex mutex;
  bool isMade = false;
  uint64_t tree = 0, state = 0;
  uint64_t changesUntil = 0;

  std::vector<Node> nodes;       // in tree order
  std::vector<Item> items;       // likewise
  std::vector<uint32_t> ordered; // of those, as they are drawn
  bool isOrdered = false;
  std::vector<uint32_t> unknown; // those that are drawn
  std::vector<Picture> pictures;
  std::vector<uint32_t> pictured; // an item for each of those
  bool isPictured = false;
  std::unordered_map<const PhTextureResource *, uint32_t> pictureOf;
  std::vector<uint64_t> changed;
  // By PhObject::serial, once something is looked for.
  PhSerialPlaces places;
  std::vector<Place> placeOf;

  // --------------------------------------------------------------------------

  void add(PhNode2d &node, uint32_t above) {
    const auto at = static_cast<uint32_t>(nodes.size());
    {
      Node &own = nodes.emplace_back();
      own.node = &node;
      own.above = above;
      own.world = worldOf(own);
      own.firstItem = static_cast<uint32_t>(items.size());
    }
    for (auto *component : node.eachComponent()) {
      if (!component || !component->isEnabled())
        continue;
      Item &item = items.emplace_back();
      item.component = component;
      item.node = at;
      item.draws = component->answersTo(PhNode::Pass::Draw);
      item.hasGizmo = component->answersTo(PhNode::Pass::Gizmo);
      look(item);
    }
    nodes[at].endItem = static_cast<uint32_t>(items.size());
    for (size_t i = 0; i < node.childCount(); ++i)
      if (PhNode2d *child = node.getChild(i); child->isShown())
        add(*child, at);
    nodes[at].end = static_cast<uint32_t>(nodes.size());
  }

  PhMatrix4f worldOf(const Node &node) const {
    return node.above == kNone
               ? node.node->worldMatrix()
               : nodes[node.above].world * node.node->localMatrix();
  }

  void look(Item &item) {
    const auto *sprite =
        isJust<PhSpriteComponent2d>(*item.component)
            ? static_cast<PhSpriteComponent2d *>(item.component)
            : nullptr;
    // The parts of a sheet differ in size, and it plays without a word.
    item.isKnown = sprite ? !sprite->sheet()
                          : isJust<PhColliderComponent2d>(*item.component);
    if (const uint32_t picture = sprite ? pictureFor(sprite->texture()) : kNone;
        picture != item.picture) {
      item.picture = picture;
      isPictured = false;
    }
    if (const int order = item.component->sortingOrder(); order != item.order) {
      item.order = order;
      isOrdered = false;
    }
    measure(item);
  }

  void measure(Item &item) {
    item.hasBox = false;
    if (!item.isKnown)
      return;
    const auto local = item.component->localBounds();
    item.hasBox = local.has_value();
    if (local)
      item.box = Box::of(phWorldRect(nodes[item.node].world, *local));
  }

  uint32_t pictureFor(const PhRef<PhTextureResource> &texture) {
    const PhTextureResource *of = texture.get();
    if (!of)
      return kNone;
    const auto [found, isNew] =
        pictureOf.try_emplace(of, static_cast<uint32_t>(pictures.size()));
    if (isNew)
      pictures.emplace_back();
    // ⚠️ Another may be where one was that is gone.
    if (Picture &picture = pictures[found->second]; picture.texture.get() != of)
      picture = {texture, sizeOf(texture)};
    return found->second;
  }
  static PhVector2i sizeOf(const PhRef<PhTextureResource> &texture) {
    PhTextureResource *of = texture.get();
    const PhGpuTexture *gpu = of ? of->gpuTexture() : nullptr;
    return gpu && gpu->isValid() ? PhVector2i(static_cast<int>(gpu->width()),
                                              static_cast<int>(gpu->height()))
                                 : PhVector2i(0, 0);
  }

  void make(const PhScene2d &scene) {
    nodes.clear();
    items.clear();
    unknown.clear();
    pictures.clear();
    pictureOf.clear();
    placeOf.clear();
    isOrdered = false;
    isPictured = false;
    if (auto *root = const_cast<PhNode2d *>(scene.rootNode());
        root && root->isShown())
      add(*root, kNone);
    for (uint32_t i = 0; i < items.size(); ++i)
      if (items[i].draws && !items[i].isKnown)
        unknown.push_back(i);
  }

  // The scene as it is now. ⚠️ What is in the list is asked nothing before it
  // is known that nothing went.
  void follow(const PhScene2d &scene) {
    const uint64_t treeNow = scene.treeRevision();
    const uint64_t stateNow = scene.stateRevision();
    changed.clear();
    if (!isMade || tree != treeNow || state != stateNow) {
      changesUntil = PhObjectChanges::now();
      make(scene);
    } else if (!PhObjectChanges::since(changesUntil, changed)) {
      make(scene);
    } else if (!changed.empty()) {
      takeChanged();
    }
    tree = treeNow;
    state = stateNow;
    // Or those that were shown once are kept for good.
    isMade = pictures.size() <= 64 + 2 * items.size();

    bool isAnyOther = false;
    for (Picture &picture : pictures) {
      const PhVector2i size = sizeOf(picture.texture);
      picture.isOther = size != picture.size;
      picture.size = size;
      isAnyOther |= picture.isOther;
    }
    if (isAnyOther)
      for (Item &item : items)
        if (item.picture != kNone && pictures[item.picture].isOther)
          measure(item);
    // One that is not known may be drawn elsewhere among the others, too.
    for (const uint32_t at : unknown)
      if (const int order = items[at].component->sortingOrder();
          order != items[at].order) {
        items[at].order = order;
        isOrdered = false;
      }
    if (isOrdered)
      return;
    isOrdered = true;
    ordered.resize(items.size());
    std::iota(ordered.begin(), ordered.end(), 0u);
    const auto orderOf = [&](uint32_t at) { return items[at].order; };
    if (!std::ranges::is_sorted(ordered, {}, orderOf))
      std::ranges::stable_sort(ordered, {}, orderOf);
  }

  void takeChanged() {
    if (placeOf.empty())
      findPlaces();
    for (const uint64_t serial : changed) {
      const uint32_t found = places.find(serial);
      if (found == PhSerialPlaces::kNone)
        continue;
      const Place place = placeOf[found];
      if (place.isNode) {
        take(place.at);
        continue;
      }
      Item &item = items[place.at];
      const bool wasKnown = item.isKnown;
      look(item);
      if (item.draws && item.isKnown != wasKnown) {
        std::erase(unknown, place.at);
        if (!item.isKnown)
          unknown.push_back(place.at);
      }
    }
  }

  void findPlaces() {
    places.keep(0, nodes.size() + items.size());
    const auto add = [&](const PhObject &object, Place place) {
      if (places.add(object.serial()))
        placeOf.push_back(place);
    };
    for (uint32_t i = 0; i < nodes.size(); ++i)
      add(*nodes[i].node, {i, true});
    for (uint32_t i = 0; i < items.size(); ++i)
      add(*items[i].component, {i, false});
  }

  // It may be elsewhere, and all that is under it, which does not tell.
  void take(uint32_t at) {
    const PhMatrix4f world = worldOf(nodes[at]);
    if (world.toEigen() == nodes[at].world.toEigen())
      return;
    nodes[at].world = world;
    for (uint32_t i = at + 1; i < nodes[at].end; ++i)
      nodes[i].world = worldOf(nodes[i]);
    for (uint32_t i = nodes[at].firstItem; i < nodes[nodes[at].end - 1].endItem;
         ++i)
      measure(items[i]);
  }

  // What an item covers in the world, as of now.
  std::optional<Box> boxOf(const Item &item) const {
    if (item.isKnown)
      return item.hasBox ? std::optional(item.box) : std::nullopt;
    const auto local = item.component->localBounds();
    return local ? std::optional(
                       Box::of(phWorldRect(nodes[item.node].world, *local)))
                 : std::nullopt;
  }
};

PhDrawList2d::PhDrawList2d() : _impl(std::make_unique<Impl>()) {}
PhDrawList2d::~PhDrawList2d() = default;

std::vector<PhDrawList2d::Shown>
PhDrawList2d::drawn(const PhScene2d &scene, const PhMatrix4f *viewProjection) {
  const std::lock_guard lock(_impl->mutex);
  _impl->follow(scene);
  const auto seen = viewProjection ? seenBy(*viewProjection) : std::nullopt;
  std::vector<Shown> shown;
  for (const uint32_t at : _impl->ordered) {
    const Impl::Item &item = _impl->items[at];
    if (viewProjection &&
        (!item.draws ||
         (item.isKnown &&
          (!item.hasBox || (seen && item.box.isApartFrom(*seen))))))
      continue;
    shown.push_back({item.component, _impl->nodes[item.node].world});
  }
  return shown;
}

std::vector<PhComponent2d *>
PhDrawList2d::gizmos(const PhScene2d &scene, const PhMatrix4f &viewProjection) {
  const std::lock_guard lock(_impl->mutex);
  _impl->follow(scene);
  const auto seen = seenBy(viewProjection);
  std::vector<PhComponent2d *> gizmos;
  // What is known is outlined, by a line that the margin of what is seen is
  // wide enough for.
  for (const Impl::Item &item : _impl->items)
    if (item.hasGizmo &&
        (!item.isKnown ||
         (item.hasBox && !(seen && item.box.isApartFrom(*seen)))))
      gizmos.push_back(item.component);
  return gizmos;
}

std::vector<PhComponent2d *> PhDrawList2d::pictured(const PhScene2d &scene) {
  const std::lock_guard lock(_impl->mutex);
  _impl->follow(scene);
  if (!_impl->isPictured) {
    _impl->isPictured = true;
    _impl->pictured.clear();
    std::vector<bool> isFound(_impl->pictures.size());
    for (uint32_t i = 0; i < _impl->items.size(); ++i)
      if (const uint32_t picture = _impl->items[i].picture;
          picture != kNone && !isFound[picture]) {
        isFound[picture] = true;
        _impl->pictured.push_back(i);
      }
  }
  std::vector<PhComponent2d *> pictured;
  pictured.reserve(_impl->pictured.size());
  for (const uint32_t at : _impl->pictured)
    pictured.push_back(_impl->items[at].component);
  return pictured;
}

PhNode2d *PhDrawList2d::at(const PhScene2d &scene, const PhVector2f &world,
                           uint32_t excludeFlags) {
  const std::lock_guard lock(_impl->mutex);
  _impl->follow(scene);
  const Box point = Box{world.x(), world.y(), world.x(), world.y()}.widened(
      1e-5f * std::max(std::fabs(world.x()), std::fabs(world.y())));
  // Front-most first: the reverse of the drawing order.
  for (size_t i = _impl->ordered.size(); i-- > 0;) {
    const Impl::Item &item = _impl->items[_impl->ordered[i]];
    if (item.isKnown && (!item.hasBox || item.box.isApartFrom(point)))
      continue;
    PhNode2d *node = _impl->nodes[item.node].node;
    if (node->flags() & excludeFlags)
      continue;
    const auto local = item.component->localBounds();
    if (local && local->contains(node->worldToLocal(world)))
      return node;
  }
  return nullptr;
}

std::vector<PhNode2d *> PhDrawList2d::in(const PhScene2d &scene,
                                         const PhRectf &area,
                                         uint32_t excludeFlags) {
  const std::lock_guard lock(_impl->mutex);
  _impl->follow(scene);
  std::vector<PhNode2d *> picked;
  // The first is the root, which is not picked.
  for (size_t i = 1; i < _impl->nodes.size(); ++i) {
    const Impl::Node &node = _impl->nodes[i];
    std::optional<Box> all;
    for (uint32_t k = node.firstItem; k < node.endItem; ++k)
      if (const auto box = _impl->boxOf(_impl->items[k])) {
        if (all)
          all->add(*box);
        else
          all = box;
      }
    if (all && !(node.node->flags() & excludeFlags) &&
        all->rect().intersects(area))
      picked.push_back(node.node);
  }
  return picked;
}