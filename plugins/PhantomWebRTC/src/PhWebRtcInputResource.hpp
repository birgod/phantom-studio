#pragma once

#include <resource/device/PhDeviceResource.hpp>
#include <video/PhVideoFrame.hpp>

#include <memory>
#include <string>

class PhMediaSource;

// A WHIP endpoint as a project resource: publish to
// http://<this machine>:<port>/whip/<stream name> from OBS (WHIP output) or a
// browser (the page at that URL sends its camera), and the picture and sound
// arrive here as a media source.
//
// It listens only while something uses it, like every other live input.
class PhWebRtcInputResource : public PhDeviceResource {
public:
  PhWebRtcInputResource();
  ~PhWebRtcInputResource() override;

  PhWebRtcInputResource(const PhWebRtcInputResource &) = delete;
  PhWebRtcInputResource &operator=(const PhWebRtcInputResource &) = delete;

  // Empty means the asset's own name.
  void setStreamName(const std::string &name);
  std::string getStreamName() const;

  void setPort(int port);
  int getPort() const;

  void setIceServers(const std::string &servers);
  std::string getIceServers() const;

  std::string getUrl() const;

  bool isReceiving() const;
  uint64_t frameCount() const;
  PhVideoFrame acquireFrame() const;
  int readAudio(float *out, int frames, int channels);

  std::shared_ptr<PhMediaSource> openSource();

protected:
  void onEnable() override;
  void onDisable() override;

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
};
