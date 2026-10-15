#pragma once

#include <cstdint>
#include <memory>
#include <string>

class PhGpuTexture;

// One connection to a Syphon server.
//
// Frames arrive on Syphon's own queue, as a "new frame" message: each names
// the server's IOSurface, which the engine samples directly (see
// PhSyphonSurface). A texture is made only when the server's surface changes --
// a new server, or this one at a new size -- so a frame costs nothing here but
// a count; what the render side samples is whatever the server last drew.
//
// A thread of its own keeps the connection: a server that is not there yet is
// waited for, and one that goes away leaves its last frame showing until it,
// or another of the same name, is back -- which is what a receiver in a show
// should do while a serving application restarts.
class PhSyphonReceiver {
public:
  // The frame to show: a texture the engine can sample, and which one it is.
  // The texture keeps its surface alive for as long as it is held, however the
  // server changes meanwhile.
  struct Frame {
    std::shared_ptr<PhGpuTexture> texture;
    uint64_t count = 0;
  };

  // Which server, as PhSyphonServers::Server::matches() takes it. Empty means
  // the first one there is, which is what a single-server setup wants.
  explicit PhSyphonReceiver(std::string selection);
  ~PhSyphonReceiver();

  PhSyphonReceiver(const PhSyphonReceiver &) = delete;
  PhSyphonReceiver &operator=(const PhSyphonReceiver &) = delete;

  // The last frame received. Never waits on a frame arriving. Any thread.
  Frame latest() const;
  // Whether a server is connected right now, and which (its display name).
  bool isConnected() const;
  std::string connectedName() const;

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
};
