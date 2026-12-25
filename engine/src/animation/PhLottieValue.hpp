#pragma once

#include "math/PhVector.hpp"
#include "serialization/PhArchive.hpp"

#include <cstddef>
#include <optional>
#include <vector>

// A property in a Lottie file: a row of numbers that stays as it is, or goes
// from key to key. As the file says it: ThorVG has values of its own, which it
// does not tell, and no keys.
class PhLottieValue {
public:
  struct Key {
    double at = 0.0; // in frames of its composition
    std::vector<double> numbers;
    // Until the next one it stays as it is.
    bool holds = false;
    // How it leaves this key and arrives at the next (PhTween::bezier): one for
    // all numbers, or one for each. Straight on without.
    std::vector<PhVector2f> leave, arrive;
    // A place may go along a curve: where its handles are, from this key and
    // from the next one. As far as it has gone along that is what is eased.
    std::vector<double> out, in;

    bool isEased() const { return !leave.empty(); }
    PhVector2f leaves(size_t number) const;
    PhVector2f arrives(size_t number) const;
  };

  PhLottieValue() = default;
  // One that stays.
  explicit PhLottieValue(std::vector<double> numbers);
  // Of a property as it is in the file. `count` numbers, those that are not
  // there `otherwise`; as many as there are for 0.
  static PhLottieValue of(const PhArchive &property, size_t count,
                          double otherwise = 0.0);
  // Of a path: x and y of each point, then of its handle in and of that out,
  // both from the point on.
  static constexpr size_t kPoint = 6;
  static PhLottieValue pathOf(const PhArchive &property);
  bool isClosed() const { return _closed; } // of a path
  // The numbers of a gradient: `count` stops of 4, where they are and their
  // colour, and then those of 2, how opaque it is there. As one row of 5
  // numbers for each stop.
  static std::vector<double> stopsOf(const std::vector<double> &from,
                                     size_t count);

  // In the order of their times; none where it stays as it is, also where all
  // keys say the same.
  const std::vector<Key> &keys() const { return _keys; }
  bool moves() const { return !_keys.empty(); }
  size_t count() const { return _numbers.size(); }

  std::vector<double> at(double frame) const;
  double at(double frame, size_t number) const;
  // Which key it is on the way from; nothing before the first and after the
  // last.
  std::optional<size_t> keyBefore(double frame) const;
  // Whether it leaves the straight line on the way from this key.
  bool goesAlongACurve(size_t key) const;
  // Which way it goes then, in radians, Y as the numbers have it. The way it
  // starts out before the first key, and the last way after the last.
  double direction(double frame) const;

private:
  template <typename Read>
  static PhLottieValue read(const PhArchive &keys, const Read &numbers);
  void settle();

  std::vector<double> _numbers; // the first ones where it moves
  std::vector<Key> _keys;
  bool _closed = false;
};
