#include "network/PhBinaryFormat.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cctype>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <limits>
#include <vector>

namespace {

enum class Order : uint8_t { Little, Big };

struct Item {
  char code = 0; // b B h H i I q Q f d ? x s, or [ and ]
  Order order = Order::Little;
  size_t count = 1;   // x: zero bytes; s: its length (0 for its own)
  bool sized = false; // s with a length
  enum class Kind : uint8_t { None, Name, Number, Text } kind = Kind::None;
  std::string name; // or the text
  double number = 0.0;
  size_t end = 0; // [: where its ] is
};

size_t widthOf(char code) {
  switch (code) {
  case 'b':
  case 'B':
  case '?':
    return 1;
  case 'h':
  case 'H':
    return 2;
  case 'i':
  case 'I':
  case 'f':
    return 4;
  case 'q':
  case 'Q':
  case 'd':
    return 8;
  default:
    return 0;
  }
}

template <typename T> void put(std::string &out, T value, Order order) {
  auto bytes = std::bit_cast<std::array<char, sizeof(T)>>(value);
  const bool little = std::endian::native == std::endian::little;
  if (little != (order == Order::Little))
    std::reverse(bytes.begin(), bytes.end());
  out.append(bytes.data(), bytes.size());
}

template <typename T> T held(double value) {
  if (!std::isfinite(value))
    return value > 0 ? std::numeric_limits<T>::max()
                     : (value < 0 ? std::numeric_limits<T>::min() : T(0));
  const double r = std::round(value);
  // Through long double: a 64-bit limit is not exactly a double.
  const long double lo =
      static_cast<long double>(std::numeric_limits<T>::min());
  const long double hi =
      static_cast<long double>(std::numeric_limits<T>::max());
  const long double v = std::clamp(static_cast<long double>(r), lo, hi);
  if (v >= hi)
    return std::numeric_limits<T>::max();
  return static_cast<T>(v);
}

bool readNumber(std::string_view text, double &out) {
  if (text.empty())
    return false;
  bool negative = false;
  std::string_view digits = text;
  if (digits.front() == '-' || digits.front() == '+') {
    negative = digits.front() == '-';
    digits.remove_prefix(1);
  }
  if (digits.size() > 2 && digits[0] == '0' &&
      (digits[1] == 'x' || digits[1] == 'X')) {
    uint64_t v = 0;
    const auto [p, ec] = std::from_chars(digits.data() + 2,
                                         digits.data() + digits.size(), v, 16);
    if (ec != std::errc() || p != digits.data() + digits.size())
      return false;
    out = negative ? -static_cast<double>(v) : static_cast<double>(v);
    return true;
  }
  // from_chars takes a minus but not a plus.
  const std::string_view plain = text.front() == '+' ? digits : text;
  const auto [p, ec] =
      std::from_chars(plain.data(), plain.data() + plain.size(), out);
  return ec == std::errc() && p == plain.data() + plain.size();
}

} // namespace

struct PhBinaryFormat::Impl {
  std::vector<Item> items;

  bool write(const Item &item, const PhBinaryValue *value, std::string &out,
             std::string *error) const {
    if (item.code == 'x') {
      out.append(item.count, '\0');
      return true;
    }
    if (item.code == 's') {
      std::string text;
      if (const auto *s = std::get_if<std::string>(value)) {
        text = *s;
      } else {
        // A number as text: what it reads as, the shortest way.
        const double n = std::get<double>(*value);
        char buffer[32];
        const auto [p, ec] = std::to_chars(buffer, buffer + sizeof buffer, n);
        text.assign(buffer, ec == std::errc() ? p : buffer);
      }
      if (item.sized)
        text.resize(item.count, '\0');
      out += text;
      return true;
    }
    double n = 0.0;
    if (const auto *d = std::get_if<double>(value)) {
      n = *d;
    } else {
      const std::string &s = std::get<std::string>(*value);
      if (s == "true")
        n = 1.0;
      else if (s == "false")
        n = 0.0;
      else if (!readNumber(s, n)) {
        if (error)
          *error =
              "'" + s + "' is not a number, for " + std::string(1, item.code);
        return false;
      }
    }
    switch (item.code) {
    case 'b':
      put(out, held<int8_t>(n), item.order);
      break;
    case 'B':
      put(out, held<uint8_t>(n), item.order);
      break;
    case '?':
      put(out, static_cast<uint8_t>(n != 0.0 ? 1 : 0), item.order);
      break;
    case 'h':
      put(out, held<int16_t>(n), item.order);
      break;
    case 'H':
      put(out, held<uint16_t>(n), item.order);
      break;
    case 'i':
      put(out, held<int32_t>(n), item.order);
      break;
    case 'I':
      put(out, held<uint32_t>(n), item.order);
      break;
    case 'q':
      put(out, held<int64_t>(n), item.order);
      break;
    case 'Q':
      put(out, held<uint64_t>(n), item.order);
      break;
    case 'f':
      put(out, static_cast<float>(n), item.order);
      break;
    case 'd':
      put(out, n, item.order);
      break;
    default:
      break;
    }
    return true;
  }

  bool writeRange(size_t begin, size_t end, const Source &source,
                  std::optional<size_t> row, std::string &out,
                  std::string *error) const {
    for (size_t i = begin; i < end; ++i) {
      const Item &item = items[i];
      if (item.code == '[') {
        for (size_t r = 0; r < source.rows; ++r)
          if (!writeRange(i + 1, item.end, source, r, out, error))
            return false;
        i = item.end;
        continue;
      }
      std::optional<PhBinaryValue> value;
      switch (item.kind) {
      case Item::Kind::None:
        break;
      case Item::Kind::Number:
        value = item.number;
        break;
      case Item::Kind::Text:
        value = item.name;
        break;
      case Item::Kind::Name:
        if (row && source.rowValue)
          value = source.rowValue(*row, item.name);
        if (!value && source.value)
          value = source.value(item.name);
        if (!value) {
          if (error)
            *error = "Nothing is called {" + item.name + "}" +
                     (row ? " in a row" : "");
          return false;
        }
        break;
      }
      if (!write(item, value ? &*value : nullptr, out, error))
        return false;
    }
    return true;
  }
};

PhBinaryFormat::PhBinaryFormat() : _impl(std::make_unique<Impl>()) {}
PhBinaryFormat::~PhBinaryFormat() = default;
PhBinaryFormat::PhBinaryFormat(PhBinaryFormat &&) noexcept = default;
PhBinaryFormat &PhBinaryFormat::operator=(PhBinaryFormat &&) noexcept = default;

bool PhBinaryFormat::parse(std::string_view text, std::string *error) {
  std::vector<Item> items;
  Order order = Order::Little;
  std::optional<size_t> open;
  const auto fail = [&](std::string why) {
    if (error)
      *error = std::move(why);
    return false;
  };
  size_t i = 0;
  while (i < text.size()) {
    const char c = text[i];
    if (std::isspace(static_cast<unsigned char>(c)) || c == ',') {
      ++i;
      continue;
    }
    if (c == '<' || c == '>' || c == '!' || c == '=') {
      order = c == '<' ? Order::Little
              : c == '='
                  ? (std::endian::native == std::endian::little ? Order::Little
                                                                : Order::Big)
                  : Order::Big;
      ++i;
      continue;
    }
    if (c == '[') {
      if (open)
        return fail("A [ inside a [ ... ]");
      open = items.size();
      Item item;
      item.code = '[';
      items.push_back(item);
      ++i;
      continue;
    }
    if (c == ']') {
      if (!open)
        return fail("A ] with no [ before it");
      items[*open].end = items.size();
      Item item;
      item.code = ']';
      items.push_back(item);
      open.reset();
      ++i;
      continue;
    }
    // A count, for x.
    size_t count = 1;
    if (std::isdigit(static_cast<unsigned char>(c))) {
      size_t j = i;
      while (j < text.size() &&
             std::isdigit(static_cast<unsigned char>(text[j])))
        ++j;
      std::from_chars(text.data() + i, text.data() + j, count);
      i = j;
      if (i >= text.size() || text[i] != 'x')
        return fail("A number before something that is not x");
    }
    const char code = text[i];
    Item item;
    item.code = code;
    item.order = order;
    ++i;
    if (code == 'x') {
      item.count = count;
      items.push_back(item);
      continue;
    }
    if (code == 's') {
      size_t j = i;
      while (j < text.size() &&
             std::isdigit(static_cast<unsigned char>(text[j])))
        ++j;
      if (j > i) {
        std::from_chars(text.data() + i, text.data() + j, item.count);
        item.sized = true;
        i = j;
      } else {
        item.count = 0;
      }
    } else if (widthOf(code) == 0) {
      return fail(std::string("'") + code + "' is not a type");
    }
    // Its value.
    if (i >= text.size())
      return fail(std::string(1, code) + " has no value after it");
    if (text[i] == '{') {
      const size_t close = text.find('}', i);
      if (close == std::string_view::npos)
        return fail("A { with no } after it");
      item.kind = Item::Kind::Name;
      item.name = std::string(text.substr(i + 1, close - i - 1));
      if (item.name.empty())
        return fail("{} names nothing");
      i = close + 1;
    } else if (text[i] == '"') {
      const size_t close = text.find('"', i + 1);
      if (close == std::string_view::npos)
        return fail("A \" with no \" after it");
      item.kind = Item::Kind::Text;
      item.name = std::string(text.substr(i + 1, close - i - 1));
      i = close + 1;
    } else {
      size_t j = i;
      while (j < text.size() &&
             !std::isspace(static_cast<unsigned char>(text[j])) &&
             text[j] != ',' && text[j] != '[' && text[j] != ']')
        ++j;
      double n = 0.0;
      if (!readNumber(text.substr(i, j - i), n))
        return fail(std::string(1, code) + " has no value after it: '" +
                    std::string(text.substr(i, j - i)) + "'");
      item.kind = Item::Kind::Number;
      item.number = n;
      i = j;
    }
    items.push_back(std::move(item));
  }
  if (open)
    return fail("A [ with no ] after it");
  _impl->items = std::move(items);
  return true;
}

bool PhBinaryFormat::pack(const Source &source, std::string &out,
                          std::string *error) const {
  out.clear();
  return _impl->writeRange(0, _impl->items.size(), source, std::nullopt, out,
                           error);
}

std::optional<size_t> PhBinaryFormat::size(size_t rows) const {
  size_t total = 0;
  bool inRow = false;
  for (const Item &item : _impl->items) {
    size_t width = 0;
    if (item.code == '[') {
      inRow = true;
      continue;
    }
    if (item.code == ']') {
      inRow = false;
      continue;
    }
    if (item.code == 'x')
      width = item.count;
    else if (item.code == 's') {
      if (!item.sized)
        return std::nullopt;
      width = item.count;
    } else
      width = widthOf(item.code);
    total += inRow ? width * rows : width;
  }
  return total;
}
