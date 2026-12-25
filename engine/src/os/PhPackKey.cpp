#include "os/PhPackKey.hpp"

#include "network/PhTls.hpp"

#include <algorithm>

#include <psa/crypto.h>

static_assert(sizeof(psa_key_id_t) == sizeof(uint32_t));

namespace {

constexpr size_t kNonceSize = 12;

std::array<uint8_t, kNonceSize> nonceOf(uint64_t place) {
  std::array<uint8_t, kNonceSize> nonce{};
  for (size_t i = 0; i < sizeof(place); ++i)
    nonce[i] = static_cast<uint8_t>(place >> (8 * i));
  return nonce;
}

psa_key_id_t import(const uint8_t *bytes, size_t size, psa_key_type_t type,
                    psa_algorithm_t algorithm, psa_key_usage_t usage) {
  psa_key_attributes_t attributes = PSA_KEY_ATTRIBUTES_INIT;
  psa_set_key_type(&attributes, type);
  psa_set_key_bits(&attributes, size * 8);
  psa_set_key_algorithm(&attributes, algorithm);
  psa_set_key_usage_flags(&attributes, usage);
  psa_key_id_t id = PSA_KEY_ID_NULL;
  return psa_import_key(&attributes, bytes, size, &id) == PSA_SUCCESS
             ? id
             : PSA_KEY_ID_NULL;
}

int digitOf(char c) {
  if (c >= '0' && c <= '9')
    return c - '0';
  if (c >= 'a' && c <= 'f')
    return c - 'a' + 10;
  if (c >= 'A' && c <= 'F')
    return c - 'A' + 10;
  return -1;
}

} // namespace

std::optional<PhPackKey> PhPackKey::make() {
  PhPackKey key;
  if (!phTlsInitialize() ||
      psa_generate_random(key.bytes.data(), key.bytes.size()) != PSA_SUCCESS)
    return std::nullopt;
  return key;
}

std::string PhPackKey::toText() const {
  constexpr std::string_view kDigits = "0123456789abcdef";
  std::string text;
  for (const uint8_t byte : bytes) {
    text += kDigits[byte >> 4];
    text += kDigits[byte & 15];
  }
  return text;
}

std::optional<PhPackKey> PhPackKey::fromText(std::string_view text) {
  PhPackKey key;
  size_t digits = 0;
  for (const char c : text) {
    if (c == ' ' || c == '\t' || c == '\r' || c == '\n')
      continue;
    const int digit = digitOf(c);
    if (digit < 0 || digits == key.bytes.size() * 2)
      return std::nullopt;
    uint8_t &byte = key.bytes[digits++ / 2];
    byte = static_cast<uint8_t>(byte << 4 | digit);
  }
  return digits == key.bytes.size() * 2 ? std::optional(key) : std::nullopt;
}

std::string PhPackCipher::makeSalt() {
  std::string salt(kSaltSize, '\0');
  if (!phTlsInitialize() ||
      psa_generate_random(reinterpret_cast<uint8_t *>(salt.data()),
                          salt.size()) != PSA_SUCCESS)
    return {};
  return salt;
}

std::unique_ptr<PhPackCipher> PhPackCipher::make(const PhPackKey &key,
                                                 std::string_view salt) {
  if (!phTlsInitialize() || salt.size() != kSaltSize)
    return nullptr;
  // The pack's own key is made of the two.
  constexpr psa_algorithm_t kMac = PSA_ALG_HMAC(PSA_ALG_SHA_256);
  const psa_key_id_t master =
      import(key.bytes.data(), key.bytes.size(), PSA_KEY_TYPE_HMAC, kMac,
             PSA_KEY_USAGE_SIGN_MESSAGE);
  const std::string purpose = "phantom pack" + std::string(salt);
  std::array<uint8_t, 32> own{};
  size_t length = 0;
  const bool made =
      psa_mac_compute(
          master, kMac, reinterpret_cast<const uint8_t *>(purpose.data()),
          purpose.size(), own.data(), own.size(), &length) == PSA_SUCCESS &&
      length == own.size();
  psa_destroy_key(master);
  const psa_key_id_t id =
      made ? import(own.data(), own.size(), PSA_KEY_TYPE_AES, PSA_ALG_GCM,
                    PSA_KEY_USAGE_ENCRYPT | PSA_KEY_USAGE_DECRYPT)
           : PSA_KEY_ID_NULL;
  if (id == PSA_KEY_ID_NULL)
    return nullptr;
  return std::unique_ptr<PhPackCipher>(new PhPackCipher(id));
}

PhPackCipher::~PhPackCipher() { psa_destroy_key(_key); }

bool PhPackCipher::seal(uint64_t place, std::string_view known,
                        const uint8_t *from, size_t size, uint8_t *to) const {
  const auto nonce = nonceOf(place);
  size_t made = 0;
  return psa_aead_encrypt(_key, PSA_ALG_GCM, nonce.data(), nonce.size(),
                          reinterpret_cast<const uint8_t *>(known.data()),
                          known.size(), from, size, to, size + kOverhead,
                          &made) == PSA_SUCCESS &&
         made == size + kOverhead;
}

bool PhPackCipher::open(uint64_t place, std::string_view known,
                        const uint8_t *from, size_t size, uint8_t *to) const {
  const auto nonce = nonceOf(place);
  size_t made = 0;
  return psa_aead_decrypt(_key, PSA_ALG_GCM, nonce.data(), nonce.size(),
                          reinterpret_cast<const uint8_t *>(known.data()),
                          known.size(), from, size + kOverhead, to, size,
                          &made) == PSA_SUCCESS &&
         made == size;
}
