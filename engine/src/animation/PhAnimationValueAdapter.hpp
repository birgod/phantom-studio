#pragma once

#include "animation/PhAnimationChannel.hpp"
#include "reflection/PhApi.hpp"
#include "reflection/PhVariant.hpp"

#include <memory>
#include <span>
#include <string>
#include <vector>

// Bridges a reflected property value and the fixed set of scalar channels that
// animate it. Because reflection writes composites atomically (a whole
// PhVector3f, PhQuaternionf, ...), a track binds the whole property and the
// adapter splits it into channels for editing and recombines them for apply.
// Registered per reflected type name, so new animatable types need only a new
// adapter (the animation core stays type-agnostic).
class PH_API PhAnimationValueAdapter {
public:
  virtual ~PhAnimationValueAdapter() = default;

  virtual int channelCount() const = 0;
  virtual const char *channelName(int index) const = 0;

  // Existing value -> per-channel scalars (for keying / initial display).
  virtual void decompose(const PhVariant &value,
                         std::span<double> out) const = 0;
  // Per-channel scalars -> a PhVariant writable to the property.
  virtual PhVariant compose(std::span<const double> in) const = 0;

  // A value that takes now more numbers, now fewer (a path) has no channels
  // for them. Its keys, on one channel, have all of it (PhKeyframe::numbers)
  // and say only when and how it comes to the next; decompose has nothing to
  // give, compose takes what numbersOf gave.
  virtual bool isWhole() const { return false; }
  // Those of a value: one per channel, or all of a whole one.
  virtual std::vector<double> numbersOf(const PhVariant &value) const;
  // The keys they make at a time, one for each channel.
  std::vector<PhKeyframe> keysOf(std::span<const double> numbers, double time,
                                 PhKeyInterp interp) const;

  // How a key recorded without saying leads into the next one.
  virtual PhKeyInterp recordedInterp() const { return PhKeyInterp::Auto; }

  // Sample every channel and recombine. The default evaluates each channel
  // independently then composes; adapters whose interpolation is not
  // component-wise (quaternion slerp) override this.
  virtual PhVariant sample(const std::vector<PhAnimationChannel> &channels,
                           double time) const;

  // `part` of the way (0..1) from one value to another: what is between two
  // clips while one gives way to the other. A value there is nothing between
  // -- a flag, a whole one -- is the second at once.
  virtual PhVariant blend(const PhVariant &from, const PhVariant &to,
                          double part) const;
};

// Global registry keyed by reflected type name ("float", "Vector3f", ...).
class PH_API PhAnimationAdapterRegistry {
public:
  static void registerAdapter(const std::string &typeName,
                              std::shared_ptr<PhAnimationValueAdapter> adapter);
  // Exact match, or the scalar fallback for any numeric/enum type name.
  static PhAnimationValueAdapter *find(const std::string &typeName);
  static PhAnimationValueAdapter *scalarFallback();
};
