#pragma once

#include "reflection/PhApi.hpp"
#include "reflection/PhVariant.hpp"

#include <array>
#include <cstddef>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

// What an expression works with: one to four numbers. A truth value is a
// number, 1 or 0, that is given back as a truth value.
struct PH_API PhExpressionValue {
  std::array<double, 4> v{};
  int width = 1;
  bool truth = false;

  PhExpressionValue() = default;
  PhExpressionValue(double value) : v{value} {}

  // A number, a truth value, text that is a number, a vector, a colour, or a
  // list of up to four numbers. Nothing at all is 0; anything else is not one.
  static std::optional<PhExpressionValue> from(const PhVariant &value);
  // One number as a number, more as a vector.
  PhVariant toVariant() const;
  bool isFinite() const;
};

// A formula someone typed: "sin(time * 2) * 0.5 + 0.5". It reads numbers and
// gives numbers, and there is nothing else it can do, so one that came with
// somebody's project is safe to run.
//
// + - * / % ** , comparisons, && || ! (or and, or, not), a ? b : c, functions,
// and .x .y .z .w (.r .g .b .a) of a vector. A single number goes with a vector
// of any size. Angles are in radians. Dividing by zero gives 0, as the Math
// node does, and % has the sign of what it divides by, so a value that counts
// down wraps like one that counts up.
//
// A name that is no function and no constant (pi, tau, true, false) is a value
// whoever evaluates it gives: names() says which.
//
// Read once, evaluated from any thread.
class PH_API PhExpression {
public:
  PhExpression();
  explicit PhExpression(std::string_view text);

  // Why it cannot be read; empty when it can. A sentence for whoever typed it.
  const std::string &error() const;

  // The names it asks for, each once, in the order they are written.
  const std::vector<std::string> &names() const;

  // Its value, with one of `given` for each of names(). Nothing when it could
  // not be read, or the values do not go together; `error` then says why.
  std::optional<PhExpressionValue>
  evaluate(std::span<const PhExpressionValue> given,
           std::string *error = nullptr) const;

  // Every function it knows, as "clamp(x, min, max)".
  static std::vector<std::string> functions();

  struct Program;

private:
  std::shared_ptr<const Program> _program;
};
