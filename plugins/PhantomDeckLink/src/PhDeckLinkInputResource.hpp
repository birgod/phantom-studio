#pragma once

#include <PhMediaResource.hpp>
#include <PhVideoFrame.hpp>
#include <memory>
#include <string>

// A DeckLink input as a project resource.
//
// The same two levels as the webcam and the NDI input: a media resource that
// owns the capture, and texture/graph consumers that reference it.
class PhDeckLinkInputResource : public PhMediaResource {
public:
  PhDeckLinkInputResource();
  ~PhDeckLinkInputResource() override;

  PhDeckLinkInputResource(const PhDeckLinkInputResource &) = delete;
  PhDeckLinkInputResource &operator=(const PhDeckLinkInputResource &) = delete;

  // Auto means the first card with an input.
  void setDeviceName(const std::string &name);
  std::string getDeviceName() const;
  std::string getDeviceOptions() const;
  // Compatibility name used by existing scripts/stubs.
  std::string getDeviceListStr() const;

  void setInputConnection(const std::string &connection);
  std::string getInputConnection() const;
  std::string getInputConnectionOptions() const;

  void setInputFormat(const std::string &format);
  std::string getInputFormat() const;
  std::string getInputFormatOptions() const;

  void setPixelFormat(const std::string &format);
  std::string getPixelFormat() const;
  std::string getPixelFormatOptions() const;

  bool isCapturing() const;
  // What the card locked onto, once it has ("1080i50" and so on).
  std::string getSignal() const;

  // Rises once per captured frame; consumers compare it rather than the pixels.
  uint64_t frameCount() const;
  PhVideoFrame acquireFrame() const;
  int readAudio(float *out, int frames, int channels);

  // The shared capture: one card, one signal, one stream of frames.
  std::shared_ptr<PhMediaSource> openSource() override;

  // A capture: a card has only "now", nothing to seek to.
  bool isPositioned() const override { return false; }

protected:
  void onEnable() override;
  void onDisable() override;

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
};
