#pragma once

#include <media/PhMediaSource.hpp>
#include <video/PhVideoFrame.hpp>
#include "PhDeckLinkApi.hpp"

#include <memory>

// One DeckLink input being captured: the capture core, not a resource.
//
// The same split as the webcam and the NDI receiver -- this owns the device and
// the callback, and the resource above decides whose lifecycle it follows.
class PhDeckLinkCapture : public PhMediaSource {
public:
  PhDeckLinkCapture();
  ~PhDeckLinkCapture();

  PhDeckLinkCapture(const PhDeckLinkCapture &) = delete;
  PhDeckLinkCapture &operator=(const PhDeckLinkCapture &) = delete;

  // Which device to capture from (empty = the first with an input). Set before
  // opening.
  void setDeviceName(const std::string &name);
  const std::string &deviceName() const;
  void setInputConnection(const std::string &connection);
  const std::string &inputConnection() const;
  void setInputFormat(const std::string &format);
  const std::string &inputFormat() const;
  void setPixelFormat(const std::string &format);
  const std::string &pixelFormat() const;

  bool open() override;
  void close() override;
  bool isOpen() const override { return isCapturing(); }
  bool isCapturing() const;
  // What the card says is arriving, once it has locked to a signal.
  std::string describeSignal() const;

  // Rises once per published frame: the cheapest "is there anything new".
  uint64_t frameCount() const override;

  // The most recent frame; invalid before one arrives. BGRA8 -- the card's own
  // order, kept rather than swapped -- or, for a YUV signal once
  // setAcceptCompressedVideo(true), UYVY as the card sent it. From a pool, so
  // holding it is what keeps its buffer out of circulation.
  PhVideoFrame acquireFrame() override;
  void setAcceptCompressedVideo(bool accept) override;

  // Interleaved float audio received since the last call.
  int readAudio(float *out, int frames, int channels) override;

  // Public because the card's callback object is a separate class that writes
  // into it. Nothing outside this plugin can name it anyway.
  struct Impl;

private:
  std::unique_ptr<Impl> _impl;
};

// Devices with an input interface, in driver order.
std::vector<PhDeckLinkDeviceInfo> phDeckLinkInputDevices();

// DeckLink's r210 rows are big-endian packed 2:10:10:10 RGB at video range.
// Capture publishes BGRA8 frames, so this conversion is kept here and exposed
// for a hardware-independent packing test.
bool phDeckLinkConvertR210ToBgra(const uint8_t *source, long sourceRowBytes,
                                 long width, long height, uint8_t *destination);
