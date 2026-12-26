#include "codec/image/impl/PhCryptomatte.hpp"

#include <algorithm>
#include <bit>
#include <cstddef>
#include <format>

#include <nlohmann/json.hpp>

namespace {
constexpr const char *kType = "CryptoObject";

uint32_t mixed(uint32_t part) {
  return std::rotl(part * 0xcc9e2d51u, 15) * 0x1b873593u;
}
} // namespace

uint32_t phMurmurHash(std::string_view bytes) {
  // Up to four of them, the first the lowest.
  const auto partAt = [&](size_t at) {
    uint32_t part = 0;
    for (size_t i = 0; i < std::min<size_t>(4, bytes.size() - at); ++i)
      part |= uint32_t{static_cast<uint8_t>(bytes[at + i])} << (8 * i);
    return part;
  };
  const size_t whole = bytes.size() / 4 * 4;
  uint32_t hash = 0;
  for (size_t at = 0; at < whole; at += 4)
    hash = std::rotl(hash ^ mixed(partAt(at)), 13) * 5 + 0xe6546b64u;
  if (whole < bytes.size())
    hash ^= mixed(partAt(whole));
  hash ^= static_cast<uint32_t>(bytes.size());
  hash = (hash ^ hash >> 16) * 0x85ebca6bu;
  hash = (hash ^ hash >> 13) * 0xc2b2ae35u;
  return hash ^ hash >> 16;
}

float phCryptomatteId(std::string_view name) {
  uint32_t hash = phMurmurHash(name);
  // Neither infinite, nor none, nor too small to be told from zero.
  const uint32_t exponent = hash >> 23 & 0xff;
  if (exponent == 0 || exponent == 0xff)
    hash ^= 1u << 23;
  return std::bit_cast<float>(hash);
}

std::string phCryptomatteChannel(int rank, bool isShare) {
  constexpr const char *kChannels[] = {"r", "g", "b", "a"};
  return std::format("{}{:02}.{}", kType, rank / 2,
                     kChannels[rank % 2 * 2 + (isShare ? 1 : 0)]);
}

std::vector<std::pair<std::string, std::string>>
phCryptomatteTexts(const std::vector<std::string> &names) {
  nlohmann::json manifest = nlohmann::json::object();
  for (const std::string &name : names)
    manifest[name] =
        std::format("{:08x}", std::bit_cast<uint32_t>(phCryptomatteId(name)));
  // The same in every file, up to seven characters.
  const std::string key =
      "cryptomatte/" + std::format("{:08x}", phMurmurHash(kType)).substr(0, 7);
  return {{key + "/name", kType},
          {key + "/hash", "MurmurHash3_32"},
          {key + "/conversion", "uint32_to_float32"},
          {key + "/manifest",
           manifest.dump(-1, ' ', false,
                         nlohmann::json::error_handler_t::replace)}};
}
