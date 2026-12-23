#pragma once

#include "reflection/PhApi.hpp"
#include "reflection/PhVariant.hpp"

#include <array>
#include <bit>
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

// A property of an object an expression reads: "@Slider.value". Which object
// that is, is for whoever evaluates it to find (PhExpressionNames).
struct PH_API PhExpressionReference {
  // Where it says which object, from the @ up to the dot before the property.
  size_t at = 0;
  size_t length = 0;
  // Its name, a path of names ("Group/Slider"), "self", or its id: "@[id]".
  std::string object;
  bool byId = false;
  // The component of it that is meant, by its type: "@Lamp#LightComponent3d".
  std::string component;
  std::string property;
  // Which of the property's numbers are used, a bit for each: those picked
  // right after it, or all.
  unsigned parts = 0b1111;

  // 0 to 3 when it is one of them that is used, and -1 otherwise.
  int part() const {
    return std::has_single_bit(parts) ? std::countr_zero(parts) : -1;
  }
};

// A function that whoever evaluates an expression has for it, of single
// numbers.
struct PH_API PhExpressionFunction {
  std::string name;
  std::string takes; // "row, value"
  int least = 0;
  int most = 0;
};

// Where those are called (PhExpression::evaluateNumbers).
class PH_API PhExpressionCaller {
public:
  virtual ~PhExpressionCaller() = default;
  virtual double call(size_t function, const double *given, int count) = 0;
};

// A formula someone typed: "sin(time * 2) * 0.5 + 0.5". It reads numbers and
// gives numbers, and there is nothing else it can do, so one that came with
// somebody's project is safe to run.
//
// + - * / % ** , comparisons, && || ! (or and, or, not), a ? b : c, functions,
// and .x .y .z .w (.r .g .b .a) of a vector. A single number goes with a vector
// of any size. Angles are in radians. Dividing by zero gives 0, as the Math
// node does, and % has the sign of what it divides by, so a value that counts
// down wraps like one that counts up. The bits of whole numbers have functions
// rather than signs: bitand(x, 255).
//
// A name that is no function and no constant (pi, tau, true, false) is a value
// whoever evaluates it gives: names() says which. So is a property of an
// object, @Name.property, with quotes when the name is more than letters and
// digits: @"Front Light".intensity. references() says which.
//
// Read once, evaluated from any thread.
class PH_API PhExpression {
public:
  PhExpression();
  explicit PhExpression(std::string_view text);
  // One that may call `functions` too. Those can do something, not only give a
  // number, and so when they are called matters: from left to right, in a ? b :
  // c only the one that is chosen, after && and || only when it is asked for,
  // and several formulas with a ; between them one after the other, of which
  // the last is the value. A name of theirs is still free for a value.
  //
  // It is worked out with evaluateNumbers() only.
  PhExpression(std::string_view text,
               std::span<const PhExpressionFunction> functions);

  // Why it cannot be read; empty when it can. A sentence for whoever typed it.
  const std::string &error() const;

  // The names it asks for, each once, in the order they are written.
  const std::vector<std::string> &names() const;

  // The properties it reads, in the order they are written.
  const std::vector<PhExpressionReference> &references() const;

  // The one property it is, when it is nothing else: "@Slider.value", or one
  // number of it, "@Cube.position.x". Null for any formula.
  const PhExpressionReference *onlyReference() const;

  // Its value, with one of `given` for each of names() and then for each of
  // references(). Nothing when it could not be read, or the values do not go
  // together; `error` then says why.
  std::optional<PhExpressionValue>
  evaluate(std::span<const PhExpressionValue> given,
           std::string *error = nullptr) const;

  // The same for single numbers and nothing else, as often as a sound has
  // samples. Of vectors there is nothing here: numbersNeeded() says whether it
  // can be worked out this way, and how much room it takes: nothing when not,
  // with why in `error`.
  std::optional<size_t> numbersNeeded(std::string *error = nullptr) const;
  // Its value, with one of `given` for each of names() and room for
  // numbersNeeded() at `room`. Allocates and throws nothing. What is no number
  // is given back as it is.
  double evaluateNumbers(const double *given, double *room,
                         PhExpressionCaller *caller = nullptr) const;
  // Whether it calls this one of the functions it was given.
  bool calls(size_t function) const;

  // Every function it knows, as "clamp(x, min, max)".
  static std::vector<std::string> functions();

  struct Program;

private:
  std::shared_ptr<const Program> _program;
};
