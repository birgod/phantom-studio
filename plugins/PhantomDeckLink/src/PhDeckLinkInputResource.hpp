#pragma once

#include <resource/device/PhDeviceResource.hpp>
#include <video/PhVideoFrame.hpp>

#include <memory>
#include <string>

class PhMediaSource;

// A DeckLink input as a project resource.
//
// The same two levels as the NDI input: a media resource that
// owns the capture, and texture/graph consumers that reference it.
class PhDeckLinkInputResource : public PhDeviceResource {
public:
  PhDeckLinkInputResource();
  ~PhDeckLinkInputResource() override;

  PhDeckLinkInputResource(const PhDeckLinkInputResource &) = delete;
  PhDeckLinkInputResource &operator=(const PhDeckLinkInputResource &) = delete;

  // Auto means the first card with an input.
  void setDeviceName(const std::string &name);
  std::string deviceName() const;
  std::string deviceOptions() const;
  // Compatibility name used by existing scripts/stubs.
  std::string deviceListStr() const;

  void setInputConnection(const std::string &connection);
  std::string inputConnection() const;
  std::string inputConnectionOptions() const;

  void setInputFormat(const std::string &format);
  std::string inputFormat() const;
  std::string inputFormatOptions() const;

  void setPixelFormat(const std::string &format);
  std::string pixelFormat() const;
  std::string pixelFormatOptions() const;

  bool isCapturing() const;
  // What the card locked onto, once it has ("1080i50" and so on).
  std::string signal() const;

  // Rises once per captured frame; consumers compare it rather than the pixels.
  uint64_t frameCount() const;
  PhVideoFrame acquireFrame() const;
  int readAudio(float *out, int frames, int channels);

  // The shared capture: one card, one signal, one stream of frames.
  std::shared_ptr<PhMediaSource> openSource();

protected:
  void onEnable() override;
  void onDisable() override;

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
};
