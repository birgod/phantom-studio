#pragma once

#include "graph/PhChannels.hpp"
#include "ml/PhTensor.hpp"
#include "reflection/PhApi.hpp"
#include "reflection/PhVariant.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <utility>
#include <vector>

// A pin's value as the numbers it is made of, for a node that does the same to
// each of them, and back as what it was: a colour stays a colour, and channels
// keep their names.
struct PH_API PhNumericValue {
  enum class Kind {
    Number,
    Vector,
    Color,
    Rotation, // a quaternion's x, y, z and w
    Channels,
    List,   // of more than four numbers; of fewer it is a vector
    Object, // whose members are all numbers
    Tensor, // of any shape
  };

  Kind kind = Kind::Number;
  std::vector<double> numbers{0.0};
  // Of channels and of an object.
  std::shared_ptr<const PhChannels::Names> names;
  // Of a tensor.
  std::vector<int64_t> shape;
  PhTensorLayout layout = PhTensorLayout::Unknown;

  size_t count() const { return numbers.size(); }
  std::span<double> all() { return numbers; }
  std::span<const double> all() const { return numbers; }

  // What PhExpressionValue takes, and what else is listed above. Nothing for
  // anything else, and for no value at all.
  static std::optional<PhNumericValue> from(const PhVariant &value);
  // A rotation is given back at length 1, and a tensor in 32-bit floats.
  PhVariant toVariant() const;

  // What its numbers are called: x, y, z and w of a vector, r, g, b and a of a
  // colour, ch1, ch2 ... where they have no names.
  std::shared_ptr<const PhChannels::Names> channelNames() const;

  bool isFinite() const;
  // Whether the numbers of one mean what those of the other do.
  bool isLike(const PhNumericValue &other) const;
  // The other way of writing the same rotation, when that is the one nearer to
  // `other`: what goes from one to the other then goes the short way. Of a
  // rotation only. True when it turned.
  bool turnTowards(const PhNumericValue &other);
};

// Which number of one value goes with which of another.
enum class PhChannelMatch {
  Position, // the first with the first
  Name,
};

// Several values worked on number by number, for a node with an input for each.
// The answer is what the first of them with more than one number is, and
// number by number is what the node says; a single number goes with every one.
class PH_API PhNumericMatch {
public:
  PhNumericMatch(std::span<const PhVariant *const> values,
                 PhChannelMatch match);
  PhNumericMatch(const PhNumericMatch &) = delete;
  PhNumericMatch &operator=(const PhNumericMatch &) = delete;

  // How many times there is something to work out.
  size_t count() const { return _lead ? _lead->count() : 1; }
  // The numbers of the `index`th time, one for each value. False when one has
  // none for it; the first value always has.
  bool read(size_t index, std::span<double> numbers) const;
  PhVariant answer(std::vector<double> numbers) const;

private:
  struct Side {
    std::optional<PhNumericValue> many;
    double one = 0.0;
    // Where the numbers of the answer are in `many`, when not in its order.
    std::optional<std::vector<size_t>> places;
  };
  std::vector<Side> _sides;
  const PhNumericValue *_lead = nullptr;
};

// `work` done to every number there is of the values; what one of them has no
// number for stays as it is in the first.
template <size_t N, typename Work>
PhVariant phForEachNumber(const std::array<const PhVariant *, N> &values,
                          PhChannelMatch match, Work &&work) {
  std::array<double, N> numbers{};
  if (std::ranges::none_of(
          values, [](const PhVariant *each) { return each->isObjectRef(); })) {
    for (size_t i = 0; i < N; ++i)
      numbers[i] = values[i]->toReal();
    return PhVariant(static_cast<double>(work(numbers)));
  }
  const PhNumericMatch matched(values, match);
  std::vector<double> answer(matched.count());
  for (size_t i = 0; i < answer.size(); ++i)
    answer[i] = matched.read(i, numbers) ? work(numbers) : numbers[0];
  return matched.answer(std::move(answer));
}

// How many channels a node makes at most.
inline constexpr int kPhMostMadeChannels = 4096;

// The numbers of a node that makes them: `work(shift, index, spreads)` for each
// of `count`, one number or channels ch1, ch2 .... `shift` is what comes in,
// the same for all of them; where that is many numbers itself, it is one for
// each of those, in place of `count`, and `spreads` is false.
template <typename Work>
PhVariant phMakeNumbers(const PhVariant &shift, int count, Work &&work) {
  const auto finite = [](double x) { return std::isfinite(x) ? x : 0.0; };
  if (shift.isObjectRef())
    if (auto many = PhNumericValue::from(shift);
        many && many->count() > 1 &&
        many->kind != PhNumericValue::Kind::Rotation) {
      for (size_t i = 0; i < many->count(); ++i)
        many->numbers[i] = work(finite(many->numbers[i]), i, false);
      return many->toVariant();
    }
  const auto single = PhNumericValue::from(shift);
  const double all =
      single && single->count() == 1 ? finite(single->numbers.front()) : 0.0;
  if (count <= 1)
    return PhVariant(static_cast<double>(work(all, size_t{0}, true)));
  std::vector<double> made(static_cast<size_t>(count));
  for (size_t i = 0; i < made.size(); ++i)
    made[i] = work(all, i, true);
  return PhVariant(std::make_shared<PhChannels>(
      PhChannels::numbered(made.size()), std::move(made)));
}
