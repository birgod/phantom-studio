#pragma once

#include "reflection/PhApi.hpp"

#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>

// What a pack is encrypted with (PhFilePack), 256 bits. Whoever has it can
// read the pack.
struct PH_API PhPackKey {
  std::array<uint8_t, 32> bytes{};

  bool operator==(const PhPackKey &) const = default;

  // One nobody can guess; nothing when the system gives no random numbers.
  static std::optional<PhPackKey> make();

  // As a line of text, for a file or a person: 64 hexadecimal digits.
  std::string toText() const;
  // Spaces and line breaks around and between them do not matter.
  static std::optional<PhPackKey> fromText(std::string_view text);
};

// AES-256-GCM: what is changed by anybody without the key does not open. Each
// place in a pack seals once, as the place is what makes the seal its own; the
// salt makes packs of one key different, so that they never share one.
class PhPackCipher {
public:
  static constexpr size_t kSaltSize = 16;
  // How much longer sealed bytes are.
  static constexpr size_t kOverhead = 16;

  // Null when the crypto library cannot be used.
  static std::unique_ptr<PhPackCipher> make(const PhPackKey &key,
                                            std::string_view salt);
  // One nobody had before; empty when there are no random numbers.
  static std::string makeSalt();

  ~PhPackCipher();
  PhPackCipher(const PhPackCipher &) = delete;
  PhPackCipher &operator=(const PhPackCipher &) = delete;

  // `to` takes size + kOverhead bytes. `known` is not hidden, and has to be
  // the same when it is opened. Any thread.
  bool seal(uint64_t place, std::string_view known, const uint8_t *from,
            size_t size, uint8_t *to) const;
  // `size` is what is opened: `from` has kOverhead more.
  bool open(uint64_t place, std::string_view known, const uint8_t *from,
            size_t size, uint8_t *to) const;

private:
  explicit PhPackCipher(uint32_t key) : _key(key) {}
  uint32_t _key; // the library's name for it
};
