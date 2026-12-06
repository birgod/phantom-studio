#include "network/PhWebhook.hpp"

#include "reflection/PhReflection.hpp"

#include <algorithm>
#include <cctype>

#include <nlohmann/json.hpp>

using Json = nlohmann::json;

namespace {

Json parsed(const std::string &body) {
  return Json::parse(body, nullptr, false);
}

std::string textAt(const Json &json, std::initializer_list<const char *> path) {
  const Json *at = &json;
  for (const char *key : path) {
    if (!at->is_object() || !at->contains(key))
      return {};
    at = &(*at)[key];
  }
  return at->is_string() ? at->get<std::string>() : std::string();
}

// "application/json; charset=utf-8" -> "application/json".
std::string mediaType(const std::string &contentType) {
  std::string type = contentType.substr(0, contentType.find(';'));
  while (!type.empty() && std::isspace(static_cast<unsigned char>(type.back())))
    type.pop_back();
  std::ranges::transform(type, type.begin(), [](unsigned char c) {
    return static_cast<char>(std::tolower(c));
  });
  return type;
}

bool isForm(const std::string &contentType) {
  return mediaType(contentType) == "application/x-www-form-urlencoded";
}

int hexValue(char c) {
  if (c >= '0' && c <= '9')
    return c - '0';
  if (c >= 'a' && c <= 'f')
    return c - 'a' + 10;
  if (c >= 'A' && c <= 'F')
    return c - 'A' + 10;
  return -1;
}

std::string decoded(std::string_view text) {
  std::string out;
  out.reserve(text.size());
  for (size_t i = 0; i < text.size(); ++i) {
    if (text[i] == '+') {
      out += ' ';
    } else if (text[i] == '%' && i + 2 < text.size() &&
               hexValue(text[i + 1]) >= 0 && hexValue(text[i + 2]) >= 0) {
      out +=
          static_cast<char>(hexValue(text[i + 1]) * 16 + hexValue(text[i + 2]));
      i += 2;
    } else {
      out += text[i];
    }
  }
  return out;
}

std::string idOf(const PhWebhookAuth &auth,
                 const PhHttpServer::Request &request) {
  switch (auth.scheme) {
  case PhWebhookScheme::GitHub:
    return request.header("X-GitHub-Delivery");
  case PhWebhookScheme::Shopify:
    return request.header("X-Shopify-Webhook-Id");
  case PhWebhookScheme::StandardWebhooks:
    return request.header("webhook-id");
  case PhWebhookScheme::Stripe:
    return textAt(parsed(request.body), {"id"});
  case PhWebhookScheme::Slack:
    return textAt(parsed(request.body), {"event_id"});
  case PhWebhookScheme::Line:
    return {};
  default:
    return auth.idHeader.empty() ? std::string()
                                 : request.header(auth.idHeader);
  }
}

std::string eventOf(const PhWebhookAuth &auth,
                    const PhHttpServer::Request &request,
                    const std::string &contentType) {
  switch (auth.scheme) {
  case PhWebhookScheme::GitHub:
    return request.header("X-GitHub-Event");
  case PhWebhookScheme::Shopify:
    return request.header("X-Shopify-Topic");
  case PhWebhookScheme::StandardWebhooks:
  case PhWebhookScheme::Stripe:
    return textAt(parsed(request.body), {"type"});
  case PhWebhookScheme::Slack: {
    // A slash command is a form; the Events API is JSON.
    if (isForm(contentType)) {
      const auto form = phParseForm(request.body);
      const auto command = form.find("command");
      return command == form.end() ? std::string() : command->second;
    }
    const Json json = parsed(request.body);
    const std::string inner = textAt(json, {"event", "type"});
    return inner.empty() ? textAt(json, {"type"}) : inner;
  }
  case PhWebhookScheme::Line: {
    // A delivery may carry several events; one names it.
    const Json json = parsed(request.body);
    if (json.is_object() && json.contains("events") &&
        json["events"].is_array() && json["events"].size() == 1)
      return textAt(json["events"][0], {"type"});
    return {};
  }
  default:
    return auth.eventHeader.empty() ? std::string()
                                    : request.header(auth.eventHeader);
  }
}

PhHttpServer::Reply ok() {
  PhHttpServer::Reply reply;
  reply.set(200, R"({"ok":true})", "application/json");
  return reply;
}

} // namespace

std::map<std::string, std::string> phParseForm(std::string_view body) {
  std::map<std::string, std::string> fields;
  while (!body.empty()) {
    const size_t amp = body.find('&');
    const std::string_view pair = body.substr(0, amp);
    if (!pair.empty()) {
      const size_t equals = pair.find('=');
      fields[decoded(pair.substr(0, equals))] =
          equals == std::string_view::npos ? std::string()
                                           : decoded(pair.substr(equals + 1));
    }
    if (amp == std::string_view::npos)
      break;
    body.remove_prefix(amp + 1);
  }
  return fields;
}

std::optional<PhHttpServer::Reply>
phWebhookHandshake(const PhWebhookAuth &auth,
                   const PhHttpServer::Request &request) {
  switch (auth.scheme) {
  case PhWebhookScheme::Slack: {
    const Json json = parsed(request.body);
    if (textAt(json, {"type"}) != "url_verification")
      return std::nullopt;
    PhHttpServer::Reply reply;
    reply.set(200, textAt(json, {"challenge"}), "text/plain");
    return reply;
  }
  case PhWebhookScheme::GitHub:
    if (request.header("X-GitHub-Event") == "ping")
      return ok();
    return std::nullopt;
  case PhWebhookScheme::Line: {
    const Json json = parsed(request.body);
    if (json.is_object() && json.contains("events") &&
        json["events"].is_array() && json["events"].empty())
      return ok();
    return std::nullopt;
  }
  default:
    return std::nullopt;
  }
}

PhWebhookDelivery phWebhookDelivery(const PhWebhookAuth &auth,
                                    const PhHttpServer::Request &request,
                                    std::string from, int64_t receivedAt) {
  PhWebhookDelivery delivery;
  delivery.method = request.method;
  delivery.path = request.path;
  delivery.query.insert(request.params.begin(), request.params.end());
  delivery.headers.insert(request.headers.begin(), request.headers.end());
  delivery.body = request.body;
  delivery.form = request.form;
  delivery.contentType = request.header("Content-Type");
  delivery.from = std::move(from);
  delivery.receivedAt = receivedAt;
  delivery.id = idOf(auth, request);
  delivery.event = eventOf(auth, request, delivery.contentType);
  return delivery;
}

std::string phWebhookData(const PhWebhookDelivery &delivery) {
  if (!delivery.form.empty()) {
    Json fields = Json::object();
    for (const auto &part : delivery.form) {
      Json value = part.filename.empty()
                       ? Json(part.content)
                       : Json{{"filename", part.filename},
                              {"contentType", part.contentType},
                              {"size", part.content.size()}};
      if (!fields.contains(part.name)) {
        fields[part.name] = std::move(value);
        continue;
      }
      auto &kept = fields[part.name];
      if (!kept.is_array())
        kept = Json::array({std::move(kept)});
      kept.push_back(std::move(value));
    }
    return fields.dump(-1, ' ', false, Json::error_handler_t::replace);
  }
  if (isForm(delivery.contentType)) {
    Json fields = Json::object();
    for (const auto &[name, value] : phParseForm(delivery.body))
      fields[name] = value;
    return fields.dump(-1, ' ', false, Json::error_handler_t::replace);
  }
  const Json json = parsed(delivery.body);
  if (json.is_discarded())
    return "null";
  return json.dump(-1, ' ', false, Json::error_handler_t::replace);
}

std::string phWebhookDeliveryJson(const PhWebhookDelivery &delivery,
                                  size_t bodyLimit) {
  Json json = {
      {"id", delivery.id},
      {"event", delivery.event},
      {"method", delivery.method},
      {"path", delivery.path},
      {"query", delivery.query},
      {"headers", delivery.headers},
      {"contentType", delivery.contentType},
      {"from", delivery.from},
      {"receivedAt", delivery.receivedAt},
      {"body", delivery.body.substr(0, bodyLimit)},
  };
  if (delivery.body.size() > bodyLimit)
    json["bodyBytes"] = delivery.body.size();
  return json.dump(-1, ' ', false, Json::error_handler_t::replace);
}

PH_REGISTRATION {
  PhType<PhWebhookDelivery>("WebhookDelivery")
      .module("Network")
      .constructor<>()
      .type_meta(PhMeta::Description,
                 "One request a webhook took: what it is (id, event), how it "
                 "came (method, path, query, headers, from, receivedAt in Unix "
                 "ns) and its body.")
      .property("id", &PhWebhookDelivery::id)
      .property("event", &PhWebhookDelivery::event)
      .property("method", &PhWebhookDelivery::method)
      .property("path", &PhWebhookDelivery::path)
      .property("query", &PhWebhookDelivery::query)
      .property("headers", &PhWebhookDelivery::headers)
      .property("body", &PhWebhookDelivery::body)
      .property("contentType", &PhWebhookDelivery::contentType)
      .property("from", &PhWebhookDelivery::from)
      .property("receivedAt", &PhWebhookDelivery::receivedAt);
}
