#pragma once

#include "math/PhExpression.hpp"
#include "reflection/PhApi.hpp"
#include "reflection/PhVariant.hpp"

#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

class PhObject;
class PhPropertyInfo;

// The formulas an object's properties are worked out from while it plays:
// "position.x" from "sin(time * 2)", "intensity" from "@Slider.value * 100".
// PhExpressionRunner is what works them out.
//
// Under each is the value a person set by hand. An expression puts its own in
// the property only while it plays; the hand-set one is what is saved, what
// comes back when it stops, and what is there while the expression has no
// answer.
//
// Touched on the thread of the object it is on.
class PH_API PhObjectExpressions
    : public std::enable_shared_from_this<PhObjectExpressions> {
public:
  struct Entry {
    // Objects by their ids, so that renaming one breaks nothing
    // (PhExpressionNames turns names into ids and back).
    std::string text;
    PhExpression expression;
    // What it last came to, and why it has no answer.
    PhVariant result;
    std::string error;
  };
  // By what they are of: a property, or one number of it ("position.x").
  using Entries = std::map<std::string, Entry, std::less<>>;

  // One of those names taken apart.
  struct PH_API Target {
    std::string property;
    int part = -1; // 0 to 3; all of it when negative
    explicit Target(std::string_view key);
    unsigned parts() const { return part < 0 ? 0b1111u : 1u << part; }
  };

  PhObjectExpressions() = default;
  ~PhObjectExpressions();
  PhObjectExpressions(const PhObjectExpressions &) = delete;
  PhObjectExpressions &operator=(const PhObjectExpressions &) = delete;

  // Empty for an object without any.
  static const Entries &of(const PhObject &object);
  // No text takes it away, and the hand-set value is back. One of the whole
  // property and those of its parts replace each other.
  static void set(PhObject &object, const std::string &key,
                  const std::string &text);
  // All of them, as {"position.x": "..."}; nothing when there are none.
  static PhVariant texts(const PhObject &object);
  static void setTexts(PhObject &object, const PhVariant &texts);
  // Why `key` cannot have one, empty when it can: a number, a truth value, a
  // vector or a colour that can be set.
  static std::string whyNot(const PhObject &object, std::string_view key);

  // Whether any object has any, and a number that changes whenever the ones of
  // some object do.
  static bool any();
  static uint64_t revision();

  // --- For what works them out ---------------------------------------------

  // The property as numbers; nothing for one that is none.
  static std::optional<PhExpressionValue> read(const PhObject &object,
                                               const std::string &property);
  // `base` with `value` in the place `target` says, as the property takes it:
  // one number goes to all of a vector, and leaves the alpha of a colour.
  static std::optional<PhExpressionValue>
  fit(const PhObject &object, const Target &target, PhExpressionValue base,
      const PhExpressionValue &value, std::string &error);

  static void tell(PhObject &object, const std::string &key, PhVariant result,
                   std::string error);

  // Keeps what is in the properties now as what was set by hand.
  static void begin(PhObject &object);
  // Puts `value` in the property. What is wrong with it, empty when nothing.
  static std::string write(PhObject &object, const Target &target,
                           const PhExpressionValue &value);
  // Puts the hand-set value back, unless something has set the property since
  // the expression did.
  static void letGo(PhObject &object, const Target &target);
  static void letGo(PhObject &object);
  // Whether the property has an expression's value in it now.
  static bool isDriving(const PhObject &object, std::string_view key);

  // What a file gets for a property that now has the value `current`.
  static PhVariant savedValue(const PhObject &object,
                              const PhPropertyInfo &property,
                              PhVariant current);

private:
  // A property an expression writes to.
  struct Held {
    unsigned parts = 0;     // of it, the ones an expression writes
    PhExpressionValue hand; // those parts as they were set by hand
    bool wrote = false;
    PhExpressionValue written;
    // The same as the property gives it back: an angle may come back as an
    // equal one, a colour rounded.
    PhExpressionValue back;
    // What a file has instead of this property (PhMeta::SavedAs).
    struct Saved {
      std::string property;
      PhVariant hand;
      PhVariant after;
    };
    std::vector<Saved> savedAs;
  };

  Entries _entries;
  std::map<std::string, Held, std::less<>> _held;

  void changed(size_t before);
};
