#include "PhPjLink.hpp"

#include <network/PhWebhookSignature.hpp>

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <format>

namespace {

char upper(char c) {
  return c >= 'a' && c <= 'z' ? static_cast<char>(c - 'a' + 'A') : c;
}

bool sameText(std::string_view a, std::string_view b) {
  return std::ranges::equal(
      a, b, [](char x, char y) { return upper(x) == upper(y); });
}

int digitOf(char c) {
  c = upper(c);
  return c >= '0' && c <= '9'   ? c - '0'
         : c >= 'A' && c <= 'F' ? c - 'A' + 10
                                : -1;
}

bool isHex(std::string_view text, size_t size) {
  return text.size() == size &&
         std::ranges::all_of(text, [](char c) { return digitOf(c) >= 0; });
}

} // namespace

std::string PhPjLink::command(int cls, std::string_view name,
                              std::string_view value) {
  return std::format("%{}{} {}", cls, name, value);
}

int PhPjLink::Answer::error() const {
  return value.size() == 4 && sameText(value.substr(0, 3), "ERR") &&
                 value[3] >= '1' && value[3] <= '4'
             ? value[3] - '0'
             : 0;
}

std::optional<PhPjLink::Answer> PhPjLink::answer(std::string_view line) {
  if (line.size() < 7 || line[0] != '%' || line[6] != '=')
    return std::nullopt;
  Answer answer;
  for (const char c : line.substr(2, 4))
    answer.name.push_back(upper(c));
  answer.value = line.substr(7);
  return answer;
}

std::optional<PhPjLink::Greeting> PhPjLink::greeting(std::string_view line) {
  constexpr std::string_view kHead = "PJLINK ";
  if (line.size() <= kHead.size() ||
      !sameText(line.substr(0, kHead.size()), kHead))
    return std::nullopt;
  const std::string_view rest = line.substr(kHead.size());
  if (sameText(rest, "ERRA"))
    return Greeting{Greeting::Kind::Refused, {}};
  if (rest == "0")
    return Greeting{Greeting::Kind::Open, {}};
  if (rest.starts_with("1 ") && isHex(rest.substr(2), 8))
    return Greeting{Greeting::Kind::Password, std::string(rest.substr(2))};
  if (rest.starts_with("2 ") && isHex(rest.substr(2), 32))
    return Greeting{Greeting::Kind::Sha256, std::string(rest.substr(2))};
  return std::nullopt;
}

std::string PhPjLink::digestMd5(std::string_view random,
                                std::string_view password) {
  return md5(std::string(random) + std::string(password));
}

std::string PhPjLink::digestSha256(std::string_view random,
                                   std::string_view own,
                                   std::string_view password) {
  // Both numbers as one, written out, and the password after it.
  std::string mixed;
  for (size_t i = 0; i < std::min(random.size(), own.size()); ++i)
    mixed += std::format("{:x}", digitOf(random[i]) ^ digitOf(own[i]));
  return std::string(own) +
         phHexEncode(phSha256(mixed + std::string(password)));
}

// RFC 1321. Only for this: it keeps nothing secret from anyone who tries.
std::string PhPjLink::md5(std::string_view data) {
  static constexpr std::array<int, 16> kTurns = {7, 12, 17, 22, 5, 9,  14, 20,
                                                 4, 11, 16, 23, 6, 10, 15, 21};
  static const auto kSines = [] {
    std::array<uint32_t, 64> table{};
    for (size_t i = 0; i < table.size(); ++i)
      table[i] = static_cast<uint32_t>(std::floor(
          std::abs(std::sin(static_cast<double>(i + 1))) * 4294967296.0));
    return table;
  }();

  std::string text(data);
  text.push_back('\x80');
  while (text.size() % 64 != 56)
    text.push_back('\0');
  for (int i = 0; i < 8; ++i)
    text.push_back(
        static_cast<char>(static_cast<uint64_t>(data.size()) * 8 >> 8 * i));

  std::array<uint32_t, 4> sum = {0x67452301, 0xefcdab89, 0x98badcfe,
                                 0x10325476};
  for (size_t block = 0; block < text.size(); block += 64) {
    auto [a, b, c, d] = sum;
    for (size_t i = 0; i < 64; ++i) {
      uint32_t mix = 0;
      size_t word = 0;
      switch (i / 16) {
      case 0:
        mix = (b & c) | (~b & d);
        word = i;
        break;
      case 1:
        mix = (d & b) | (~d & c);
        word = (5 * i + 1) % 16;
        break;
      case 2:
        mix = b ^ c ^ d;
        word = (3 * i + 5) % 16;
        break;
      default:
        mix = c ^ (b | ~d);
        word = 7 * i % 16;
        break;
      }
      uint32_t value = 0;
      for (size_t k = 0; k < 4; ++k)
        value |= static_cast<uint32_t>(
                     static_cast<uint8_t>(text[block + word * 4 + k]))
                 << 8 * k;
      const uint32_t next = b + std::rotl(a + mix + kSines[i] + value,
                                          kTurns[i / 16 * 4 + i % 4]);
      a = d;
      d = c;
      c = b;
      b = next;
    }
    sum[0] += a;
    sum[1] += b;
    sum[2] += c;
    sum[3] += d;
  }
  std::string hex;
  for (const uint32_t part : sum)
    for (int i = 0; i < 4; ++i)
      hex += std::format("{:02x}", part >> 8 * i & 0xFF);
  return hex;
}

std::string PhPjLink::inputName(std::string_view code) {
  static constexpr std::array<const char *, 6> kKinds = {
      "RGB", "Video", "Digital", "Storage", "Network", "Internal"};
  if (code.size() != 2 || code[0] < '1' || code[0] > '6')
    return {};
  const char number = upper(code[1]);
  if (!(number >= '1' && number <= '9') && !(number >= 'A' && number <= 'Z'))
    return {};
  return std::format("{} {}", kKinds[static_cast<size_t>(code[0] - '1')],
                     number);
}

std::string PhPjLinkState::labelOf(const std::string &code) const {
  const auto calledSo = [](const Input &input) {
    return input.name.empty() ? PhPjLink::inputName(input.code) : input.name;
  };
  const auto it = std::ranges::find(inputs, code, &Input::code);
  if (it == inputs.end())
    return PhPjLink::inputName(code);
  const std::string label = calledSo(*it);
  const auto alike = std::ranges::count_if(inputs, [&](const Input &input) {
    return sameText(calledSo(input), label);
  });
  return alike > 1 ? std::format("{} ({})", label, code) : label;
}

std::string PhPjLinkState::codeOf(const std::string &text) const {
  for (const Input &input : inputs)
    if (sameText(labelOf(input.code), text) || sameText(input.name, text))
      return input.code;
  std::string code;
  for (const char c : text)
    code.push_back(upper(c));
  if (!PhPjLink::inputName(code).empty())
    return code;
  for (char kind = '1'; kind <= '6'; ++kind)
    for (const char number :
         std::string_view("123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ"))
      if (const std::string each = {kind, number};
          sameText(PhPjLink::inputName(each), text))
        return each;
  return {};
}

std::string PhPjLinkState::complaint(bool *isError) const {
  static constexpr std::array<const char *, 6> kParts = {
      "fan", "lamp", "temperature", "cover", "filter", "something else"};
  std::string text;
  if (isError)
    *isError = false;
  for (size_t i = 0; i < std::min(complaints.size(), kParts.size()); ++i) {
    if (complaints[i] != '1' && complaints[i] != '2')
      continue;
    const bool failed = complaints[i] == '2';
    text += std::format("{}{} {}", text.empty() ? "" : ", ", kParts[i],
                        failed ? "error" : "warning");
    if (isError)
      *isError = *isError || failed;
  }
  if (!text.empty())
    text[0] = upper(text[0]);
  return text;
}
