#pragma once

#include "scene/graph/PhGraphNode.hpp"
#include "PhZmq.hpp"

#include <cstdint>
#include <string>

enum class PhZmqSendPattern : int { Publish, Push };
enum class PhZmqReceivePattern : int { Subscribe, Pull };

// What every ZeroMQ node has: where (`endpoint`), whether it binds there or
// connects, and its socket, opened when the graph starts and again after an
// edit or a second after it could not be.
class PhZmqNode : public PhGraphNode {
public:
  const std::string &getEndpoint() const { return _endpoint; }
  void setEndpoint(const std::string &endpoint);
  bool getBind() const { return _bind; }
  void setBind(bool bind);

  void onStart() override;
  void onStop() override;

protected:
  PhZmqNode(const char *name, std::string endpoint, bool bind);
  virtual PhZmqPattern pattern() const = 0;
  virtual bool afterOpen(std::string &) { return true; }
  // Opens it if it is not; false (and `error` said) while it cannot be.
  bool ready();
  void reopen() { _stale = true; }
  void say(const std::string &error);

  PhZmqSocket _socket;

private:
  std::string _endpoint;
  bool _bind = false;
  bool _stale = true;
  int64_t _lastTryNs = 0;
};

// Sends `data` (bytes, as Pack Binary or Encode Point Cloud make them) as a
// message, after `topic` as its first frame when there is one: whenever data
// changes, or with something wired into `send`, when that fires. Publish
// sends to every subscriber, Push to one puller in turn.
class PhZmqSendNode : public PhZmqNode {
public:
  PhZmqSendNode();
  PhZmqSendPattern getPattern() const { return _pattern; }
  void setPattern(PhZmqSendPattern pattern);
  void process() override;

protected:
  PhZmqPattern pattern() const override;

private:
  PhZmqSendPattern _pattern = PhZmqSendPattern::Publish;
  uint64_t _seenSend = 0;
};

// What comes from a publisher (Subscribe, to topics beginning with
// `subscribe`) or a pusher (Pull). Each step, the latest message on `data`
// (its last frame) and `topic` (its first, when it has more than one), and how
// many came; with `queue`, one message a step, in order.
class PhZmqReceiveNode : public PhZmqNode {
public:
  PhZmqReceiveNode();
  PhZmqReceivePattern getPattern() const { return _pattern; }
  void setPattern(PhZmqReceivePattern pattern);
  const std::string &getSubscribe() const { return _subscribe; }
  void setSubscribe(const std::string &prefix);
  bool getQueue() const { return _queue; }
  void setQueue(bool queue);
  void process() override;

protected:
  PhZmqPattern pattern() const override;
  bool afterOpen(std::string &error) override;

private:
  PhZmqReceivePattern _pattern = PhZmqReceivePattern::Subscribe;
  std::string _subscribe;
  bool _queue = false;
  std::vector<std::vector<std::string>> _waiting;
};

// Asks a Reply socket: sends `data` when `send` fires, and puts the answer on
// `reply`. One that does not come in `timeout` seconds fails; the next request
// goes all the same.
class PhZmqRequestNode : public PhZmqNode {
public:
  PhZmqRequestNode();
  float getTimeout() const { return _timeout; }
  void setTimeout(float seconds);
  void onStart() override;
  void process() override;

protected:
  PhZmqPattern pattern() const override { return PhZmqPattern::Request; }

private:
  float _timeout = 2.0f;
  uint64_t _seenSend = 0;
  int64_t _sentNs = 0;
  bool _waiting = false;
};

// Answers a Request socket: a request comes out on `request` with
// `received`, and `reply` goes back when `respond` fires -- or, with nothing
// wired into `respond`, straight away. One not answered in `timeout` seconds
// gets `reply` as it is, so the asker is not left waiting.
class PhZmqReplyNode : public PhZmqNode {
public:
  PhZmqReplyNode();
  float getTimeout() const { return _timeout; }
  void setTimeout(float seconds);
  void onStart() override;
  void process() override;

protected:
  PhZmqPattern pattern() const override { return PhZmqPattern::Reply; }

private:
  void answer();
  float _timeout = 2.0f;
  uint64_t _seenRespond = 0;
  int64_t _askedNs = 0;
  bool _asked = false;
};
