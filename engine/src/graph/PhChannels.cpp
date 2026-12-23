#include "graph/PhChannels.hpp"

#include "graph/PhNumericValue.hpp"
#include "ml/PhTensor.hpp"

#include <algorithm>
#include <charconv>
#include <cstring>
#include <format>
#include <map>
#include <mutex>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace {

template <typename T>
std::vector<double> numbersAs(const PhTensor &tensor, size_t count) {
  std::vector<double> numbers(count);
  const uint8_t *data = tensor.data();
  for (size_t i = 0; i < count; ++i) {
    T value;
    std::memcpy(&value, data + i * sizeof(T), sizeof(T));
    numbers[i] = static_cast<double>(value);
  }
  return numbers;
}

bool isDigit(char c) { return c >= '0' && c <= '9'; }

// The whole of it a number without a sign.
std::optional<long long> wholeNumber(std::string_view text) {
  long long number = 0;
  const auto [end, error] =
      std::from_chars(text.data(), text.data() + text.size(), number);
  if (text.empty() || !isDigit(text.front()) || error != std::errc() ||
      end != text.data() + text.size())
    return std::nullopt;
  return number;
}

// How many bytes the character at the start of `text` has.
size_t characterSize(std::string_view text) {
  size_t size = 1;
  while (size < text.size() &&
         (static_cast<unsigned char>(text[size]) & 0xC0) == 0x80)
    ++size;
  return size;
}

} // namespace

PhChannels::PhChannels(std::shared_ptr<const Names> names,
                       std::vector<double> values)
    : _names(std::move(names)), _values(std::move(values)) {
  if (!_names || _names->size() != _values.size())
    _names = numbered(_values.size());
}

std::optional<double> PhChannels::value(std::string_view name) const {
  const auto found = std::ranges::find(*_names, name);
  if (found == _names->end())
    return std::nullopt;
  return _values[static_cast<size_t>(found - _names->begin())];
}

bool PhChannels::operator==(const PhChannels &other) const {
  return _values == other._values &&
         (_names == other._names || *_names == *other._names);
}

std::shared_ptr<const PhChannels::Names> PhChannels::numbered(size_t count) {
  // Asked for by every value of every step, and always for the same few.
  constexpr size_t kMostKept = 4096;
  static std::mutex mutex;
  static std::unordered_map<size_t, std::shared_ptr<const Names>> made;
  const std::lock_guard lock(mutex);
  if (const auto known = made.find(count); known != made.end())
    return known->second;
  auto names = std::make_shared<Names>();
  names->reserve(count);
  for (size_t i = 1; i <= count; ++i)
    names->push_back("ch" + std::to_string(i));
  if (count <= kMostKept)
    made.emplace(count, names);
  return names;
}

std::optional<std::vector<double>>
PhChannels::numbersOf(const PhTensor &tensor) {
  if (!tensor.isValid())
    return std::nullopt;
  const auto count = static_cast<size_t>(tensor.elementCount());
  switch (tensor.dtype()) {
  case PhTensorDType::Float32:
    return numbersAs<float>(tensor, count);
  case PhTensorDType::Float64:
    return numbersAs<double>(tensor, count);
  case PhTensorDType::Int64:
    return numbersAs<int64_t>(tensor, count);
  case PhTensorDType::Int32:
    return numbersAs<int32_t>(tensor, count);
  case PhTensorDType::UInt8:
  case PhTensorDType::Bool:
    return numbersAs<uint8_t>(tensor, count);
  case PhTensorDType::Unknown:
  case PhTensorDType::Float16:
    break;
  }
  return std::nullopt;
}

void PhChannels::makeUnique(Names &names) {
  std::unordered_set<std::string> taken;
  std::unordered_map<std::string, size_t> next;
  for (std::string &name : names) {
    if (taken.insert(name).second)
      continue;
    size_t &number = next.try_emplace(name, 2).first->second;
    std::string numbered;
    do
      numbered = std::format("{}_{}", name, number++);
    while (!taken.insert(numbered).second);
    name = std::move(numbered);
  }
}

std::shared_ptr<PhChannels> PhChannels::from(const PhVariant &value,
                                             std::string_view name) {
  if (auto channels = value.getAs<PhChannels>())
    return channels;
  if (const auto object = value.getAs<std::map<std::string, PhVariant>>()) {
    Names names;
    std::vector<double> values;
    for (const auto &[key, member] : *object)
      if (member.isNumeric()) {
        names.push_back(key);
        values.push_back(member.toReal());
      }
    return std::make_shared<PhChannels>(
        std::make_shared<const Names>(std::move(names)), std::move(values));
  }
  auto numbers = PhNumericValue::from(value);
  if (!numbers)
    return nullptr;
  auto names = numbers->channelNames();
  if (!name.empty()) {
    using Kind = PhNumericValue::Kind;
    Names own;
    if (numbers->kind == Kind::Number)
      own.emplace_back(name);
    else if (numbers->kind == Kind::Vector || numbers->kind == Kind::Color ||
             numbers->kind == Kind::Rotation)
      for (const std::string &part : *names)
        own.push_back(std::format("{}.{}", name, part));
    else
      for (size_t i = 1; i <= numbers->count(); ++i)
        own.push_back(std::format("{}{}", name, i));
    names = std::make_shared<const Names>(std::move(own));
  }
  return std::make_shared<PhChannels>(std::move(names),
                                      std::move(numbers->numbers));
}

PhChannelPattern::PhChannelPattern(std::string word) : _word(std::move(word)) {
  std::string_view rest = _word;
  if (rest.starts_with('!')) {
    _excludes = true;
    rest.remove_prefix(1);
  }
  const auto add = [this](Part part) {
    _isName = false;
    _parts.push_back(std::move(part));
  };
  while (!rest.empty()) {
    if (rest.front() == '*' || rest.front() == '?') {
      const auto kind = rest.front() == '*' ? Part::Kind::Any : Part::Kind::One;
      // Two * say no more than one.
      if (kind != Part::Kind::Any || _parts.empty() ||
          _parts.back().kind != kind)
        add({kind, {}, 0, 0});
      rest.remove_prefix(1);
      continue;
    }
    if (rest.front() == '[') {
      const size_t dash = rest.find('-');
      const size_t close = rest.find(']');
      if (dash != rest.npos && close != rest.npos && dash < close) {
        const auto from = wholeNumber(rest.substr(1, dash - 1));
        const auto to = wholeNumber(rest.substr(dash + 1, close - dash - 1));
        if (from && to) {
          add({Part::Kind::Number,
               {},
               std::min(*from, *to),
               std::max(*from, *to)});
          rest.remove_prefix(close + 1);
          continue;
        }
      }
    }
    if (_parts.empty() || _parts.back().kind != Part::Kind::Text)
      _parts.emplace_back();
    _parts.back().text += rest.front();
    rest.remove_prefix(1);
  }
}

std::optional<std::vector<std::string>>
PhChannelPattern::match(std::string_view name) const {
  std::vector<std::string> stoodFor;
  if (!matchFrom(0, name, stoodFor))
    return std::nullopt;
  return stoodFor;
}

bool PhChannelPattern::matchFrom(size_t index, std::string_view rest,
                                 std::vector<std::string> &stoodFor) const {
  if (index == _parts.size())
    return rest.empty();
  const Part &part = _parts[index];
  if (part.kind == Part::Kind::Text)
    return rest.starts_with(part.text) &&
           matchFrom(index + 1, rest.substr(part.text.size()), stoodFor);

  // Whether the rest goes on after `size` bytes of it are taken for this part.
  const auto takes = [&](size_t size) {
    stoodFor.emplace_back(rest.substr(0, size));
    if (matchFrom(index + 1, rest.substr(size), stoodFor))
      return true;
    stoodFor.pop_back();
    return false;
  };
  if (part.kind == Part::Kind::One)
    return !rest.empty() && takes(characterSize(rest));
  if (part.kind == Part::Kind::Number) {
    // All of its digits: [1-2] is not the 1 of 12.
    const auto digits = static_cast<size_t>(
        std::ranges::find_if_not(rest, isDigit) - rest.begin());
    const auto number = wholeNumber(rest.substr(0, digits));
    return number && *number >= part.from && *number <= part.to &&
           takes(digits);
  }
  if (index + 1 == _parts.size())
    return takes(rest.size());
  for (size_t size = rest.size() + 1; size-- > 0;)
    if (takes(size))
      return true;
  return false;
}

std::vector<PhChannelPattern> PhChannelPattern::read(std::string_view text) {
  constexpr std::string_view kBetween = " ,\t\r\n";
  std::vector<PhChannelPattern> words;
  while (true) {
    const size_t begin = text.find_first_not_of(kBetween);
    if (begin == text.npos)
      return words;
    text.remove_prefix(begin);
    const size_t end = std::min(text.find_first_of(kBetween), text.size());
    words.emplace_back(std::string(text.substr(0, end)));
    text.remove_prefix(end);
  }
}
