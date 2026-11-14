#include "PhAxisAuth.hpp"
#include <PhString.hpp>
#include <array>
#include <cstdio>

namespace {

constexpr std::array<uint32_t, 64> kSines = {
    0xd76aa478, 0xe8c7b756, 0x242070db, 0xc1bdceee, 0xf57c0faf, 0x4787c62a,
    0xa8304613, 0xfd469501, 0x698098d8, 0x8b44f7af, 0xffff5bb1, 0x895cd7be,
    0x6b901122, 0xfd987193, 0xa679438e, 0x49b40821, 0xf61e2562, 0xc040b340,
    0x265e5a51, 0xe9b6c7aa, 0xd62f105d, 0x02441453, 0xd8a1e681, 0xe7d3fbc8,
    0x21e1cde6, 0xc33707d6, 0xf4d50d87, 0x455a14ed, 0xa9e3e905, 0xfcefa3f8,
    0x676f02d9, 0x8d2a4c8a, 0xfffa3942, 0x8771f681, 0x6d9d6122, 0xfde5380c,
    0xa4beea44, 0x4bdecfa9, 0xf6bb4b60, 0xbebfbc70, 0x289b7ec6, 0xeaa127fa,
    0xd4ef3085, 0x04881d05, 0xd9d4d039, 0xe6db99e5, 0x1fa27cf8, 0xc4ac5665,
    0xf4292244, 0x432aff97, 0xab9423a7, 0xfc93a039, 0x655b59c3, 0x8f0ccc92,
    0xffeff47d, 0x85845dd1, 0x6fa87e4f, 0xfe2ce6e0, 0xa3014314, 0x4e0811a1,
    0xf7537e82, 0xbd3af235, 0x2ad7d2bb, 0xeb86d391};

constexpr std::array<uint32_t, 16> kShifts = {7, 12, 17, 22, 5, 9,  14, 20,
                                              4, 11, 16, 23, 6, 10, 15, 21};

uint32_t rotateLeft(uint32_t x, uint32_t c) {
  return (x << c) | (x >> (32 - c));
}

std::string lower(std::string_view s) { return PhString::toLower(s); }

} // namespace

std::string phAxisMd5Hex(std::string_view data) {
  uint32_t a0 = 0x67452301, b0 = 0xefcdab89, c0 = 0x98badcfe,
           d0 = 0x10325476;
  std::string message(data);
  const uint64_t bits = static_cast<uint64_t>(data.size()) * 8;
  message.push_back(static_cast<char>(0x80));
  while (message.size() % 64 != 56)
    message.push_back('\0');
  for (int i = 0; i < 8; ++i)
    message.push_back(static_cast<char>((bits >> (8 * i)) & 0xff));

  for (size_t block = 0; block < message.size(); block += 64) {
    uint32_t m[16];
    for (int i = 0; i < 16; ++i) {
      const auto byte = [&](int k) {
        return static_cast<uint32_t>(
            static_cast<uint8_t>(message[block + 4 * i + k]));
      };
      m[i] = byte(0) | byte(1) << 8 | byte(2) << 16 | byte(3) << 24;
    }
    uint32_t a = a0, b = b0, c = c0, d = d0;
    for (int i = 0; i < 64; ++i) {
      uint32_t f = 0;
      int g = 0;
      if (i < 16) {
        f = (b & c) | (~b & d);
        g = i;
      } else if (i < 32) {
        f = (d & b) | (~d & c);
        g = (5 * i + 1) % 16;
      } else if (i < 48) {
        f = b ^ c ^ d;
        g = (3 * i + 5) % 16;
      } else {
        f = c ^ (b | ~d);
        g = (7 * i) % 16;
      }
      f += a + kSines[i] + m[g];
      a = d;
      d = c;
      c = b;
      b += rotateLeft(f, kShifts[(i / 16) * 4 + i % 4]);
    }
    a0 += a;
    b0 += b;
    c0 += c;
    d0 += d;
  }

  std::string hex;
  for (const uint32_t word : {a0, b0, c0, d0})
    for (int i = 0; i < 4; ++i) {
      char two[3];
      std::snprintf(two, sizeof two, "%02x", (word >> (8 * i)) & 0xff);
      hex += two;
    }
  return hex;
}

std::string phAxisBase64(std::string_view data) {
  static constexpr char kAlphabet[] =
      "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
  std::string out;
  size_t i = 0;
  for (; i + 3 <= data.size(); i += 3) {
    const uint32_t v = static_cast<uint8_t>(data[i]) << 16 |
                       static_cast<uint8_t>(data[i + 1]) << 8 |
                       static_cast<uint8_t>(data[i + 2]);
    out += kAlphabet[(v >> 18) & 63];
    out += kAlphabet[(v >> 12) & 63];
    out += kAlphabet[(v >> 6) & 63];
    out += kAlphabet[v & 63];
  }
  if (const size_t rest = data.size() - i; rest > 0) {
    uint32_t v = static_cast<uint8_t>(data[i]) << 16;
    if (rest == 2)
      v |= static_cast<uint8_t>(data[i + 1]) << 8;
    out += kAlphabet[(v >> 18) & 63];
    out += kAlphabet[(v >> 12) & 63];
    out += rest == 2 ? kAlphabet[(v >> 6) & 63] : '=';
    out += '=';
  }
  return out;
}

bool PhAxisChallenge::digest() const { return lower(scheme) == "digest"; }
bool PhAxisChallenge::basic() const { return lower(scheme) == "basic"; }

std::optional<PhAxisChallenge> phAxisParseChallenge(std::string_view header) {
  size_t pos = 0;
  const auto skip = [&](std::string_view chars) {
    while (pos < header.size() && chars.find(header[pos]) != std::string::npos)
      ++pos;
  };
  skip(" \t");
  const size_t schemeStart = pos;
  while (pos < header.size() && header[pos] != ' ' && header[pos] != '\t')
    ++pos;
  PhAxisChallenge challenge;
  challenge.scheme = std::string(header.substr(schemeStart, pos - schemeStart));
  if (!challenge.digest() && !challenge.basic())
    return std::nullopt;

  while (pos < header.size()) {
    skip(" \t,");
    const size_t keyStart = pos;
    while (pos < header.size() && header[pos] != '=' && header[pos] != ',' &&
           header[pos] != ' ')
      ++pos;
    const std::string key = lower(header.substr(keyStart, pos - keyStart));
    skip(" \t");
    if (pos >= header.size() || header[pos] != '=')
      break; // another scheme's name: this challenge has ended
    ++pos;
    skip(" \t");
    std::string value;
    if (pos < header.size() && header[pos] == '"') {
      ++pos;
      while (pos < header.size() && header[pos] != '"') {
        if (header[pos] == '\\' && pos + 1 < header.size())
          ++pos;
        value += header[pos++];
      }
      ++pos; // the closing quote
    } else {
      const size_t valueStart = pos;
      while (pos < header.size() && header[pos] != ',')
        ++pos;
      value = std::string(
          PhString::trim(header.substr(valueStart, pos - valueStart)));
    }
    if (!key.empty())
      challenge.params[key] = value;
  }
  return challenge;
}

std::string phAxisUnanswerable(const PhAxisChallenge &challenge) {
  if (!challenge.digest())
    return {};
  const auto get = [&](const char *key) {
    const auto it = challenge.params.find(key);
    return it == challenge.params.end() ? std::string() : lower(it->second);
  };
  const std::string algorithm = get("algorithm");
  if (!algorithm.empty() && algorithm != "md5" && algorithm != "md5-sess")
    return "the camera asks for Digest with " + algorithm +
           ", and only MD5 is answered";
  const std::string qop = get("qop");
  if (!qop.empty()) {
    bool auth = false;
    for (const auto option : PhString::split(qop, ','))
      auth = auth || PhString::trim(option) == "auth";
    if (!auth)
      return "the camera asks for Digest with qop " + qop +
             ", and only auth is answered";
  }
  return {};
}

std::string phAxisAuthorization(const PhAxisChallenge &challenge,
                                const std::string &user,
                                const std::string &password,
                                const std::string &method,
                                const std::string &uri, uint32_t nc,
                                const std::string &cnonce) {
  if (challenge.basic())
    return "Basic " + phAxisBase64(user + ":" + password);

  const auto get = [&](const char *key) {
    const auto it = challenge.params.find(key);
    return it == challenge.params.end() ? std::string() : it->second;
  };
  const std::string realm = get("realm");
  const std::string nonce = get("nonce");
  const std::string algorithm = get("algorithm");
  const std::string opaque = get("opaque");
  // Kept: split's views are into it.
  const std::string qop = lower(get("qop"));
  bool auth = false;
  for (const auto option : PhString::split(qop, ','))
    auth = auth || PhString::trim(option) == "auth";

  std::string ha1 = phAxisMd5Hex(user + ":" + realm + ":" + password);
  if (lower(algorithm) == "md5-sess")
    ha1 = phAxisMd5Hex(ha1 + ":" + nonce + ":" + cnonce);
  const std::string ha2 = phAxisMd5Hex(method + ":" + uri);
  char count[9];
  std::snprintf(count, sizeof count, "%08x", nc);
  const std::string response =
      auth ? phAxisMd5Hex(ha1 + ":" + nonce + ":" + count + ":" + cnonce +
                          ":auth:" + ha2)
           : phAxisMd5Hex(ha1 + ":" + nonce + ":" + ha2);

  std::string header = "Digest username=\"" + user + "\", realm=\"" + realm +
                       "\", nonce=\"" + nonce + "\", uri=\"" + uri +
                       "\", response=\"" + response + "\"";
  if (!algorithm.empty())
    header += ", algorithm=" + algorithm;
  if (auth)
    header += std::string(", qop=auth, nc=") + count + ", cnonce=\"" + cnonce +
              "\"";
  if (!opaque.empty())
    header += ", opaque=\"" + opaque + "\"";
  return header;
}
