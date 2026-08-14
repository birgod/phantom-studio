#pragma once

#include "PhDeckLinkApi.hpp"
#include <PhVideoFrame.hpp>
#include <memory>

// One DeckLink input being captured: the capture core, not a resource.
//
// The same split as the webcam and the NDI receiver -- this owns the device and
// the callback, and the resource above decides whose lifecycle it follows.
class PhDeckLinkCapture {
public:
  PhDeckLinkCapture();
  ~PhDeckLinkCapture();

  PhDeckLinkCapture(const PhDeckLinkCapture &) = delete;
  PhDeckLinkCapture &operator=(const PhDeckLinkCapture &) = delete;

  // Start capturing from the named device (empty = the first with an input).
  // False when there is no such device.
  bool open(const std::string &deviceName);
  void close();
  bool isCapturing() const;

  const std::string &deviceName() const;
  // What the card says is arriving, once it has locked to a signal.
  std::string describeSignal() const;

  // Rises once per published frame: the cheapest "is there anything new".
  uint64_t frameCount() const;

  // The most recent frame; invalid before one arrives. BGRA8 -- the card's own
  // order, kept rather than swapped. From a pool, so holding it is what keeps
  // its buffer out of circulation.
  PhVideoFrame acquireFrame() const;

  // Interleaved float audio received since the last call.
  int readAudio(float *out, int frames, int channels);

  // Public because the card's callback object is a separate class that writes
  // into it. Nothing outside this plugin can name it anyway.
  struct Impl;

private:
  std::unique_ptr<Impl> _impl;
};

// Devices with an input interface, in driver order.
std::vector<PhDeckLinkDeviceInfo> phDeckLinkInputDevices();
