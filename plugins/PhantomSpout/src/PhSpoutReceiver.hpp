#pragma once

#include <cstdint>
#include <memory>
#include <string>

class PhGpuTexture;

// One connection to a Spout sender, on a thread of its own.
//
// The thread polls the sender for new frames and copies each one, on the GPU,
// into the next of a small ring of bridge textures (see PhSpoutBridge); the
// render side picks up whichever was written last. A ring rather than one
// texture so that a copy never waits for the engine to finish sampling the
// frame before -- the keyed mutex would keep that correct, but by stalling.
//
// A sender that is not there yet is waited for, and one that goes away leaves
// its last frame showing until it, or another under the same name, is back:
// which is what a receiver in a show should do while a sending application
// restarts.
class PhSpoutReceiver {
public:
  // The frame to show: a texture the engine can sample, and which one it is.
  // The texture keeps the whole ring it belongs to alive, so it stays valid for
  // as long as it is held, however the sender changes meanwhile.
  struct Frame {
    std::shared_ptr<PhGpuTexture> texture;
    uint64_t count = 0;
  };

  // Empty means Spout's active sender: the one last started or selected, which
  // is what a single-sender setup wants.
  explicit PhSpoutReceiver(std::string senderName);
  ~PhSpoutReceiver();

  PhSpoutReceiver(const PhSpoutReceiver &) = delete;
  PhSpoutReceiver &operator=(const PhSpoutReceiver &) = delete;

  // The last frame received. Never waits on the receiving thread. Any thread.
  Frame latest() const;
  // Whether a sender is connected right now, and which.
  bool isConnected() const;
  std::string connectedName() const;

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
};
