#include "PhHomeAssistantLogin.hpp"

#include <core/PhLog.hpp>
#include <core/PhString.hpp>
#include <network/PhHttpClient.hpp>
#include <network/PhUrl.hpp>
#include <network/PhWebSocket.hpp>

#include <format>
#include <utility>

using namespace std::chrono_literals;

namespace {

// For each step.
constexpr auto kTimeout = 10s;
// A home of thousands of entities takes a few MB to describe.
constexpr size_t kLargest = size_t{64} << 20;
// Ten years, as Home Assistant's own page gives them.
constexpr int kLifespan = 3650; // days

PhArchive hear(PhWebSocket &socket) {
  PhWebSocket::Message message;
  if (socket.receive(message, kTimeout) != PhWebSocket::Received::Message)
    return {};
  return PhArchive::fromJson(message.data);
}

std::string ask(const PhHomeAssistantServer &server, const std::string &token,
                const std::string &name, std::stop_token stop,
                std::string &why) {
  if (stop.stop_requested()) {
    why = "The sign-in was cancelled.";
    return {};
  }
  PhWebSocket socket;
  server.prepare(socket);
  const std::stop_callback leave(stop, [&] { socket.shutdown(); });
  std::string version;
  switch (phHomeAssistantLogin(socket, server, token, version)) {
  case PhHomeAssistantLogin::Taken:
    break;
  case PhHomeAssistantLogin::NotConnected:
    why = std::format("Cannot connect to {}: {}.", server.address.origin,
                      socket.error());
    return {};
  default:
    why = "Home Assistant does not take the sign-in it gave.";
    return {};
  }
  socket.sendText(PhArchive::object({{"id", 1},
                                     {"type", "auth/long_lived_access_token"},
                                     {"client_name", name},
                                     {"lifespan", kLifespan}})
                      .toJson());
  const PhArchive answer = hear(socket);
  socket.close();
  if (!answer.value("success", false)) {
    const std::string said = answer["error"].value("message", "");
    why = std::format("Home Assistant gave no access token: {}.",
                      said.empty() ? "it did not answer" : said);
    return {};
  }
  return answer.value("result", "");
}

} // namespace

void PhHomeAssistantServer::prepare(PhWebSocket &socket) const {
  socket.setVerifyPeer(verifyCertificate);
  if (!caFile.empty())
    socket.setCaCertPath(caFile);
  socket.setConnectTimeout(kTimeout);
  socket.setMaxMessageSize(kLargest);
}

PhOAuth2Client PhHomeAssistantServer::client() const {
  PhOAuth2Client client;
  client.authorizeUrl = address.origin + "/auth/authorize";
  client.tokenUrl = address.origin + "/auth/token";
  client.isRedirectItsId = true;
  client.allowsPlainHttp = true; // as the connection itself is
  client.verifyPeer = verifyCertificate;
  client.caCertPath = caFile;
  client.timeout = kTimeout;
  return client;
}

PhHomeAssistantLogin phHomeAssistantLogin(PhWebSocket &socket,
                                          const PhHomeAssistantServer &server,
                                          const std::string &token,
                                          std::string &version) {
  if (!socket.connect(server.address.socket))
    return PhHomeAssistantLogin::NotConnected;
  if (hear(socket).value("type", "") != "auth_required")
    return PhHomeAssistantLogin::NotUnderstood;
  socket.sendText(
      PhArchive::object({{"type", "auth"},
                         {"access_token", std::string(PhString::trim(token))}})
          .toJson());
  const PhArchive answer = hear(socket);
  version = answer.value("ha_version", "");
  const std::string type = answer.value("type", "");
  return type == "auth_ok"        ? PhHomeAssistantLogin::Taken
         : type == "auth_invalid" ? PhHomeAssistantLogin::Refused
                                  : PhHomeAssistantLogin::NotUnderstood;
}

std::string phHomeAssistantLastingToken(const PhHomeAssistantServer &server,
                                        const PhOAuth2Token &signedIn,
                                        const std::string &name,
                                        std::stop_token stop,
                                        std::string &why) {
  const std::string token = ask(server, signedIn.accessToken, name, stop, why);

  // Else Home Assistant would list it for months.
  PhHttpClient http(server.address.origin);
  http.setVerifyPeer(server.verifyCertificate);
  if (!server.caFile.empty())
    http.setCaCertPath(server.caFile);
  http.setConnectionTimeout(2);
  http.setReadTimeout(2);
  if (!http.post("/auth/revoke",
                 phFormEncode({{"token", signedIn.refreshToken}}),
                 "application/x-www-form-urlencoded")
           .ok())
    PH_LOG_WARN("Home Assistant: the browser's sign-in could not be ended; it "
                "is listed in the profile, under Security.");
  return token;
}
