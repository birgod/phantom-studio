#pragma once

#include "reflection/PhApi.hpp"
#include "reflection/PhVariant.hpp"

#include <cstddef>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

class PhTensor;

// Numbers with a name each, in an order: the faders of a mixer, the channels of
// a light. Each is what it is now; one that is a wave is the audio's. What a
// "channels" pin carries, beside a single number, a vector, a colour and
// everything else PhNumericValue reads.
//
// Shared by all it reaches, so nobody changes one: a node makes another, which
// has the same names at no cost.
class PH_API PhChannels {
public:
  using Names = std::vector<std::string>;

  // As many names as values; the names are each another's.
  PhChannels(std::shared_ptr<const Names> names, std::vector<double> values);

  const std::shared_ptr<const Names> &names() const { return _names; }
  const std::vector<double> &values() const { return _values; }
  size_t size() const { return _values.size(); }
  // 0 of none.
  double first() const { return _values.empty() ? 0.0 : _values.front(); }
  std::optional<double> value(std::string_view name) const;
  bool operator==(const PhChannels &other) const;

  // ch1, ch2 ... for what has no names.
  static std::shared_ptr<const Names> numbered(size_t count);
  // The numbers of a tensor in the order they are in. Nothing of a type that
  // is not read (16-bit floats).
  static std::optional<std::vector<double>> numbersOf(const PhTensor &tensor);
  // Gives every name that was there before a number: level, level_2.
  static void makeUnique(Names &names);

  // A pin's value as channels. What has no names of its own is named after
  // `name`, when there is one: a number `name`, a vector name.x and name.y, a
  // list name1 and name2. Of an object, those of its members that are numbers.
  // Nothing for what is no number at all.
  static std::shared_ptr<PhChannels> from(const PhVariant &value,
                                          std::string_view name = {});

private:
  std::shared_ptr<const Names> _names;
  std::vector<double> _values;
};

// Words that say which channels, by their names: "fader* ch[1-8] !ch3". `*` is
// any text, `?` any one character and [1-8] a number from 1 to 8; a word with !
// takes away from what those before it chose, and from everything when it is
// the first.
class PH_API PhChannelPattern {
public:
  explicit PhChannelPattern(std::string word);

  const std::string &word() const { return _word; }
  bool excludes() const { return _excludes; }
  // Whether it can only be one name.
  bool isName() const { return _isName; }
  // What `*`, `?` and [ ] stood for, in order; nothing when it is another name.
  std::optional<std::vector<std::string>> match(std::string_view name) const;

  // The words of a text, apart by spaces and commas.
  static std::vector<PhChannelPattern> read(std::string_view text);

private:
  struct Part {
    enum class Kind { Text, Any, One, Number };
    Kind kind = Kind::Text;
    std::string text;
    long long from = 0;
    long long to = 0;
  };
  bool matchFrom(size_t part, std::string_view rest,
                 std::vector<std::string> &stoodFor) const;

  std::string _word;
  bool _excludes = false;
  bool _isName = true;
  std::vector<Part> _parts;
};
