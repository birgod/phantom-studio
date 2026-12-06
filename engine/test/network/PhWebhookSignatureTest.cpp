#include "network/PhWebhookSignature.hpp"

#include <string>

#include <gtest/gtest.h>

namespace {

PhHttpServer::Request
requestWith(std::string body,
            std::vector<std::pair<std::string, std::string>> headers) {
  PhHttpServer::Request request;
  request.method = "POST";
  request.path = "/hook";
  request.body = std::move(body);
  for (auto &[name, value] : headers)
    request.headers[name] = value;
  return request;
}

PhWebhookAuth auth(PhWebhookScheme scheme, std::string secret) {
  PhWebhookAuth a;
  a.scheme = scheme;
  a.secret = std::move(secret);
  return a;
}

constexpr int64_t kNow = 1700000000;

} // namespace

// --- The HMAC itself: RFC 2202 / RFC 4231 test case 2 -----------------------

TEST(PhWebhookSignatureTest, TheHmacIsTheRfcs) {
  const std::string key = "Jefe";
  const std::string data = "what do ya want for nothing?";
  EXPECT_EQ(phHexEncode(phHmac(PhHmacAlgorithm::Sha256, key, data)),
            "5bdcc146bf60754e6a042426089575c75a003f089d2739839dec58b964ec3843");
  EXPECT_EQ(phHexEncode(phHmac(PhHmacAlgorithm::Sha1, key, data)),
            "effcdf6ae5eb2fa2d27416d5f184df9c259a7c79");
  EXPECT_EQ(phHexEncode(phHmac(PhHmacAlgorithm::Sha512, key, data)),
            "164b7a7bfcf819e2e395fbe73b56e0a387bd64222e831fd610270cd7ea250554"
            "9758bf75c05a994a6d034f65f8f0e6fdcaeab1a34d4a6b4b636e070a38bce737");
  EXPECT_TRUE(phHmac(PhHmacAlgorithm::Sha256, "", data).empty());
}

// --- Each service's own example, from its documentation ---------------------

TEST(PhWebhookSignatureTest, GitHubsExampleIsAccepted) {
  const auto a = auth(PhWebhookScheme::GitHub, "It's a Secret to Everybody");
  const auto request = requestWith(
      "Hello, World!",
      {{"X-Hub-Signature-256", "sha256=757107ea0eb2509fc211221cce984b8a37570b"
                               "6d7586c22c46f4379c8b043e17"}});
  EXPECT_EQ(phWebhookRefusal(a, request, kNow), "");
  auto tampered = request;
  tampered.body = "Hello, World?";
  EXPECT_EQ(phWebhookRefusal(a, tampered, kNow),
            "the signature does not match");
}

TEST(PhWebhookSignatureTest, SlacksExampleIsAcceptedInItsTime) {
  const auto a =
      auth(PhWebhookScheme::Slack, "8f742231b10e8888abcd99yyyzzz85a5");
  const auto request = requestWith(
      "token=xyzz0WbapA4vBCDEFasx0q6G&team_id=T1DC2JH3J&team_domain="
      "testteamnow&channel_id=G8PSS9T3V&channel_name=foobar&user_id="
      "U2CERLKJA&user_name=roadrunner&command=%2Fwebhook-collect&text=&"
      "response_url=https%3A%2F%2Fhooks.slack.com%2Fcommands%2FT1DC2JH3J%"
      "2F397700885554%2F96rGlfmibIGlgcZRskXaIFfN&trigger_id=398738663015."
      "47445629121.803a0bc887a14d10d2c447fce8b6703c",
      {{"X-Slack-Request-Timestamp", "1531420618"},
       {"X-Slack-Signature", "v0=a2114d57b48eac39b9ad189dd8316235a7b4a8d21a10b"
                             "d27519666489c69b503"}});
  EXPECT_EQ(phWebhookRefusal(a, request, 1531420618 + 10), "");
  // The same delivery an hour later is a replay.
  EXPECT_NE(phWebhookRefusal(a, request, 1531420618 + 3600)
                .find("more than the 300 s allowed"),
            std::string::npos);
}

TEST(PhWebhookSignatureTest, StandardWebhooksExampleIsAccepted) {
  const auto a = auth(PhWebhookScheme::StandardWebhooks,
                      "whsec_MfKQ9r8GKYqrTwjUPD8ILPZIo2LaLaSw");
  const auto request = requestWith(
      R"({"test": 2432232314})",
      {{"webhook-id", "msg_p5jXN8AQM9LWM0D4loKWxJek"},
       {"webhook-timestamp", "1614265330"},
       // A second signature, as while a secret is rolled: any one will do.
       {"webhook-signature",
        "v1,AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA= "
        "v1,g0hM9SsE+OTPJTGt/tmIKtSyZlE3uFJELVlNIOLJ1OE="}});
  EXPECT_EQ(phWebhookRefusal(a, request, 1614265330), "");
  auto otherId = request;
  otherId.headers["webhook-id"] = "msg_other";
  EXPECT_EQ(phWebhookRefusal(a, otherId, 1614265330),
            "the signature does not match");
}

TEST(PhWebhookSignatureTest, StripesSignatureIsAnyOfItsV1s) {
  const auto a = auth(PhWebhookScheme::Stripe, "whsec_stripe");
  const auto request = requestWith(
      R"({"id":"evt_1","type":"payment_intent.succeeded"})",
      {{"Stripe-Signature",
        "t=1700000000,v1=00,v1=395127ef2b706aa704dabbca5ad26feee27efb852c4151"
        "48354dd0aeebf2bfc4,v0=ff"}});
  EXPECT_EQ(phWebhookRefusal(a, request, kNow), "");
  EXPECT_NE(phWebhookRefusal(a, request, kNow + 301), "");
}

TEST(PhWebhookSignatureTest, LineAndShopifySignTheBodyInBase64) {
  EXPECT_EQ(phWebhookRefusal(
                auth(PhWebhookScheme::Line, "line-channel-secret"),
                requestWith(R"({"destination":"U1","events":[]})",
                            {{"x-line-signature",
                              "fmce9N04fdSfNsj+lpuWVCS6LeXmVTPRkI+AviUeBL8="}}),
                kNow),
            "");
  EXPECT_EQ(phWebhookRefusal(
                auth(PhWebhookScheme::Shopify, "shopify-secret"),
                requestWith(R"({"id":1})",
                            {{"X-Shopify-Hmac-Sha256",
                              "GnHscbVjtjtA02SzM+6yb+4vvhJTO/18EJqccqOuIw0="}}),
                kNow),
            "");
}

// --- The generic schemes -----------------------------------------------------

TEST(PhWebhookSignatureTest, ATokenIsBearerInAuthorizationOrAloneElsewhere) {
  auto a = auth(PhWebhookScheme::Token, "t0ken");
  EXPECT_EQ(phWebhookRefusal(
                a, requestWith("", {{"authorization", "Bearer t0ken"}}), kNow),
            "");
  EXPECT_EQ(phWebhookRefusal(
                a, requestWith("", {{"Authorization", "Bearer t0kem"}}), kNow),
            "the token does not match");
  EXPECT_EQ(
      phWebhookRefusal(a, requestWith("", {{"Authorization", "t0ken"}}), kNow),
      "the token is not a Bearer one");
  EXPECT_EQ(phWebhookRefusal(a, requestWith("", {}), kNow),
            "no token (Authorization)");

  a.tokenHeader = "X-Webhook-Token";
  EXPECT_EQ(phWebhookRefusal(a, requestWith("", {{"X-Webhook-Token", "t0ken"}}),
                             kNow),
            "");
}

TEST(PhWebhookSignatureTest, AnHmacIsWhereAndHowItIsSaidToBe) {
  auto a = auth(PhWebhookScheme::Hmac, "Jefe");
  a.signatureHeader = "X-Hook-Sig";
  a.algorithm = PhHmacAlgorithm::Sha1;
  a.prefix = "sha1=";
  const std::string body = "what do ya want for nothing?";
  // Hex is read whatever its case.
  EXPECT_EQ(phWebhookRefusal(
                a,
                requestWith(body, {{"X-Hook-Sig",
                                    "sha1=EFFCDF6AE5EB2FA2D27416D5F184DF9C259A"
                                    "7C79"}}),
                kNow),
            "");
  EXPECT_EQ(
      phWebhookRefusal(
          a,
          requestWith(body, {{"X-Hook-Sig",
                              "effcdf6ae5eb2fa2d27416d5f184df9c259a7c79"}}),
          kNow),
      "the signature does not start with 'sha1='");
  EXPECT_EQ(phWebhookRefusal(a, requestWith(body, {}), kNow),
            "no signature (X-Hook-Sig)");
}

TEST(PhWebhookSignatureTest, WithoutASecretNothingIsAccepted) {
  for (const auto scheme :
       {PhWebhookScheme::Token, PhWebhookScheme::Hmac,
        PhWebhookScheme::StandardWebhooks, PhWebhookScheme::GitHub,
        PhWebhookScheme::Slack, PhWebhookScheme::Stripe, PhWebhookScheme::Line,
        PhWebhookScheme::Shopify})
    EXPECT_EQ(phWebhookRefusal(auth(scheme, ""), requestWith("{}", {}), kNow),
              "no secret is set on this machine");
  EXPECT_EQ(phWebhookRefusal(auth(PhWebhookScheme::None, ""),
                             requestWith("{}", {}), kNow),
            "");
}

// What one Phantom sends, another accepts: every scheme signs as it checks.
TEST(PhWebhookSignatureTest, WhatIsSignedIsAccepted) {
  const std::string body = R"({"zone":"A","count":3})";
  for (const auto scheme :
       {PhWebhookScheme::Token, PhWebhookScheme::Hmac,
        PhWebhookScheme::StandardWebhooks, PhWebhookScheme::GitHub,
        PhWebhookScheme::Slack, PhWebhookScheme::Stripe, PhWebhookScheme::Line,
        PhWebhookScheme::Shopify}) {
    const auto a = auth(scheme, scheme == PhWebhookScheme::StandardWebhooks
                                    ? "whsec_c2VjcmV0LWJ5dGVz"
                                    : "s3cret");
    const auto headers = phWebhookSignatureHeaders(a, body, "msg_1", kNow);
    ASSERT_FALSE(headers.empty()) << static_cast<int>(scheme);
    const auto request = requestWith(body, headers);
    EXPECT_EQ(phWebhookRefusal(a, request, kNow), "")
        << static_cast<int>(scheme);
    auto tampered = request;
    tampered.body += " ";
    if (scheme != PhWebhookScheme::Token)
      EXPECT_EQ(phWebhookRefusal(a, tampered, kNow),
                "the signature does not match")
          << static_cast<int>(scheme);
  }
}

TEST(PhWebhookSignatureTest, ARefusalNeverSaysTheSecret) {
  const auto a = auth(PhWebhookScheme::Token, "very-secret-token");
  const std::string why = phWebhookRefusal(
      a, requestWith("", {{"Authorization", "Bearer guess"}}), kNow);
  EXPECT_EQ(why.find("very-secret-token"), std::string::npos);
}

TEST(PhWebhookSignatureTest, ComparingTakesEqualLengthsOnly) {
  EXPECT_TRUE(phConstantTimeEqual("abc", "abc"));
  EXPECT_FALSE(phConstantTimeEqual("abc", "abd"));
  EXPECT_FALSE(phConstantTimeEqual("abc", "abcd"));
  EXPECT_TRUE(phConstantTimeEqual("", ""));
}
