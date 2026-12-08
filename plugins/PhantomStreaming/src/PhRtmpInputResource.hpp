#pragma once

#include <resource/device/PhDeviceResource.hpp>
#include <video/PhVideoFrame.hpp>

#include <memory>
#include <string>

class PhMediaSource;

// An RTMP input as a project resource: point OBS (Settings > Stream > Custom)
// at rtmp://<this machine>:<port>/live with the stream name as the key, and
// the picture and sound arrive here as a media source. Listens only while
// something uses it.
class PhRtmpInputResource : public PhDeviceResource {
public:
  PhRtmpInputResource();
  ~PhRtmpInputResource() override;

  PhRtmpInputResource(const PhRtmpInputResource &) = delete;
  PhRtmpInputResource &operator=(const PhRtmpInputResource &) = delete;

  void setStreamName(
      const std::string &name); // the stream key; empty = the asset's name
  std::string getStreamName() const;
  void setPort(int port);
  int getPort() const;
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
