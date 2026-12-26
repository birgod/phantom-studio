#include "animation/PhAnimationValueAdapter.hpp"
#include "core/PhColor.hpp"
#include "core/PhGradient.hpp"
#include "math/PhQuaternion.hpp"
#include "math/PhVector.hpp"
#include "reflection/PhReflection.hpp"
#include "render/PhVectorShape2d.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <memory>
#include <numeric>
#include <optional>
#include <utility>
#include <vector>

// Concrete value adapters. This TU is allowed to know the math/colour types;
// the animation core (channel/track/clip) stays type-agnostic and reaches these
// only through the registry.

namespace {

// Read a reflected value object from a variant, whether it was wrapped as a
// shared copy (lambda getters / compose) or a reference (member getters).
template <typename T> const T *readObject(const PhVariant &v) {
  static thread_local std::shared_ptr<T> keep;
  keep = v.getAs<T>();
  if (keep)
    return keep.get();
  return static_cast<const T *>(v.rawPtr());
}

class Vec2Adapter : public PhAnimationValueAdapter {
public:
  int channelCount() const override { return 2; }
  const char *channelName(int i) const override {
    static const char *n[] = {"x", "y"};
    return n[i];
  }
  void decompose(const PhVariant &v, std::span<double> o) const override {
    if (const auto *p = readObject<PhVector2f>(v)) {
      o[0] = p->x();
      o[1] = p->y();
    }
  }
  PhVariant compose(std::span<const double> i) const override {
    return PhVariant(std::make_shared<PhVector2f>(static_cast<float>(i[0]),
                                                  static_cast<float>(i[1])));
  }
};

class Vec3Adapter : public PhAnimationValueAdapter {
public:
  int channelCount() const override { return 3; }
  const char *channelName(int i) const override {
    static const char *n[] = {"x", "y", "z"};
    return n[i];
  }
  void decompose(const PhVariant &v, std::span<double> o) const override {
    if (const auto *p = readObject<PhVector3f>(v)) {
      o[0] = p->x();
      o[1] = p->y();
      o[2] = p->z();
    }
  }
  PhVariant compose(std::span<const double> i) const override {
    return PhVariant(std::make_shared<PhVector3f>(static_cast<float>(i[0]),
                                                  static_cast<float>(i[1]),
                                                  static_cast<float>(i[2])));
  }
};

class Vec4Adapter : public PhAnimationValueAdapter {
public:
  int channelCount() const override { return 4; }
  const char *channelName(int i) const override {
    static const char *n[] = {"x", "y", "z", "w"};
    return n[i];
  }
  void decompose(const PhVariant &v, std::span<double> o) const override {
    if (const auto *p = readObject<PhVector4f>(v)) {
      o[0] = p->x();
      o[1] = p->y();
      o[2] = p->z();
      o[3] = p->w();
    }
  }
  PhVariant compose(std::span<const double> i) const override {
    return PhVariant(std::make_shared<PhVector4f>(
        static_cast<float>(i[0]), static_cast<float>(i[1]),
        static_cast<float>(i[2]), static_cast<float>(i[3])));
  }
};

class ColorAdapter : public PhAnimationValueAdapter {
public:
  int channelCount() const override { return 4; }
  const char *channelName(int i) const override {
    static const char *n[] = {"r", "g", "b", "a"};
    return n[i];
  }
  void decompose(const PhVariant &v, std::span<double> o) const override {
    if (const auto *p = readObject<PhColor>(v)) {
      o[0] = p->r;
      o[1] = p->g;
      o[2] = p->b;
      o[3] = p->a;
    }
  }
  PhVariant compose(std::span<const double> i) const override {
    return PhVariant(std::make_shared<PhColor>(
        static_cast<float>(i[0]), static_cast<float>(i[1]),
        static_cast<float>(i[2]), static_cast<float>(i[3])));
  }
};

class BoolAdapter : public PhAnimationValueAdapter {
public:
  int channelCount() const override { return 1; }
  const char *channelName(int) const override { return "value"; }
  void decompose(const PhVariant &v, std::span<double> o) const override {
    o[0] = v.isBool() ? (v.toBool() ? 1.0 : 0.0) : v.toReal();
  }
  PhVariant compose(std::span<const double> i) const override {
    return PhVariant(i[0] >= 0.5);
  }
  // Led smoothly into the next key, it would switch halfway between the two
  // instead of on the second.
  PhKeyInterp recordedInterp() const override { return PhKeyInterp::Constant; }
  PhVariant blend(const PhVariant &, const PhVariant &to,
                  double) const override {
    return to;
  }
};

// Rotations interpolate by slerp between adjacent key quaternions, not per
// component. Channels are [w, x, y, z] and share key times (channel 0 is the
// time reference).
class QuatAdapter : public PhAnimationValueAdapter {
public:
  int channelCount() const override { return 4; }
  const char *channelName(int i) const override {
    static const char *n[] = {"w", "x", "y", "z"};
    return n[i];
  }
  void decompose(const PhVariant &v, std::span<double> o) const override {
    if (const auto *q = readObject<PhQuaternionf>(v)) {
      o[0] = q->w();
      o[1] = q->x();
      o[2] = q->y();
      o[3] = q->z();
    } else {
      o[0] = 1.0;
      o[1] = o[2] = o[3] = 0.0;
    }
  }
  PhVariant compose(std::span<const double> i) const override {
    PhQuaternionf q(static_cast<float>(i[0]), static_cast<float>(i[1]),
                    static_cast<float>(i[2]), static_cast<float>(i[3]));
    return PhVariant(std::make_shared<PhQuaternionf>(q.normalized()));
  }
  PhVariant blend(const PhVariant &from, const PhVariant &to,
                  double part) const override {
    const auto rotationOf = [this](const PhVariant &value) {
      const std::vector<double> n = numbersOf(value);
      return PhQuaternionf(static_cast<float>(n[0]), static_cast<float>(n[1]),
                           static_cast<float>(n[2]), static_cast<float>(n[3]))
          .normalized();
    };
    return PhVariant(std::make_shared<PhQuaternionf>(
        rotationOf(from)
            .slerp(rotationOf(to), static_cast<float>(part))
            .normalized()));
  }

  PhVariant sample(const std::vector<PhAnimationChannel> &channels,
                   double time) const override {
    if (channels.empty() || channels[0].empty())
      return compose(std::array<double, 4>{1, 0, 0, 0});

    auto quatAtKey = [&](size_t k) {
      std::array<double, 4> c{1, 0, 0, 0};
      for (size_t ch = 0; ch < 4 && ch < channels.size(); ++ch) {
        const auto &keys = channels[ch].keys();
        if (k < keys.size())
          c[ch] = keys[k].value;
      }
      return PhQuaternionf(static_cast<float>(c[0]), static_cast<float>(c[1]),
                           static_cast<float>(c[2]), static_cast<float>(c[3]))
          .normalized();
    };

    const auto &ref = channels[0].keys();
    const PhAnimationChannel::Place place = channels[0].placeAt(time);
    const PhQuaternionf from = quatAtKey(place.key);
    if (place.part <= 0.0)
      return PhVariant(std::make_shared<PhQuaternionf>(from));
    // Its numbers have no slopes to go by: a smooth key leads on straight.
    const PhKeyInterp interp = ref[place.key].interp;
    const double u = interp == PhKeyInterp::Auto ? place.part : place.progress;
    return PhVariant(std::make_shared<PhQuaternionf>(
        from.slerp(quatAtKey(place.key + 1), static_cast<float>(u))
            .normalized()));
  }
};

// A path, all of it in every key: how it is drawn, then the place and the two
// handles of each point.
class ShapeAdapter : public PhAnimationValueAdapter {
public:
  int channelCount() const override { return 1; }
  const char *channelName(int) const override { return "progress"; }
  void decompose(const PhVariant &, std::span<double> o) const override {
    o[0] = 0.0;
  }
  bool isWhole() const override { return true; }

  std::vector<double> numbersOf(const PhVariant &value) const override {
    const auto *shape = readObject<PhVectorShape2d>(value);
    if (!shape)
      return {};
    std::vector<double> numbers{static_cast<double>(shape->interpolation()),
                                shape->closed() ? 1.0 : 0.0, shape->fadeWidth(),
                                shape->fadeGamma(),
                                static_cast<double>(shape->tessellation())};
    for (const PhSplineKnot2f &knot : shape->outline().knots())
      for (const PhVector2f &at :
           {knot.position, knot.inTangent, knot.outTangent}) {
        numbers.push_back(at.x());
        numbers.push_back(at.y());
      }
    return numbers;
  }
  PhVariant compose(std::span<const double> numbers) const override {
    return variantOf(shapeOf(numbers));
  }

  PhVariant sample(const std::vector<PhAnimationChannel> &channels,
                   double time) const override {
    if (channels.empty() || channels[0].empty())
      return {};
    const auto &keys = channels[0].keys();
    const PhAnimationChannel::Place place = channels[0].placeAt(time);
    auto from = shapeOf(std::span(keys[place.key].numbers.values()));
    if (!from || place.part <= 0.0)
      return variantOf(std::move(from));
    const auto to = shapeOf(std::span(keys[place.key + 1].numbers.values()));
    return variantOf(to ? std::optional(PhVectorShape2d::between(
                              *from, *to, static_cast<float>(place.progress)))
                        : std::move(from));
  }

private:
  static constexpr size_t kHead = 5, kKnot = 6;

  static PhVariant variantOf(std::optional<PhVectorShape2d> shape) {
    return shape
               ? PhVariant(std::make_shared<PhVectorShape2d>(std::move(*shape)))
               : PhVariant();
  }
  // None of a key that has none.
  template <typename Number>
  static std::optional<PhVectorShape2d>
  shapeOf(std::span<const Number> numbers) {
    if (numbers.size() < kHead)
      return {};
    const auto whole = [&numbers](size_t i, int low, int high) {
      const double number = static_cast<double>(numbers[i]);
      return number > low ? static_cast<int>(std::min<double>(number, high))
                          : low;
    };
    PhSpline2f outline;
    outline.setClosed(numbers[1] != Number(0));
    outline.setInterpolation(static_cast<PhSplineInterpolation>(
        whole(0, 0, static_cast<int>(PhSplineInterpolation::Monotone))));
    std::vector<PhSplineKnot2f> knots;
    knots.reserve((numbers.size() - kHead) / kKnot);
    for (size_t i = kHead; i + kKnot <= numbers.size(); i += kKnot) {
      const auto at = [&](size_t offset) {
        return PhVector2f(static_cast<float>(numbers[i + offset]),
                          static_cast<float>(numbers[i + offset + 1]));
      };
      PhSplineKnot2f knot(at(0));
      knot.inTangent = at(2);
      knot.outTangent = at(4);
      knots.push_back(knot);
    }
    outline.setKnots(std::move(knots));
    PhVectorShape2d shape;
    shape.setFadeWidth(static_cast<float>(numbers[2]));
    shape.setFadeGamma(static_cast<float>(numbers[3]));
    shape.setTessellation(whole(4, 1, 1024));
    shape.setOutline(std::move(outline));
    return shape;
  }
};

// A gradient, all of it in every key: the place and the colour of each stop.
class GradientAdapter : public PhAnimationValueAdapter {
public:
  int channelCount() const override { return 1; }
  const char *channelName(int) const override { return "progress"; }
  void decompose(const PhVariant &, std::span<double> o) const override {
    o[0] = 0.0;
  }
  bool isWhole() const override { return true; }

  std::vector<double> numbersOf(const PhVariant &value) const override {
    const auto gradient = PhGradient::fromPlain(value);
    std::vector<double> numbers;
    if (gradient)
      for (const PhGradientStop &stop : gradient->stops())
        for (const float number : {stop.position, stop.color.r, stop.color.g,
                                   stop.color.b, stop.color.a})
          numbers.push_back(number);
    return numbers;
  }
  PhVariant compose(std::span<const double> numbers) const override {
    return variantOf(stopsOf(numbers));
  }

  // Each stop goes to the one of its place in the order. Where one key has more
  // of them, those it has more come out of the other's colours where they are,
  // or go into them.
  PhVariant sample(const std::vector<PhAnimationChannel> &channels,
                   double time) const override {
    if (channels.empty() || channels[0].empty())
      return {};
    const auto &keys = channels[0].keys();
    const PhAnimationChannel::Place place = channels[0].placeAt(time);
    Stops from = stopsOf(std::span(keys[place.key].numbers.values()));
    if (place.part <= 0.0)
      return variantOf(std::move(from));
    Stops to = stopsOf(std::span(keys[place.key + 1].numbers.values()));
    if (from.empty() || to.empty())
      return variantOf(std::move(from));
    if (from.size() < to.size())
      from = withAsMany(from, to);
    else if (to.size() < from.size())
      to = withAsMany(to, from);
    const auto part = static_cast<float>(place.progress);
    for (size_t i = 0; i < from.size(); ++i)
      from[i] = between(from[i], to[i], part);
    return variantOf(std::move(from));
  }

private:
  using Stops = std::vector<PhGradientStop>;
  static constexpr size_t kStop = 5;
  // Beyond as many pairs to try, the stops go together as they come.
  static constexpr size_t kMostPairs = 1 << 16;

  static PhVariant variantOf(Stops stops) {
    return PhVariant(std::make_shared<PhGradient>(std::move(stops)));
  }
  template <typename Number>
  static Stops stopsOf(std::span<const Number> numbers) {
    Stops stops;
    stops.reserve(numbers.size() / kStop);
    for (size_t i = 0; i + kStop <= numbers.size(); i += kStop) {
      const auto at = [&](size_t part) {
        return static_cast<float>(numbers[i + part]);
      };
      stops.push_back({at(0), PhColor(at(1), at(2), at(3), at(4))});
    }
    return stops;
  }
  // Past either too, as an easing that goes too far has it.
  static PhGradientStop between(const PhGradientStop &from,
                                const PhGradientStop &to, float part) {
    const auto mix = [part](float a, float b) { return a + (b - a) * part; };
    const PhColor &a = from.color, &b = to.color;
    return {
        mix(from.position, to.position),
        PhColor(mix(a.r, b.r), mix(a.g, b.g), mix(a.b, b.b), mix(a.a, b.a))};
  }

  // The same colours with as many stops as `many` has: each of its own is the
  // partner of one of those, the nearest there are in the same order, and
  // between them is one more for each that is left, on the line there already
  // is.
  static Stops withAsMany(const Stops &few, const Stops &many) {
    const std::vector<size_t> partners = partnersOf(few, many);
    Stops stops;
    stops.reserve(many.size());
    for (size_t i = 0, next = 0; i < many.size(); ++i) {
      if (next < few.size() && partners[next] == i) {
        stops.push_back(few[next++]);
        continue;
      }
      const PhGradientStop &before = few[next > 0 ? next - 1 : 0];
      const PhGradientStop &after = few[std::min(next, few.size() - 1)];
      const float width = after.position - before.position;
      if (next > 0 && next < few.size()) {
        const float part =
            width > 0.0f
                ? std::clamp((many[i].position - before.position) / width, 0.0f,
                             1.0f)
                : 0.0f;
        stops.push_back(between(before, after, part));
      } else {
        // Beyond them all, where the colour is that of the last one.
        const PhGradientStop &last = next > 0 ? before : after;
        stops.push_back({next > 0 ? std::max(many[i].position, last.position)
                                  : std::min(many[i].position, last.position),
                         last.color});
      }
    }
    return stops;
  }

  // For each of `few` the one of `many` it goes to: in the same order, with the
  // least way to go for all of them together.
  static std::vector<size_t> partnersOf(const Stops &few, const Stops &many) {
    std::vector<size_t> partners(few.size());
    std::iota(partners.begin(), partners.end(), size_t{0});
    if (few.size() > kMostPairs / many.size())
      return partners;
    // Of two at one place it is the one more like it.
    const auto way = [&](size_t i, size_t j) {
      const PhColor &a = few[i].color, &b = many[j].color;
      const double colors = std::abs(a.r - b.r) + std::abs(a.g - b.g) +
                            std::abs(a.b - b.b) + std::abs(a.a - b.a);
      return std::abs(few[i].position - many[j].position) + colors * 1e-3;
    };
    // The least for the first i of the few among the first j of the many.
    const size_t row = many.size() + 1;
    std::vector<double> least((few.size() + 1) * row,
                              std::numeric_limits<double>::infinity());
    std::fill_n(least.begin(), row, 0.0);
    for (size_t i = 1; i <= few.size(); ++i)
      for (size_t j = i; j <= many.size(); ++j)
        least[i * row + j] =
            std::min(least[i * row + j - 1],
                     least[(i - 1) * row + j - 1] + way(i - 1, j - 1));
    for (size_t i = few.size(), j = many.size(); i > 0; --j)
      if (j == i || least[i * row + j] < least[i * row + j - 1])
        partners[--i] = j - 1;
    return partners;
  }
};

} // namespace

PH_REGISTRATION {
  using R = PhAnimationAdapterRegistry;
  R::registerAdapter("Vector2f", std::make_shared<Vec2Adapter>());
  R::registerAdapter("Vector3f", std::make_shared<Vec3Adapter>());
  R::registerAdapter("Vector4f", std::make_shared<Vec4Adapter>());
  R::registerAdapter("Color", std::make_shared<ColorAdapter>());
  R::registerAdapter("Quaternionf", std::make_shared<QuatAdapter>());
  R::registerAdapter("bool", std::make_shared<BoolAdapter>());
  R::registerAdapter("VectorShape2d", std::make_shared<ShapeAdapter>());
  R::registerAdapter("Gradient", std::make_shared<GradientAdapter>());
}
