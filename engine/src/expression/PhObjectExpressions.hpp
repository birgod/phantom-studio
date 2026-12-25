#pragma once

#include "math/PhExpression.hpp"
#include "reflection/PhApi.hpp"
#include "reflection/PhVariant.hpp"

#include <atomic>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

class PhObject;
class PhPropertyInfo;

// What became of a value sent to a property of another scene, told by the
// thread of that one.
struct PhLinkReceipt {
  std::atomic<bool> arrived{false};
  // What the property then had: it may not take just any. Read once it has
  // arrived.
  std::optional<PhExpressionValue> took;
};

// The formulas an object's properties are worked out from while it plays:
// "position.x" from "sin(time * 2)", "intensity" from "@Slider.value * 100".
// PhExpressionRunner is what works them out.
//
// Under each is the value a person set by hand. An expression puts its own in
// the property only while it plays; the hand-set one is what is saved, what
// comes back when it stops, and what is there while the expression has no
// answer.
//
// Instead of a formula there may be a link, "<-> @Slider.value": the two
// properties are then one value, which is the Slider's. Whichever of them is
// changed, by a hand, an undo, a script or a timeline, the other follows, while
// the scene plays and while it does not. One that cannot be set (what a sensor
// reads, or what an expression drives) is only followed.
//
// Or a formula that takes the property over rather than having it from the
// start, for a knob that is not where the value is: "~> @Faders.cc21" sets it
// from when it comes to something else than before, "|> @Faders.cc21" from when
// it passes the value there is. Whoever else sets the property has it from then
// on, until the knob takes it over again: a snapshot that is recalled stays.
//
// Touched on the thread of the object it is on.
class PH_API PhObjectExpressions
    : public std::enable_shared_from_this<PhObjectExpressions> {
public:
  // When a formula sets its property though another value is in it.
  enum class Takeover {
    Jump,   // at once, and always
    Moved,  // from when it comes to another value than before
    Passed, // from when it is, or has passed, the value there is
  };

  struct Entry {
    // Objects by their ids, so that renaming one breaks nothing
    // (PhExpressionNames turns names into ids and back).
    std::string text;
    PhExpression expression;
    // What it last came to, and why it has no answer.
    PhVariant result;
    std::string error;

    // Of a link: whether what is typed here goes nowhere, and the two values as
    // they were last brought together. Which of them changed since says which
    // way it goes.
    bool link = false;
    bool onlyFollows = false;
    std::optional<PhExpressionValue> mine;
    std::optional<PhExpressionValue> theirs;
    // Sent to another scene, and not yet seen in what that one publishes.
    std::shared_ptr<PhLinkReceipt> sent;
    int patience = 0; // steps it is still waited for

    // Of one that takes over: whether it has, with which value, and otherwise
    // what it came to last and which of its numbers have passed.
    Takeover takeover = Takeover::Jump;
    bool hasTaken = false;
    std::optional<PhExpressionValue> set;
    std::optional<PhExpressionValue> last;
    unsigned passed = 0;
    bool isStill = false; // it had no value yet: a knob nobody has moved
  };
  // By what they are of: a property, or one number of it ("position.x").
  using Entries = std::map<std::string, Entry, std::less<>>;

  // One of those names taken apart.
  struct PH_API Target {
    std::string property;
    int part = -1; // 0 to 3; all of it when negative
    explicit Target(std::string_view key);
    Target(std::string property, int part)
        : property(std::move(property)), part(part) {}
    unsigned parts() const { return part < 0 ? 0b1111u : 1u << part; }
    // Of all the numbers of the property, the ones meant.
    PhExpressionValue of(const PhExpressionValue &all) const;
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

  // "<-> @Slider.value" from "@Slider.value", and back; nothing for a text that
  // is no link.
  static std::string link(std::string_view reference);
  static std::optional<std::string_view> linkedTo(std::string_view text);
  // How the formula `text` takes over, and the same one doing so in another
  // way.
  static Takeover takeoverOf(std::string_view text);
  static std::string withTakeover(std::string_view text, Takeover takeover);
  // What is written before the formula itself ("<->", "~>", "|>" or nothing),
  // and the formula.
  static std::pair<std::string_view, std::string_view>
  split(std::string_view text);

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
  // For the one that keeps links: null when there is no such entry.
  static Entry *entry(PhObject &object, const std::string &key);
  // Sets the property itself, as a hand does. What is wrong, empty when
  // nothing.
  static std::string assign(PhObject &object, const Target &target,
                            const PhExpressionValue &value);

  // Keeps what is in the properties now as what was set by hand.
  static void begin(PhObject &object);
  // Puts `value` in the property. What is wrong with it, empty when nothing.
  static std::string write(PhObject &object, const Target &target,
                           const PhExpressionValue &value);
  // Puts the hand-set value back, unless something has set the property since
  // the expression did.
  static void letGo(PhObject &object, const Target &target);
  static void letGo(PhObject &object);
  // Whether the property has a value in it now that is not a hand's to set: an
  // expression's, or that of something it is linked to and only follows. One
  // that takes over leaves it a hand's.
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
