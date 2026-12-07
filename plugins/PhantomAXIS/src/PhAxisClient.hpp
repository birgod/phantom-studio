#pragma once

#include <network/PhHttpClient.hpp>
#include "PhAxisAuth.hpp"

#include <cstdint>
#include <functional>
#include <optional>
#include <string>

// What the camera says it is (basicdeviceinfo.cgi, or param.cgi on an AXIS
// OS too old for it).
struct PhAxisDeviceInfo {
  std::string product;  // "AXIS P1465-LE Bullet Camera"
  std::string model;    // "P1465-LE"
  std::string firmware; // AXIS OS, "11.11.92"
  std::string serial;
};

// VAPIX over HTTP to one camera, as one user. The first request that comes
// back 401 brings the camera's challenge; every request after answers it
// (Digest with a fresh count each time, or Basic), and a stale nonce is
// answered again once. Not thread safe: one connection, one thread.
class PhAxisClient {
public:
  PhAxisClient(const std::string &host, int port, std::string user,
               std::string password);

  void setTimeouts(int connectSeconds, int readSeconds);

  struct Reply {
    int status = 0; // 0: the camera was not reached
    std::string body;
  };
  Reply get(const std::string &uri);
  Reply post(const std::string &uri, const std::string &body,
             const std::string &contentType);
  // The response's body to `onData` as it arrives, until it returns false or
  // the stream ends. The challenge is had first from a request that answers
  // at once, so a stream never starts unauthenticated. The status, 0 when
  // the camera was not reached.
  int stream(const std::string &uri,
             const std::function<bool(const char *, size_t)> &onData);

  std::optional<PhAxisDeviceInfo> deviceInfo();

  // A token that lets one WebSocket in without answering the challenge
  // itself (axis-cgi/wssession.cgi), good for 15 seconds; empty when the
  // camera gives none.
  std::string webSocketSession();

  // Why the camera's authentication cannot be answered; empty when it can.
  const std::string &problem() const { return _problem; }

private:
  PhHttpClient::Headers authorization(const char *method,
                                      const std::string &uri);
  // A 401's challenge, taken up; false when there is none to answer.
  bool learn(const PhHttpClient::Response &response);
  // What an answer's status says about the user and password.
  void note(int status);

  PhHttpClient _http;
  std::string _user, _password;
  std::optional<PhAxisChallenge> _challenge;
  uint32_t _count = 0;
  std::string _cnonce;
  std::string _problem;
};
