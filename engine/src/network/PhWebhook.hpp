#pragma once

#include "network/PhHttpServer.hpp"
#include "network/PhWebhookSignature.hpp"
#include "reflection/PhApi.hpp"

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// One request a webhook took, as it came.
struct PhWebhookDelivery {
  // The sender's name for it (a resend has the same), or empty.
  std::string id;
  // Its kind, as the scheme says it ("push", "payment_intent.succeeded").
  std::string event;
  std::string method;
  std::string path;
  std::map<std::string, std::string> query;
  std::map<std::string, std::string> headers;
  std::string body;
  std::string contentType;
  // A multipart/form-data body's parts (the body is then empty).
  std::vector<PhHttpServer::FormPart> form;
  // Who sent it.
  std::string from;
  // Unix time, ns.
  int64_t receivedAt = 0;
};

// A scheme's handshake, answered here and not delivered: Slack's
// url_verification gets its challenge back, GitHub's ping and LINE's
// verification (no events) an ok. Asked once the request is verified.
PH_API std::optional<PhHttpServer::Reply>
phWebhookHandshake(const PhWebhookAuth &auth,
                   const PhHttpServer::Request &request);

// The request as a delivery, with its id and event as `auth`'s scheme names
// them.
PH_API PhWebhookDelivery phWebhookDelivery(const PhWebhookAuth &auth,
                                           const PhHttpServer::Request &request,
                                           std::string from,
                                           int64_t receivedAt);

// The body as JSON: itself when it is JSON, a form's fields as an object
// (a file as {filename, contentType, size}; a field sent more than once as
// an array), otherwise null.
PH_API std::string phWebhookData(const PhWebhookDelivery &delivery);

// application/x-www-form-urlencoded: '+' and %XX decoded.
PH_API std::map<std::string, std::string> phParseForm(std::string_view body);

// The delivery as a JSON object, its body cut to `bodyLimit` bytes.
PH_API std::string phWebhookDeliveryJson(const PhWebhookDelivery &delivery,
                                         size_t bodyLimit);
