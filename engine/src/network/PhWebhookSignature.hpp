#pragma once

#include "network/PhHttpServer.hpp"
#include "reflection/PhApi.hpp"

#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// How a webhook's sender proves itself. The named services sign the way their
// documentation says; Hmac describes any other that signs its body.
enum class PhWebhookScheme : uint8_t {
  None,
  // The secret itself, in a header.
  Token,
  // An HMAC of the body, in a header, as `signatureHeader` and the rest say.
  Hmac,
  // standardwebhooks.com: webhook-id, webhook-timestamp, webhook-signature.
  StandardWebhooks,
  GitHub,
  Slack,
  Stripe,
  Line,
  Shopify,
};

enum class PhHmacAlgorithm : uint8_t { Sha256, Sha1, Sha512 };
enum class PhDigestEncoding : uint8_t { Hex, Base64 };

struct PhWebhookAuth {
  PhWebhookScheme scheme = PhWebhookScheme::None;
  std::string secret;
  // Token: the header carrying it. Authorization carries "Bearer <secret>",
  // any other the secret alone.
  std::string tokenHeader = "Authorization";
  // Hmac.
  std::string signatureHeader = "X-Signature";
  PhHmacAlgorithm algorithm = PhHmacAlgorithm::Sha256;
  PhDigestEncoding encoding = PhDigestEncoding::Hex;
  std::string prefix; // before the digest: "sha256="
  // None, Token, Hmac: the headers that name a delivery (a resend has the same
  // one) and its kind of event. The named services have their own.
  std::string idHeader;
  std::string eventHeader;
  // How far a signed time may be from now (Standard Webhooks, Slack, Stripe):
  // a delivery recorded and sent again later is refused.
  int64_t toleranceSeconds = 300;
};

// Empty when `request` is signed as `auth` says; otherwise why not, in words
// for a status -- never the secret, nor what the right signature would be.
PH_API std::string phWebhookRefusal(const PhWebhookAuth &auth,
                                    const PhHttpServer::Request &request,
                                    int64_t nowSeconds);

// The headers that sign `body` as `auth` says, for sending it. `id` and
// `timestampSeconds` go where the scheme signs them (Standard Webhooks,
// Slack, Stripe).
PH_API std::vector<std::pair<std::string, std::string>>
phWebhookSignatureHeaders(const PhWebhookAuth &auth, std::string_view body,
                          std::string_view id, int64_t timestampSeconds);

// The HMAC of `data`, as bytes. Empty when it cannot be made (an empty key).
PH_API std::string phHmac(PhHmacAlgorithm algorithm, std::string_view key,
                          std::string_view data);
// The SHA-256 of `data`, as bytes. Empty when the crypto library cannot start.
PH_API std::string phSha256(std::string_view data);
PH_API std::string phHexEncode(std::string_view bytes);
// Takes as long whatever the bytes, so a guess learns nothing from the time
// its refusal took.
PH_API bool phConstantTimeEqual(std::string_view a, std::string_view b);
