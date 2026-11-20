#pragma once

#include <cstdint>
#include <map>
#include <memory>
#include <mutex>
#include <string>

class PhHttpServer;

// Something a WHIP or WHEP request can reach: an output broadcasting a canvas
// (WHEP, the browser receives), or an input waiting for a publisher (WHIP,
// the browser or OBS sends).
class PhWebRtcEndpoint {
public:
  virtual ~PhWebRtcEndpoint() = default;

  // Answer an SDP offer. Blocks until the answer has its ICE candidates:
  // there is no trickle, so the one reply carries everything. False with the
  // reason in `error` (an offer with no codec we can use).
  virtual bool answer(const std::string &offer, std::string &answerSdp,
                      std::string &sessionId, std::string &error) = 0;
  // The client's DELETE on its session resource.
  virtual void hangUp(const std::string &sessionId) = 0;
};

// The HTTP side of WHIP (RFC 9725) and WHEP: one server per port, shared by
// every output and input that names it.
//
//   POST   /whep/<name>        offer -> answer, 201 + Location (play)
//   DELETE /whep/<name>/<id>   end that session
//   POST   /whip/<name>        offer -> answer, 201 + Location (publish)
//   DELETE /whip/<name>/<id>
//   GET    /whep/<name>        a page that plays the stream
//   GET    /whip/<name>        a page that publishes this browser's camera
//   GET    /                   what is published here
//
// The pages are served from the same origin as the endpoints, so a browser
// needs no CORS preflight (which this HTTP server could not answer).
class PhWebRtcServer {
public:
  enum class Kind { Whep, Whip };

  // The server on this port, started on first use. Null with `error` when the
  // port cannot be bound.
  static std::shared_ptr<PhWebRtcServer> acquire(uint16_t port,
                                                 std::string *error = nullptr);

  ~PhWebRtcServer();

  // A second endpoint under a taken name replaces the first.
  void publish(Kind kind, const std::string &name,
               const std::shared_ptr<PhWebRtcEndpoint> &endpoint);
  // Only removes `endpoint`'s own entry, so a replaced one cannot take its
  // successor down with it.
  void unpublish(Kind kind, const std::string &name,
                 const PhWebRtcEndpoint *endpoint);

  uint16_t port() const { return _port; }
  // Path of an endpoint ("/whep/<name>"), with the name URL-escaped.
  static std::string path(Kind kind, const std::string &name);

private:
  explicit PhWebRtcServer(uint16_t port);
  bool start(std::string *error);
  std::shared_ptr<PhWebRtcEndpoint> find(Kind kind, const std::string &name);

  uint16_t _port = 0;
  std::unique_ptr<PhHttpServer> _http;
  std::mutex _mutex;
  std::map<std::pair<Kind, std::string>, std::weak_ptr<PhWebRtcEndpoint>>
      _endpoints;
};
