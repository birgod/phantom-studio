#pragma once

#include <network/PhHttpClient.hpp>
#include <network/PhHttpRouter.hpp>
#include <network/PhUrl.hpp>
#include <serialization/PhArchive.hpp>

#include <atomic>
#include <chrono>
#include <map>
#include <mutex>
#include <string>
#include <vector>

// The part of Home Assistant a person signs in to, on the loopback: its pages
// for tokens, and a WebSocket that takes them.
class PhFakeSignIn {
public:
  using Fields = std::map<std::string, std::string>;

  std::atomic<bool> givesTokens = true;

  PhFakeSignIn() {
    auto &router = PhHttpRouter::shared();
    std::string why;
    const PhIpAddress here = PhIpAddress::loopback();
    _routes.push_back(router.add(
        PhEndpoint(here, 0), "/auth/token", {"POST"},
        [this](const PhHttpServer::Request &request,
               PhHttpServer::Reply &reply) {
          std::lock_guard lock(_mutex);
          _asked = fields(request.body);
          if (_asked["code"] == "right")
            reply.set(200,
                      R"({"access_token":"short","refresh_token":"session",
                          "expires_in":1800,"token_type":"Bearer"})",
                      "application/json");
          else
            reply.set(400,
                      R"({"error":"invalid_request",
                          "error_description":"Invalid code"})",
                      "application/json");
        },
        why));
    _port = router.port(_routes.front());
    _routes.push_back(router.add(
        PhEndpoint(here, _port), "/auth/revoke", {"POST"},
        [this](const PhHttpServer::Request &request, PhHttpServer::Reply &) {
          std::lock_guard lock(_mutex);
          _revoked.push_back(fields(request.body)["token"]);
        },
        why));
    _routes.push_back(router.addSocket(
        PhEndpoint(here, _port), "/api/websocket",
        [](const PhHttpServer::Request &, PhHttpServer::Reply &) {
          return true;
        },
        [this](const PhHttpServer::Request &, PhHttpServer::Socket &socket) {
          serve(socket);
        },
        why));
  }
  ~PhFakeSignIn() {
    for (const auto route : _routes)
      PhHttpRouter::shared().remove(route);
  }

  std::string url() const {
    return "http://127.0.0.1:" + std::to_string(_port);
  }

  // What the browser does once the person is done with the page at `page`: goes
  // back with `what`. The answer's status.
  static int comeBack(const std::string &page, const std::string &what) {
    Fields query = fields(page.substr(page.find('?') + 1));
    const auto [base, path] = phSplitUrl(query["redirect_uri"]);
    PhHttpClient http(base);
    return http.get(path + "?" + what + "&state=" + query["state"]).status;
  }
  static Fields fields(const std::string &text) {
    Fields out;
    for (auto &[name, value] : phFormDecode(text))
      out[name] = value;
    return out;
  }

  // Of the last who asked for a token.
  Fields asked() const {
    std::lock_guard lock(_mutex);
    return _asked;
  }
  std::vector<std::string> revoked() const {
    std::lock_guard lock(_mutex);
    return _revoked;
  }
  // The tokens that were logged in with, and the one asked for last.
  std::vector<std::string> logins() const {
    std::lock_guard lock(_mutex);
    return _logins;
  }
  PhArchive wish() const {
    std::lock_guard lock(_mutex);
    return _wish;
  }

private:
  void serve(PhHttpServer::Socket &socket) {
    using Received = PhHttpServer::Socket::Received;
    socket.sendText(R"({"type":"auth_required","ha_version":"2026.12.3"})");
    bool isIn = false;
    std::string text;
    for (;;) {
      const Received received =
          socket.receive(text, std::chrono::milliseconds(20));
      if (received == Received::Closed)
        return;
      if (received != Received::Text)
        continue;
      const PhArchive message = PhArchive::fromJson(text);
      if (!isIn) {
        const std::string token = message.value("access_token", "");
        {
          std::lock_guard lock(_mutex);
          _logins.push_back(token);
        }
        isIn = token == "short" || token == "lasting";
        socket.sendText(isIn ? R"({"type":"auth_ok","ha_version":"2026.12.3"})"
                             : R"({"type":"auth_invalid"})");
        if (!isIn)
          return;
        continue;
      }
      PhArchive answer = PhArchive::object({{"id", message.value("id", 0)},
                                            {"type", "result"},
                                            {"success", true}});
      if (message.value("type", "") == "auth/long_lived_access_token") {
        std::lock_guard lock(_mutex);
        _wish = message;
        answer["result"] = "lasting";
        if (!givesTokens) {
          answer["success"] = false;
          answer["error"] = PhArchive::object(
              {{"code", "unknown_error"}, {"message", "Not today"}});
        }
      }
      socket.sendText(answer.toJson());
    }
  }

  std::vector<PhHttpRouter::Route> _routes;
  uint16_t _port = 0;
  mutable std::mutex _mutex;
  Fields _asked;
  std::vector<std::string> _revoked;
  std::vector<std::string> _logins;
  PhArchive _wish;
};