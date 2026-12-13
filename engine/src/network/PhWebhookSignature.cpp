#include "network/PhWebhookSignature.hpp"

#include "core/PhBase64.hpp"
#include "network/PhTls.hpp"
#include "reflection/PhReflection.hpp"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cstdlib>
#include <format>
#include <optional>

#include <psa/crypto.h>

namespace {

psa_algorithm_t hashOf(PhHmacAlgorithm algorithm) {
  switch (algorithm) {
  case PhHmacAlgorithm::Sha1:
    return PSA_ALG_SHA_1;
  case PhHmacAlgorithm::Sha512:
    return PSA_ALG_SHA_512;
  case PhHmacAlgorithm::Sha256:
    break;
  }
  return PSA_ALG_SHA_256;
}

std::optional<std::string> hexDecode(std::string_view text) {
  if (text.size() % 2 != 0)
    return std::nullopt;
  std::string bytes;
  bytes.reserve(text.size() / 2);
  for (size_t i = 0; i < text.size(); i += 2) {
    unsigned value = 0;
    const auto [end, error] =
        std::from_chars(text.data() + i, text.data() + i + 2, value, 16);
    if (error != std::errc() || end != text.data() + i + 2)
      return std::nullopt;
    bytes += static_cast<char>(value);
  }
  return bytes;
}

std::string encode(PhDigestEncoding encoding, std::string_view bytes) {
  return encoding == PhDigestEncoding::Hex ? phHexEncode(bytes)
                                           : phBase64Encode(bytes);
}

std::optional<std::string> decode(PhDigestEncoding encoding,
                                  std::string_view text) {
  return encoding == PhDigestEncoding::Hex ? hexDecode(text)
                                           : phBase64Decode(text);
}

std::string_view trimmed(std::string_view text) {
  while (!text.empty() && std::isspace(static_cast<unsigned char>(text[0])))
    text.remove_prefix(1);
  while (!text.empty() && std::isspace(static_cast<unsigned char>(text.back())))
    text.remove_suffix(1);
  return text;
}

bool startsWithNoCase(std::string_view text, std::string_view prefix) {
  return text.size() >= prefix.size() &&
         std::ranges::equal(text.substr(0, prefix.size()), prefix,
                            [](unsigned char a, unsigned char b) {
                              return std::tolower(a) == std::tolower(b);
                            });
}

bool sameNoCase(std::string_view a, std::string_view b) {
  return a.size() == b.size() && startsWithNoCase(a, b);
}

std::optional<int64_t> number(std::string_view text) {
  int64_t value = 0;
  const auto [end, error] =
      std::from_chars(text.data(), text.data() + text.size(), value);
  if (error != std::errc() || end != text.data() + text.size())
    return std::nullopt;
  return value;
}

// An HMAC signature: where it is, how it is written, what it signs.
struct Signed {
  std::string header;
  PhHmacAlgorithm algorithm = PhHmacAlgorithm::Sha256;
  PhDigestEncoding encoding = PhDigestEncoding::Hex;
  std::string prefix;
};

// The schemes that sign the body alone, as one HMAC in one header.
std::optional<Signed> bodySignature(const PhWebhookAuth &auth) {
  switch (auth.scheme) {
  case PhWebhookScheme::Hmac:
    return Signed{auth.signatureHeader, auth.algorithm, auth.encoding,
                  auth.prefix};
  case PhWebhookScheme::GitHub:
    return Signed{"X-Hub-Signature-256", PhHmacAlgorithm::Sha256,
                  PhDigestEncoding::Hex, "sha256="};
  case PhWebhookScheme::Line:
    return Signed{"X-Line-Signature", PhHmacAlgorithm::Sha256,
                  PhDigestEncoding::Base64, ""};
  case PhWebhookScheme::Shopify:
    return Signed{"X-Shopify-Hmac-Sha256", PhHmacAlgorithm::Sha256,
                  PhDigestEncoding::Base64, ""};
  default:
    return std::nullopt;
  }
}

// Standard Webhooks' secret is Base64 after "whsec_".
std::optional<std::string> standardKey(std::string_view secret) {
  if (secret.starts_with("whsec_"))
    secret.remove_prefix(6);
  return phBase64Decode(secret);
}

bool matches(const std::string &expected, std::string_view written,
             PhDigestEncoding encoding) {
  const auto given = decode(encoding, trimmed(written));
  return given && !expected.empty() && phConstantTimeEqual(*given, expected);
}

std::string tooFar(int64_t signedAt, int64_t now, int64_t tolerance) {
  if (std::llabs(now - signedAt) <= tolerance)
    return {};
  return std::format("signed {} s from now, more than the {} s allowed",
                     signedAt - now, tolerance);
}

std::string refusal(const PhWebhookAuth &auth,
                    const PhHttpServer::Request &request, int64_t now) {
  if (auth.scheme == PhWebhookScheme::None)
    return {};
  if (auth.secret.empty())
    return "no secret is set on this machine";

  if (auth.scheme == PhWebhookScheme::Token) {
    std::string given = request.header(auth.tokenHeader);
    if (given.empty())
      return std::format("no token ({})", auth.tokenHeader);
    if (sameNoCase(auth.tokenHeader, "Authorization")) {
      if (!startsWithNoCase(given, "Bearer "))
        return "the token is not a Bearer one";
      given = std::string(trimmed(std::string_view(given).substr(7)));
    }
    return phConstantTimeEqual(given, auth.secret) ? ""
                                                   : "the token does not match";
  }

  if (const auto spec = bodySignature(auth)) {
    const std::string header = request.header(spec->header);
    std::string_view given = trimmed(header);
    if (given.empty())
      return std::format("no signature ({})", spec->header);
    if (!given.starts_with(spec->prefix))
      return std::format("the signature does not start with '{}'",
                         spec->prefix);
    given.remove_prefix(spec->prefix.size());
    const std::string expected =
        phHmac(spec->algorithm, auth.secret, request.body);
    return matches(expected, given, spec->encoding)
               ? ""
               : "the signature does not match";
  }

  if (auth.scheme == PhWebhookScheme::Slack) {
    const std::string stamp = request.header("X-Slack-Request-Timestamp");
    const std::string given = request.header("X-Slack-Signature");
    const auto signedAt = number(stamp);
    if (!signedAt || given.empty())
      return "no signature (X-Slack-Signature, X-Slack-Request-Timestamp)";
    if (auto far = tooFar(*signedAt, now, auth.toleranceSeconds); !far.empty())
      return far;
    if (!std::string_view(given).starts_with("v0="))
      return "the signature does not start with 'v0='";
    const std::string expected =
        phHmac(PhHmacAlgorithm::Sha256, auth.secret,
               std::format("v0:{}:{}", stamp, request.body));
    return matches(expected, std::string_view(given).substr(3),
                   PhDigestEncoding::Hex)
               ? ""
               : "the signature does not match";
  }

  if (auth.scheme == PhWebhookScheme::Stripe) {
    // t=1700000000,v1=<hex>,v1=<hex>,v0=<hex>: any v1 may be the one, while
    // a secret is rolled.
    const std::string header = request.header("Stripe-Signature");
    std::string stamp;
    std::vector<std::string_view> candidates;
    std::string_view rest = header;
    while (!rest.empty()) {
      const size_t comma = rest.find(',');
      const std::string_view item = trimmed(rest.substr(0, comma));
      if (item.starts_with("t="))
        stamp = item.substr(2);
      else if (item.starts_with("v1="))
        candidates.push_back(item.substr(3));
      if (comma == std::string_view::npos)
        break;
      rest.remove_prefix(comma + 1);
    }
    const auto signedAt = number(stamp);
    if (!signedAt || candidates.empty())
      return "no signature (Stripe-Signature)";
    if (auto far = tooFar(*signedAt, now, auth.toleranceSeconds); !far.empty())
      return far;
    const std::string expected =
        phHmac(PhHmacAlgorithm::Sha256, auth.secret,
               std::format("{}.{}", stamp, request.body));
    for (const auto candidate : candidates)
      if (matches(expected, candidate, PhDigestEncoding::Hex))
        return {};
    return "the signature does not match";
  }

  if (auth.scheme == PhWebhookScheme::StandardWebhooks) {
    const std::string id = request.header("webhook-id");
    const std::string stamp = request.header("webhook-timestamp");
    const std::string header = request.header("webhook-signature");
    const auto signedAt = number(stamp);
    if (id.empty() || !signedAt || header.empty())
      return "no signature (webhook-id, webhook-timestamp, "
             "webhook-signature)";
    if (auto far = tooFar(*signedAt, now, auth.toleranceSeconds); !far.empty())
      return far;
    const auto key = standardKey(auth.secret);
    if (!key)
      return "the secret is not a Standard Webhooks one (whsec_ and Base64)";
    const std::string expected =
        phHmac(PhHmacAlgorithm::Sha256, *key,
               std::format("{}.{}.{}", id, stamp, request.body));
    // "v1,<base64> v1,<base64>": several while a secret is rolled.
    std::string_view rest = header;
    while (!rest.empty()) {
      const size_t space = rest.find(' ');
      const std::string_view item = rest.substr(0, space);
      if (item.starts_with("v1,") &&
          matches(expected, item.substr(3), PhDigestEncoding::Base64))
        return {};
      if (space == std::string_view::npos)
        break;
      rest.remove_prefix(space + 1);
    }
    return "the signature does not match";
  }
  return "the scheme is not known";
}

} // namespace

std::string phHexEncode(std::string_view bytes) {
  static constexpr char kDigits[] = "0123456789abcdef";
  std::string text;
  text.reserve(bytes.size() * 2);
  for (const unsigned char byte : bytes) {
    text += kDigits[byte >> 4];
    text += kDigits[byte & 0x0F];
  }
  return text;
}

bool phConstantTimeEqual(std::string_view a, std::string_view b) {
  // The length is no secret: every digest of an algorithm has the same one.
  if (a.size() != b.size())
    return false;
  unsigned char difference = 0;
  for (size_t i = 0; i < a.size(); ++i)
    difference |= static_cast<unsigned char>(a[i] ^ b[i]);
  return difference == 0;
}

std::string phHmac(PhHmacAlgorithm algorithm, std::string_view key,
                   std::string_view data) {
  if (key.empty() || !phTlsInitialize())
    return {};
  const psa_algorithm_t mac = PSA_ALG_HMAC(hashOf(algorithm));
  psa_key_attributes_t attributes = PSA_KEY_ATTRIBUTES_INIT;
  psa_set_key_type(&attributes, PSA_KEY_TYPE_HMAC);
  psa_set_key_usage_flags(&attributes, PSA_KEY_USAGE_SIGN_MESSAGE);
  psa_set_key_algorithm(&attributes, mac);
  psa_key_id_t id = PSA_KEY_ID_NULL;
  if (psa_import_key(&attributes, reinterpret_cast<const uint8_t *>(key.data()),
                     key.size(), &id) != PSA_SUCCESS)
    return {};
  uint8_t digest[PSA_HASH_MAX_SIZE] = {};
  size_t length = 0;
  const psa_status_t status =
      psa_mac_compute(id, mac, reinterpret_cast<const uint8_t *>(data.data()),
                      data.size(), digest, sizeof(digest), &length);
  psa_destroy_key(id);
  if (status != PSA_SUCCESS)
    return {};
  return std::string(reinterpret_cast<const char *>(digest), length);
}

std::string phSha256(std::string_view data) {
  if (!phTlsInitialize())
    return {};
  uint8_t digest[PSA_HASH_LENGTH(PSA_ALG_SHA_256)] = {};
  size_t length = 0;
  if (psa_hash_compute(
          PSA_ALG_SHA_256, reinterpret_cast<const uint8_t *>(data.data()),
          data.size(), digest, sizeof(digest), &length) != PSA_SUCCESS)
    return {};
  return std::string(reinterpret_cast<const char *>(digest), length);
}

std::string phWebhookRefusal(const PhWebhookAuth &auth,
                             const PhHttpServer::Request &request,
                             int64_t nowSeconds) {
  return refusal(auth, request, nowSeconds);
}

std::vector<std::pair<std::string, std::string>>
phWebhookSignatureHeaders(const PhWebhookAuth &auth, std::string_view body,
                          std::string_view id, int64_t timestampSeconds) {
  if (auth.scheme == PhWebhookScheme::None || auth.secret.empty())
    return {};
  if (auth.scheme == PhWebhookScheme::Token) {
    if (sameNoCase(auth.tokenHeader, "Authorization"))
      return {{auth.tokenHeader, "Bearer " + auth.secret}};
    return {{auth.tokenHeader, auth.secret}};
  }
  if (const auto spec = bodySignature(auth))
    return {{spec->header,
             spec->prefix + encode(spec->encoding, phHmac(spec->algorithm,
                                                          auth.secret, body))}};
  const std::string stamp = std::to_string(timestampSeconds);
  switch (auth.scheme) {
  case PhWebhookScheme::Slack:
    return {
        {"X-Slack-Request-Timestamp", stamp},
        {"X-Slack-Signature",
         "v0=" + phHexEncode(phHmac(PhHmacAlgorithm::Sha256, auth.secret,
                                    std::format("v0:{}:{}", stamp, body)))}};
  case PhWebhookScheme::Stripe:
    return {
        {"Stripe-Signature",
         std::format("t={},v1={}", stamp,
                     phHexEncode(phHmac(PhHmacAlgorithm::Sha256, auth.secret,
                                        std::format("{}.{}", stamp, body))))}};
  case PhWebhookScheme::StandardWebhooks: {
    const auto key = standardKey(auth.secret);
    if (!key)
      return {};
    const std::string digest = phHmac(PhHmacAlgorithm::Sha256, *key,
                                      std::format("{}.{}.{}", id, stamp, body));
    return {{"webhook-id", std::string(id)},
            {"webhook-timestamp", stamp},
            {"webhook-signature",
             "v1," + encode(PhDigestEncoding::Base64, digest)}};
  }
  default:
    return {};
  }
}

PH_REGISTRATION {
  PhEnum<PhWebhookScheme>("WebhookScheme")
      .module("Network")
      .value("None", PhWebhookScheme::None)
      .value("Token", PhWebhookScheme::Token)
      .value("Hmac", PhWebhookScheme::Hmac)
      .value("StandardWebhooks", PhWebhookScheme::StandardWebhooks)
      .value("GitHub", PhWebhookScheme::GitHub)
      .value("Slack", PhWebhookScheme::Slack)
      .value("Stripe", PhWebhookScheme::Stripe)
      .value("Line", PhWebhookScheme::Line)
      .value("Shopify", PhWebhookScheme::Shopify);

  PhEnum<PhHmacAlgorithm>("HmacAlgorithm")
      .module("Network")
      .value("Sha256", PhHmacAlgorithm::Sha256)
      .value("Sha1", PhHmacAlgorithm::Sha1)
      .value("Sha512", PhHmacAlgorithm::Sha512);

  PhEnum<PhDigestEncoding>("DigestEncoding")
      .module("Network")
      .value("Hex", PhDigestEncoding::Hex)
      .value("Base64", PhDigestEncoding::Base64);
}
