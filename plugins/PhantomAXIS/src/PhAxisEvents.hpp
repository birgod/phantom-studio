#pragma once

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// Name and value pairs as the camera sends them, in its order
// ({"port": "1"}, {"state": "0"}).
using PhAxisEventItems = std::vector<std::pair<std::string, std::string>>;

// One event as an AXIS camera notifies it over its event WebSocket
// (events:notify): what happened (the topic), to what (source: a port, a video
// channel), and its values (data: "state", "active", "day", ...).
struct PhAxisEvent {
  std::string topic;     // "tns1:Device/tnsaxis:IO/Port"
  int64_t timestamp = 0; // the camera's clock, milliseconds since 1970
  PhAxisEventItems source;
  PhAxisEventItems key;
  PhAxisEventItems data;

  // Topic and source: the same thing again, a newer state of it.
  std::string identity() const;
};

// A text message from the WebSocket as a notification; nullopt when it is
// another kind (the answer to configuring, say).
std::optional<PhAxisEvent> phAxisParseNotification(std::string_view message);
// The answer to events:configure: empty when the filter was taken, the
// camera's reason when it was not; nullopt when the message is not that
// answer.
std::optional<std::string> phAxisConfigureAnswer(std::string_view message);
// Topic filters, one a line (or split by '|' or ','), as the one ConcreteSet
// expression the camera takes: joined by '|' with no spaces, which it refuses.
std::string phAxisTopicExpression(const std::string &topics);
// The request that subscribes to `expression`.
std::string phAxisConfigureRequest(const std::string &expression);

// A camera's events as they happen: one WebSocket to it
// (vapix/ws-data-stream?sources=events), let in with a session token had over
// HTTP (wssession.cgi, so Digest is answered where it always is), subscribed
// to the topics, and opened again when it drops. Its own thread; the events
// wait to be taken in order, a newer state of the same thing taking the place
// of an older one not yet taken -- what the camera sends on subscribing (the
// state of every port, at once) does not bury what comes next.
class PhAxisEventStream {
public:
  struct Target {
    std::string host;
    int port = 80;  // the camera's HTTP port
    int wsPort = 0; // its WebSocket's; 0 is the same
    std::string user;
    std::string password;
    std::string topics; // as phAxisTopicExpression takes them

    bool operator==(const Target &) const = default;
  };

  PhAxisEventStream();
  ~PhAxisEventStream();

  PhAxisEventStream(const PhAxisEventStream &) = delete;
  PhAxisEventStream &operator=(const PhAxisEventStream &) = delete;

  // Subscribe to `target`, after letting go of any other.
  void start(Target target);
  void stop();
  bool running() const;
  const Target &target() const;

  // The next event, oldest first.
  std::optional<PhAxisEvent> next();
  // Subscribed now: the camera took the filter.
  bool connected() const;
  // Why it is not, empty while it is (or while it is still connecting).
  std::string problem() const;

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
};
