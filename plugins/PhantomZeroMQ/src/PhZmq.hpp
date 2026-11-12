#pragma once

#include <memory>
#include <mutex>
#include <string>
#include <vector>

// The ZeroMQ socket patterns the nodes offer.
enum class PhZmqPattern : int {
  Publish,
  Subscribe,
  Push,
  Pull,
  Request,
  Reply,
};

// One ZeroMQ socket, in the one context of this module (so inproc:// reaches
// between nodes). Used from the thread that owns its node; closeAll() may close
// it from another, under its lock, before the module goes.
class PhZmqSocket {
public:
  PhZmqSocket();
  ~PhZmqSocket();
  PhZmqSocket(const PhZmqSocket &) = delete;
  PhZmqSocket &operator=(const PhZmqSocket &) = delete;

  // Binds (or connects to) `endpoint`: tcp://*:5555, tcp://host:5555,
  // ipc://name, inproc://name. False and why in `error`.
  bool open(PhZmqPattern pattern, const std::string &endpoint, bool bind,
            std::string &error);
  void close();
  bool isOpen() const;

  // A subscriber's topics: what a message's first frame begins with ("" for
  // everything).
  bool subscribe(const std::string &prefix, std::string &error);

  // A message of one or more frames. Never waits: false when it cannot go now
  // (no peer for a push, a request still out) or went wrong.
  bool send(const std::vector<std::string> &frames, std::string &error);
  // The next message, if one is there; never waits. False with `error` empty
  // for nothing there.
  bool receive(std::vector<std::string> &frames, std::string &error);

  // Closes every socket of this module: its threads end with the context.
  static void closeAll();

private:
  mutable std::mutex _mutex;
  void *_socket = nullptr;
};
