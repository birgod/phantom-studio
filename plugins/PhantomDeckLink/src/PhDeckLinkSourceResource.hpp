#pragma once

#include <PhResource.hpp>
#include <PhVideoFrame.hpp>
#include <memory>
#include <string>

// A DeckLink input as a project resource.
//
// The same two levels as the webcam and the NDI source: a media resource that
// owns the capture, and texture/graph consumers that reference it.
class PhDeckLinkSourceResource : public PhResource {
public:
  PhDeckLinkSourceResource();
  ~PhDeckLinkSourceResource() override;

  PhDeckLinkSourceResource(const PhDeckLinkSourceResource &) = delete;
  PhDeckLinkSourceResource &
  operator=(const PhDeckLinkSourceResource &) = delete;

  // Empty means the first card with an input.
  void setDeviceName(const std::string &name);
  std::string getDeviceName() const;

  // Cards on this machine, for the property panel's dropdown.
  std::string getDeviceListStr() const;

  bool isCapturing() const;
  // What the card locked onto, once it has ("1080i50" and so on).
  std::string getSignal() const;

  // Rises once per captured frame; consumers compare it rather than the pixels.
  uint64_t frameCount() const;
  PhVideoFrame acquireFrame() const;
  int readAudio(float *out, int frames, int channels);

protected:
  void onEnable() override;
  void onDisable() override;

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
};
