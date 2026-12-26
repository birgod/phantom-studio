#include "animation/PhAnimationValueAdapter.hpp"
#include "core/PhColor.hpp"
#include "core/PhGradient.hpp"
#include "math/PhQuaternion.hpp"
#include "math/PhVector.hpp"
#include "reflection/PhReflection.hpp"
#include "render/PhVectorShape2d.hpp"

#include <algorithm>
#include <array>
#include <memory>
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
    std::vector<PhGradientStop> stops;
    for (size_t i = 0; i + kStop <= numbers.size(); i += kStop) {
      const auto at = [&](size_t part) {
        return static_cast<float>(numbers[i + part]);
      };
      stops.push_back({at(0), PhColor(at(1), at(2), at(3), at(4))});
    }
    return PhVariant(std::make_shared<PhGradient>(std::move(stops)));
  }

  // Each stop goes to the one of its place in the order. With more or fewer in
  // the next key it stays as it is until that.
  PhVariant sample(const std::vector<PhAnimationChannel> &channels,
                   double time) const override {
    if (channels.empty() || channels[0].empty())
      return {};
    const auto &keys = channels[0].keys();
    const PhAnimationChannel::Place place = channels[0].placeAt(time);
    const auto &from = keys[place.key].numbers.values();
    std::vector<double> numbers(from.begin(), from.end());
    if (place.part > 0.0)
      if (const auto &to = keys[place.key + 1].numbers.values();
          to.size() == from.size())
        for (size_t i = 0; i < numbers.size(); ++i)
          numbers[i] += (to[i] - numbers[i]) * place.progress;
    return compose(numbers);
  }

private:
  static constexpr size_t kStop = 5;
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
