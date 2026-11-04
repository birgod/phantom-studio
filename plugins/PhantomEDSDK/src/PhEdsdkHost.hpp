#pragma once

#include <functional>
#include <string>

// The SDK's one thread. EdsGetEvent is per process and delivers on the thread
// that opened the session, and on Windows each thread that touches a camera
// needs its own COM apartment, so everything goes here. Canon's multi-camera
// sample does the same; it means cameras share the time of one USB call at a
// time.
class PhEdsdkHost {
public:
  static PhEdsdkHost &instance();

  // Run on the SDK's thread and wait, starting the SDK if it has not started.
  // From the SDK's thread (a callback) it runs at once. False when the SDK
  // would not start; startError() says why.
  bool run(const std::function<void()> &fn);
  std::string startError() const;

  // Terminate the SDK and join its thread. Every camera has been closed. The
  // next run() starts again.
  void shutdown();

private:
  PhEdsdkHost();
  ~PhEdsdkHost();
  struct Impl;
  Impl *_impl;
};
