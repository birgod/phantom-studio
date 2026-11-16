#pragma once

#include "math/PhVector.hpp"

#include <algorithm>

// Forward declaration
template <typename T> class PhRect;

// Type aliases
using PhRectf = PhRect<float>;
using PhRectd = PhRect<double>;
using PhRecti = PhRect<int>;

// Axis-aligned 2D rectangle stored as origin + size. The origin is the minimum
// corner; size is the (width, height) extent and is expected to be
// non-negative. Header-only and reflectable; shared across 2D scene bounds, GPU
// viewport/scissor and image/texture regions. The 3D counterpart is PhAABB.
template <typename T = float> class PhRect {
public:
  using Vec = PhVector2<T>;
  using value_type = T;

  Vec position{}; // minimum corner (top-left)
  Vec size{};     // (width, height) extent, non-negative

  PhRect() = default;
  PhRect(const Vec &position, const Vec &size)
      : position(position), size(size) {}
  PhRect(T x, T y, T width, T height) : position(x, y), size(width, height) {}

  // Build from a min/max corner pair. The result is normalized so size stays
  // non-negative regardless of corner order.
  static PhRect fromMinMax(const Vec &a, const Vec &b) {
    Vec lo(std::min(a.x(), b.x()), std::min(a.y(), b.y()));
    Vec hi(std::max(a.x(), b.x()), std::max(a.y(), b.y()));
    return PhRect(lo, hi - lo);
  }

  T x() const { return position.x(); }
  T y() const { return position.y(); }
  T width() const { return size.x(); }
  T height() const { return size.y(); }

  Vec min() const { return position; }
  Vec max() const { return position + size; }
  Vec center() const {
    return Vec(position.x() + size.x() / T(2), position.y() + size.y() / T(2));
  }

  T area() const { return size.x() * size.y(); }
  bool isEmpty() const { return size.x() <= T(0) || size.y() <= T(0); }

  // Inclusive on both edges.
  bool contains(const Vec &p) const {
    return p.x() >= min().x() && p.x() <= max().x() && p.y() >= min().y() &&
           p.y() <= max().y();
  }

  bool contains(const PhRect &other) const {
    return other.min().x() >= min().x() && other.max().x() <= max().x() &&
           other.min().y() >= min().y() && other.max().y() <= max().y();
  }

  // Overlap test with open edges (touching rects do not intersect).
  bool intersects(const PhRect &other) const {
    return min().x() < other.max().x() && max().x() > other.min().x() &&
           min().y() < other.max().y() && max().y() > other.min().y();
  }

  // Overlapping region; empty (zero/negative size) when the rects are disjoint.
  PhRect intersected(const PhRect &other) const {
    Vec lo(std::max(min().x(), other.min().x()),
           std::max(min().y(), other.min().y()));
    Vec hi(std::min(max().x(), other.max().x()),
           std::min(max().y(), other.max().y()));
    return PhRect(lo, hi - lo);
  }

  // Smallest rect enclosing both.
  PhRect merged(const PhRect &other) const {
    return fromMinMax(Vec(std::min(min().x(), other.min().x()),
                          std::min(min().y(), other.min().y())),
                      Vec(std::max(max().x(), other.max().x()),
                          std::max(max().y(), other.max().y())));
  }

  // Grow to include a point.
  void expand(const Vec &p) {
    Vec lo(std::min(min().x(), p.x()), std::min(min().y(), p.y()));
    Vec hi(std::max(max().x(), p.x()), std::max(max().y(), p.y()));
    position = lo;
    size = hi - lo;
  }

  // Move by an offset, keeping size.
  PhRect translated(const Vec &offset) const {
    return PhRect(position + offset, size);
  }

  bool operator==(const PhRect &other) const {
    return position.x() == other.position.x() &&
           position.y() == other.position.y() && size.x() == other.size.x() &&
           size.y() == other.size.y();
  }
  bool operator!=(const PhRect &other) const { return !(*this == other); }
};
