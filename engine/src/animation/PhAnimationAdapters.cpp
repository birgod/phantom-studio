#include "animation/PhAnimationValueAdapter.hpp"
#include "core/PhColor.hpp"
#include "math/PhQuaternion.hpp"
#include "math/PhVector.hpp"
#include "reflection/PhReflection.hpp"

#include <array>
#include <memory>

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
    const size_t n = ref.size();
    if (n == 1 || time <= ref.front().time)
      return PhVariant(std::make_shared<PhQuaternionf>(quatAtKey(0)));
    if (time >= ref.back().time)
      return PhVariant(std::make_shared<PhQuaternionf>(quatAtKey(n - 1)));

    size_t i = 0;
    while (i + 1 < n && ref[i + 1].time <= time)
      ++i;
    if (ref[i].interp == PhKeyInterp::Constant)
      return PhVariant(std::make_shared<PhQuaternionf>(quatAtKey(i)));

    const double dt = ref[i + 1].time - ref[i].time;
    const double u = dt > 0.0 ? (time - ref[i].time) / dt : 0.0;
    PhQuaternionf q0 = quatAtKey(i);
    PhQuaternionf q1 = quatAtKey(i + 1);
    return PhVariant(std::make_shared<PhQuaternionf>(
        q0.slerp(q1, static_cast<float>(u)).normalized()));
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
}
