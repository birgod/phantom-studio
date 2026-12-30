#include "scene/PhTreeChanges.hpp"

#include "core/PhObject.hpp"
#include "scene/PhComponent.hpp"
#include "scene/PhSceneNode.hpp"

#include <utility>

PhTreeChange::PhTreeChange(PhSceneNode &of, bool isThere)
    : isThere(isThere), serial(of.serial()) {
  if (isThere)
    node = PhRef<PhObject>(&of);
}

PhSceneNode *PhTreeChange::find() const {
  PhObject *object = node.get();
  return object && object->serial() == serial
             ? dynamic_cast<PhSceneNode *>(object)
             : nullptr;
}

void PhTreeChanges::add(PhSceneNode &node, bool isThere) {
  PhTreeChange change(node, isThere);
  const std::lock_guard lock(_mutex);
  if (_last.size() == kKept)
    _last.pop_front();
  _last.push_back(std::move(change));
  ++_count;
}

bool PhTreeChanges::since(uint64_t &after,
                          std::vector<PhTreeChange> &changes) const {
  const std::lock_guard lock(_mutex);
  const uint64_t until = _count.load();
  const uint64_t many = until - std::exchange(after, until);
  if (many > _last.size())
    return false;
  changes.insert(changes.end(), _last.end() - static_cast<ptrdiff_t>(many),
                 _last.end());
  return true;
}

namespace {

// From the back: what comes mostly goes to the end.
uint32_t indexOf(const PhSceneNode &parent, const PhSceneNode &child) {
  for (size_t i = parent.childCount(); i-- > 0;)
    if (parent.childNode(i) == &child)
      return static_cast<uint32_t>(i);
  return PhTreeSpans::kNone;
}

} // namespace

bool phIsBefore(const PhObject &one, const PhObject &other) {
  if (&one == &other)
    return false;
  // The ways down to both, up to where they part.
  struct Way {
    const PhSceneNode *node = nullptr;
    const PhComponent *component = nullptr;
    size_t depth = 0;
    explicit Way(const PhObject &object)
        : component(dynamic_cast<const PhComponent *>(&object)) {
      node = component ? component->ownerNode()
                       : dynamic_cast<const PhSceneNode *>(&object);
      for (const PhSceneNode *each = node; each; each = each->parentNode())
        ++depth;
    }
  };
  const Way a(one), b(other);
  const PhSceneNode *from = a.node, *to = b.node;
  const PhSceneNode *under = nullptr, *beside = nullptr;
  for (size_t i = b.depth; i < a.depth; ++i, from = from->parentNode())
    under = from;
  for (size_t i = a.depth; i < b.depth; ++i, to = to->parentNode())
    beside = to;
  while (from != to) {
    under = from;
    beside = to;
    from = from->parentNode();
    to = to->parentNode();
  }
  if (!from)
    return false; // of two trees
  // At that node: itself, then what is on it, then what is under it.
  const auto placeOf = [&](const PhSceneNode *child, const Way &way) {
    if (child)
      return std::pair(2, indexOf(*from, *child));
    if (way.component)
      return std::pair(
          1, static_cast<uint32_t>(from->getComponentIndex(way.component)));
    return std::pair(0, 0u);
  };
  return placeOf(under, a) < placeOf(beside, b);
}

void PhTreeSpans::close(uint32_t first) {
  const auto size = static_cast<uint32_t>(above.size());
  end.resize(size);
  for (uint32_t at = first; at < size; ++at)
    end[at] = at + 1;
  // What is above any from there on, and not there itself.
  std::vector<uint32_t> open;
  for (uint32_t at = first > 0 ? first - 1 : kNone; at != kNone; at = above[at])
    open.push_back(at);
  for (const uint32_t at : open)
    end[at] = first;
  for (uint32_t at = size; at-- > first;)
    if (above[at] != kNone)
      end[above[at]] = std::max(end[above[at]], end[at]);
  for (const uint32_t at : open)
    if (above[at] != kNone)
      end[above[at]] = std::max(end[above[at]], end[at]);
}

namespace PhTreePlanning {

const PhSceneNode *parentOf(const PhSceneNode &node) {
  return node.parentNode();
}
uint64_t serialOfChild(const PhSceneNode &parent, uint32_t index) {
  return parent.childNode(index)->serial();
}
uint64_t serialOf(const PhSceneNode &node) { return node.serial(); }

std::optional<std::vector<Coming>>
coming(const PhSceneNode &root, std::span<const PhTreeChange> changes) {
  std::unordered_set<PhSceneNode *> nodes;
  for (const PhTreeChange &change : changes)
    if (PhSceneNode *node = change.find())
      nodes.insert(node);
  if (nodes.contains(const_cast<PhSceneNode *>(&root)))
    return std::nullopt;

  struct Found {
    std::vector<uint32_t> way; // which child, from the root down
    PhSceneNode *node;
  };
  std::vector<Found> found;
  std::unordered_map<const PhSceneNode *, uint32_t> indices;
  for (PhSceneNode *node : nodes) {
    PhSceneNode *above = node->parentNode();
    while (above && above != &root && !nodes.contains(above))
      above = above->parentNode();
    if (above != &root)
      continue; // not in this tree, or it comes along with that one
    Found &own = found.emplace_back();
    own.node = node;
    for (const PhSceneNode *each = node; each != &root;
         each = each->parentNode()) {
      const auto [index, isNew] = indices.try_emplace(each, 0u);
      if (isNew)
        index->second = indexOf(*each->parentNode(), *each);
      own.way.push_back(index->second);
    }
    std::ranges::reverse(own.way);
  }
  std::ranges::sort(found, {}, &Found::way);
  std::vector<Coming> all;
  all.reserve(found.size());
  for (const Found &each : found)
    all.push_back({each.node, each.way.back()});
  return all;
}

} // namespace PhTreePlanning
