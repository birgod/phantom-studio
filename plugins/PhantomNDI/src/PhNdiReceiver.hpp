#pragma once

#include <media/PhMediaSource.hpp>
#include <video/PhVideoFrame.hpp>
#include "PhNdiRuntime.hpp"

#include <memory>
#include <string>
#include <vector>

// One NDI source being received: the capture core, not a resource.
//
// The same split as the webcam's capture: this owns the connection and a
// thread, and the resource classes above decide whose lifecycle it follows. A
// receiver is worth sharing -- two textures showing one stream must not open it
// twice, because each connection is a second copy over the network.
class PhNdiReceiver : public PhMediaSource {
public:
  PhNdiReceiver();
  ~PhNdiReceiver();

  PhNdiReceiver(const PhNdiReceiver &) = delete;
  PhNdiReceiver &operator=(const PhNdiReceiver &) = delete;

  // The full NDI name to connect to ("MACHINE (Stream)") and where discovery
  // found it. Discovery happens in PhNdiSources, which resolves both first --
  // so opening never waits for the network to answer, and can be called from a
  // thread that must not stop.
  // ⚠️ The address matters as much as the name. Given a name alone, the SDK
  // starts a finder of its own to look the source up again, and on Windows
  // that took four to six seconds before the first frame, every time (two
  // with the address).
  void setResolvedName(const std::string &name, const std::string &url = {});
  const std::string &sourceName() const;

  bool open() override;
  void close() override;
  bool isOpen() const override { return isReceiving(); }
  bool isReceiving() const;

  // Rises once per published frame. A consumer compares it rather than the
  // pixels: it is the cheapest possible "is there anything new".
  uint64_t frameCount() const override;

  // The most recent frame; invalid before one arrives. RGBA8, from a pool --
  // holding it is what keeps its buffer out of circulation, so consumers keep
  // it only while they need it.
  PhVideoFrame acquireFrame() override;

  // Interleaved float audio received since the last call, at `channels`.
  // Returns the frames written. The receiver keeps a short backlog and drops
  // the oldest -- the network's clock is not ours, and a consumer that stops
  // asking must not grow memory without limit.
  int readAudio(float *out, int frames, int channels) override;
  int audioSampleRate() const;

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
};
