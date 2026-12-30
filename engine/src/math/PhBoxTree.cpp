#include "math/PhBoxTree.hpp"

#include <cstdlib>
#include <utility>

namespace {

// What a ray or a point is likely to meet a box by.
float surfaceOf(const PhAABB &box) {
  const float x = box.max[0] - box.min[0];
  const float y = box.max[1] - box.min[1];
  const float z = box.max[2] - box.min[2];
  return x * y + y * z + z * x;
}

// Round two that are both valid.
PhAABB roundBoth(const PhAABB &a, const PhAABB &b) {
  PhAABB box = a;
  for (int axis = 0; axis < 3; ++axis) {
    box.min[axis] = std::min(a.min[axis], b.min[axis]);
    box.max[axis] = std::max(a.max[axis], b.max[axis]);
  }
  return box;
}

bool isWithin(const PhAABB &box, const PhAABB &outer) {
  for (int axis = 0; axis < 3; ++axis)
    if (box.min[axis] < outer.min[axis] || box.max[axis] > outer.max[axis])
      return false;
  return true;
}

// With room to move in, by its own size.
PhAABB withRoom(const PhAABB &box) {
  constexpr float kRoom = 0.1f;
  float longest = 0.0f;
  for (int axis = 0; axis < 3; ++axis)
    longest = std::max(longest, box.max[axis] - box.min[axis]);
  PhAABB wider = box;
  for (int axis = 0; axis < 3; ++axis) {
    wider.min[axis] -= kRoom * longest;
    wider.max[axis] += kRoom * longest;
  }
  return wider;
}

} // namespace

void PhBoxTree::clear() {
  _nodes.clear();
  _leafOf.clear();
  _root = _free = kNone;
  _count = 0;
  _costAsBuilt = 0.0f;
}

int PhBoxTree::height() const {
  return _root == kNone ? 0 : _nodes[_root].height;
}

uint32_t PhBoxTree::take() {
  if (_free == kNone) {
    _nodes.emplace_back();
    return static_cast<uint32_t>(_nodes.size() - 1);
  }
  const uint32_t node = _free;
  _free = _nodes[node].parent;
  _nodes[node] = {};
  return node;
}

void PhBoxTree::give(uint32_t node) {
  _nodes[node] = {};
  _nodes[node].parent = _free;
  _free = node;
}

void PhBoxTree::build(std::span<const PhAABB> boxes) {
  clear();
  _leafOf.assign(boxes.size(), kNone);
  std::vector<uint32_t> ids;
  ids.reserve(boxes.size());
  for (uint32_t id = 0; id < boxes.size(); ++id)
    if (boxes[id].isValid())
      ids.push_back(id);
  _count = ids.size();
  if (ids.empty())
    return;
  _nodes.reserve(2 * ids.size());
  _root = buildOf(ids, boxes);
  _costAsBuilt = cost();
}

uint32_t PhBoxTree::buildOf(std::span<uint32_t> ids,
                            std::span<const PhAABB> boxes) {
  const uint32_t at = take();
  if (ids.size() == 1) {
    _nodes[at].box = boxes[ids[0]];
    _nodes[at].id = ids[0];
    _leafOf[ids[0]] = at;
    return at;
  }
  // Half to each side, along where their middles are the furthest apart.
  const auto middleOf = [&](uint32_t id, int axis) {
    return boxes[id].min[axis] + boxes[id].max[axis];
  };
  int axis = 0;
  float widest = -1.0f;
  for (int each = 0; each < 3; ++each) {
    float low = std::numeric_limits<float>::infinity(), high = -low;
    for (const uint32_t id : ids) {
      const float middle = middleOf(id, each);
      low = std::min(low, middle);
      high = std::max(high, middle);
    }
    if (high - low > widest) {
      widest = high - low;
      axis = each;
    }
  }
  const size_t half = ids.size() / 2;
  std::ranges::nth_element(ids, ids.begin() + static_cast<ptrdiff_t>(half), {},
                           [&](uint32_t id) { return middleOf(id, axis); });
  const uint32_t left = buildOf(ids.first(half), boxes);
  const uint32_t right = buildOf(ids.subspan(half), boxes);
  Node &node = _nodes[at];
  node.left = left;
  node.right = right;
  _nodes[left].parent = _nodes[right].parent = at;
  fit(at);
  return at;
}

void PhBoxTree::fit(uint32_t node) {
  Node &own = _nodes[node];
  const Node &left = _nodes[own.left], &right = _nodes[own.right];
  own.box = roundBoth(left.box, right.box);
  own.height = 1 + std::max(left.height, right.height);
}

void PhBoxTree::putInPlaceOf(uint32_t node, uint32_t other) {
  const uint32_t above = _nodes[other].parent;
  _nodes[node].parent = above;
  if (above == kNone)
    _root = node;
  else if (_nodes[above].left == other)
    _nodes[above].left = node;
  else
    _nodes[above].right = node;
}

uint32_t PhBoxTree::balance(uint32_t node) {
  const uint32_t left = _nodes[node].left, right = _nodes[node].right;
  const int lean = _nodes[right].height - _nodes[left].height;
  if (std::abs(lean) <= 1)
    return node;
  // The taller of the two comes up, and gives its smaller one away.
  const uint32_t up = lean > 0 ? right : left;
  uint32_t tall = _nodes[up].left, low = _nodes[up].right;
  if (_nodes[tall].height < _nodes[low].height)
    std::swap(tall, low);
  putInPlaceOf(up, node);
  (lean > 0 ? _nodes[node].right : _nodes[node].left) = low;
  _nodes[low].parent = node;
  _nodes[up].left = node;
  _nodes[up].right = tall;
  _nodes[node].parent = up;
  fit(node);
  fit(up);
  return up;
}

void PhBoxTree::climb(uint32_t node) {
  while (node != kNone) {
    node = balance(node);
    fit(node);
    node = _nodes[node].parent;
  }
}

void PhBoxTree::insert(uint32_t id, const PhAABB &box) {
  const uint32_t leaf = take();
  _nodes[leaf].box = box;
  _nodes[leaf].id = id;
  _leafOf[id] = leaf;
  ++_count;
  if (_root == kNone) {
    _root = leaf;
    return;
  }
  // Down to where it makes the boxes grow the least.
  uint32_t beside = _root;
  while (!_nodes[beside].isLeaf()) {
    const Node &node = _nodes[beside];
    const float with = surfaceOf(roundBoth(node.box, box));
    const float grown = with - surfaceOf(node.box);
    const auto costIn = [&](uint32_t child) {
      const Node &each = _nodes[child];
      const float round = surfaceOf(roundBoth(each.box, box));
      return grown + (each.isLeaf() ? round : round - surfaceOf(each.box));
    };
    const float left = costIn(node.left), right = costIn(node.right);
    if (with < left && with < right)
      break;
    beside = left < right ? node.left : node.right;
  }
  const uint32_t both = take();
  putInPlaceOf(both, beside);
  _nodes[both].left = beside;
  _nodes[both].right = leaf;
  _nodes[beside].parent = _nodes[leaf].parent = both;
  climb(both);
}

void PhBoxTree::remove(uint32_t id) {
  removeLeaf(std::exchange(_leafOf[id], kNone));
}

void PhBoxTree::removeLeaf(uint32_t leaf) {
  --_count;
  const uint32_t above = _nodes[leaf].parent;
  give(leaf);
  if (above == kNone) {
    _root = kNone;
    return;
  }
  const uint32_t other =
      _nodes[above].left == leaf ? _nodes[above].right : _nodes[above].left;
  putInPlaceOf(other, above);
  give(above);
  climb(_nodes[other].parent);
}

void PhBoxTree::move(std::span<const uint32_t> ids,
                     std::span<const PhAABB> boxes) {
  if (boxes.size() > _leafOf.size())
    _leafOf.resize(boxes.size(), kNone);
  // Where many move it is quicker to leave each where it is in the tree, and to
  // fit all boxes to them.
  const bool isMany = ids.size() > _count / 8;
  for (const uint32_t id : ids) {
    const PhAABB &box = boxes[id];
    const uint32_t leaf = _leafOf[id];
    if (leaf == kNone) {
      if (box.isValid())
        insert(id, box);
      continue;
    }
    if (!box.isValid()) {
      remove(id);
      continue;
    }
    if (isMany) {
      _nodes[leaf].box = box;
      continue;
    }
    const PhAABB wider = withRoom(box);
    if (isWithin(box, _nodes[leaf].box) &&
        surfaceOf(_nodes[leaf].box) <= 2.0f * surfaceOf(wider))
      continue;
    remove(id);
    insert(id, wider);
  }
  if (!isMany)
    return;
  fitAll();
  // They have come far from those they are with.
  if (cost() > 2.0f * _costAsBuilt)
    build(boxes);
}

void PhBoxTree::renumber(std::span<const uint32_t> now, size_t count) {
  const std::vector<uint32_t> before = std::exchange(_leafOf, {});
  _leafOf.assign(count, kNone);
  std::vector<uint32_t> gone;
  for (uint32_t id = 0; id < before.size(); ++id) {
    const uint32_t leaf = before[id];
    if (leaf == kNone)
      continue;
    const uint32_t other = id < now.size() ? now[id] : kNone;
    if (other == kNone) {
      gone.push_back(leaf);
      continue;
    }
    _nodes[leaf].id = other;
    _leafOf[other] = leaf;
  }
  for (const uint32_t leaf : gone)
    removeLeaf(leaf);
}

void PhBoxTree::fitAll() {
  if (_root == kNone)
    return;
  // Each after all that is under it.
  std::vector<uint32_t> inner;
  inner.reserve(_count);
  if (!_nodes[_root].isLeaf())
    inner.push_back(_root);
  for (size_t i = 0; i < inner.size(); ++i)
    for (const uint32_t child : {_nodes[inner[i]].left, _nodes[inner[i]].right})
      if (!_nodes[child].isLeaf())
        inner.push_back(child);
  for (size_t i = inner.size(); i-- > 0;)
    fit(inner[i]);
}

// How many boxes one that meets that of the root is likely to meet.
float PhBoxTree::cost() const {
  if (_root == kNone)
    return 0.0f;
  float sum = 0.0f;
  for (const Node &node : _nodes)
    if (node.box.isValid() && !node.isLeaf())
      sum += surfaceOf(node.box);
  const float all = surfaceOf(_nodes[_root].box);
  return all > 0.0f ? sum / all : 0.0f;
}