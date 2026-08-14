#pragma once

#include "PhNdiRuntime.hpp"
#include <PhVideoFrame.hpp>
#include <memory>
#include <string>
#include <vector>

// One NDI source being received: the capture core, not a resource.
//
// The same split as the webcam: this owns the connection and a thread, and the
// resource classes above decide whose lifecycle it follows. A receiver is worth
// sharing -- two textures showing one stream must not open it twice, because
// each connection is a second copy over the network.
class PhNdiReceiver {
public:
  PhNdiReceiver();
  ~PhNdiReceiver();

  PhNdiReceiver(const PhNdiReceiver &) = delete;
  PhNdiReceiver &operator=(const PhNdiReceiver &) = delete;

  // Connect to a stream by its full NDI name ("MACHINE (Stream)"). Discovery
  // happens in PhNdiSources, which resolves the name first -- so this never
  // waits for the network to answer, and can be called from a thread that must
  // not stop.
  bool open(const std::string &resolvedName);
  void close();

  const std::string &sourceName() const;
  bool isReceiving() const;

  // Rises once per published frame. A consumer compares it rather than the
  // pixels: it is the cheapest possible "is there anything new".
  uint64_t frameCount() const;

  // The most recent frame; invalid before one arrives. RGBA8, from a pool --
  // holding it is what keeps its buffer out of circulation, so consumers keep
  // it only while they need it.
  PhVideoFrame acquireFrame() const;

  // Interleaved float audio received since the last call, at `channels`.
  // Returns the frames written. The receiver keeps a short backlog and drops
  // the oldest -- the network's clock is not ours, and a consumer that stops
  // asking must not grow memory without limit.
  int readAudio(float *out, int frames, int channels);
  int audioSampleRate() const;

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
};
