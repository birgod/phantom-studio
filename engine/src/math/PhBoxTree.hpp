#pragma once

#include "math/PhAABB.hpp"
#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"

#include <algorithm>
#include <cstdint>
#include <limits>
#include <span>
#include <vector>

// Boxes in a tree, which stays in shape as they move: the few along a ray or
// near a point are found without looking at all of them. Each goes by a number
// of its owner's, best from 0 on without gaps.
//
// ⚠️ A box that moves is kept with some room about it, so that not each step of
// it is a change: whoever asks looks at the real box of what it is told of.
class PH_API PhBoxTree {
public:
  void clear();
  // Anew, of `boxes` by number; one that is not valid is not in it.
  void build(std::span<const PhAABB> boxes);
  // Those of `ids` are now as in `boxes`, which has all of them by number: in
  // it, elsewhere in it, or out of it when it is not valid.
  void move(std::span<const uint32_t> ids, std::span<const PhAABB> boxes);

  // Each now goes by another number, below `count`: `now` by the one it had, or
  // ~0u for one that is no more.
  void renumber(std::span<const uint32_t> now, size_t count);

  // How many are in it.
  size_t size() const { return _count; }
  // Of the longest way down; about 1.5 times what it could be at best.
  int height() const;

  // Whether a ray may come upon `box`, or by so little beside it as rounding
  // makes.
  static bool meets(const PhAABB &box, const PhVector3f &origin,
                    const PhVector3f &direction) {
    const float slack = 1e-5f * std::max({origin.cwiseAbs().maxCoeff(),
                                          box.min.cwiseAbs().maxCoeff(),
                                          box.max.cwiseAbs().maxCoeff()});
    PhAABB wider = box;
    wider.min = wider.min - PhVector3f(slack, slack, slack);
    wider.max = wider.max + PhVector3f(slack, slack, slack);
    float at = 0.0f;
    return wider.intersectRay(origin, direction, at);
  }
  // From `point` to the nearest of `box`, squared; 0 within it.
  static float squaredDistance(const PhAABB &box, const PhVector3f &point) {
    float sum = 0.0f;
    for (int axis = 0; axis < 3; ++axis) {
      const float off = std::max(
          {0.0f, box.min[axis] - point[axis], point[axis] - box.max[axis]});
      sum += off * off;
    }
    return sum;
  }

  // Calls `visit` with the number of each that a ray may meet, in no order.
  template <typename Visit>
  void alongRay(const PhVector3f &origin, const PhVector3f &direction,
                const Visit &visit) const {
    if (_root == kNone)
      return;
    std::vector<uint32_t> open;
    open.reserve(64);
    open.push_back(_root);
    while (!open.empty()) {
      const Node &node = _nodes[open.back()];
      open.pop_back();
      if (!meets(node.box, origin, direction))
        continue;
      if (node.isLeaf()) {
        visit(node.id);
        continue;
      }
      open.push_back(node.left);
      open.push_back(node.right);
    }
  }

  // Calls `visit` with the number of each that may be within `distance` of
  // `point`, near ones rather first. It returns how far to go on looking, no
  // further than until then: for the nearest, as far as the best so far.
  template <typename Visit>
  void around(const PhVector3f &point, float distance,
              const Visit &visit) const {
    if (_root == kNone)
      return;
    struct Open {
      uint32_t node;
      float squared;
    };
    // Rounding is not to leave out one that is right at the end of it.
    const auto squareOf = [](float length) {
      return length * length * (1.0f + 1e-5f);
    };
    float reach = squareOf(distance);
    std::vector<Open> open;
    open.reserve(64);
    open.push_back({_root, squaredDistance(_nodes[_root].box, point)});
    while (!open.empty()) {
      const Open next = open.back();
      open.pop_back();
      if (!(next.squared <= reach))
        continue;
      const Node &node = _nodes[next.node];
      if (node.isLeaf()) {
        reach = std::min(reach, squareOf(visit(node.id)));
        continue;
      }
      Open one{node.left, squaredDistance(_nodes[node.left].box, point)};
      Open other{node.right, squaredDistance(_nodes[node.right].box, point)};
      if (one.squared < other.squared)
        std::swap(one, other);
      open.push_back(one);
      open.push_back(other);
    }
  }

private:
  static constexpr uint32_t kNone = ~0u;

  struct Node {
    PhAABB box;
    uint32_t parent = kNone; // of one that is free: the next that is
    uint32_t left = kNone, right = kNone;
    uint32_t id = kNone;
    int height = 0;
    bool isLeaf() const { return left == kNone; }
  };

  uint32_t take();
  void give(uint32_t node);
  uint32_t buildOf(std::span<uint32_t> ids, std::span<const PhAABB> boxes);
  void insert(uint32_t id, const PhAABB &box);
  void remove(uint32_t id);
  void removeLeaf(uint32_t leaf);
  // Brings `node` and all above it up to what is under them.
  void climb(uint32_t node);
  uint32_t balance(uint32_t node);
  void putInPlaceOf(uint32_t node, uint32_t other);
  void fit(uint32_t node);
  void fitAll();
  float cost() const;

  std::vector<Node> _nodes;
  std::vector<uint32_t> _leafOf; // by number
  uint32_t _root = kNone;
  uint32_t _free = kNone;
  size_t _count = 0;
  float _costAsBuilt = 0.0f;
};