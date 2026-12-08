#pragma once

#include <math/PhVector.hpp>
#include <resource/output/PhOutputResource.hpp>
#include "PhEncodedOutputTarget.hpp"
#include "PhRtmpPublisher.hpp"

#include <memory>
#include <string>

// Publishes a canvas to an RTMP server: YouTube
// (rtmp://a.rtmp.youtube.com/live2
// + stream key), Twitch, a media server, another machine's RTMP input.
class PhRtmpOutputTarget : public PhEncodedOutputTarget {
public:
  PhRtmpOutputTarget(PhRtmpPublisher::Destination destination,
                     PhCanvasEncoder::Settings settings);
  ~PhRtmpOutputTarget() override;
  std::string describe() const override;

protected:
  bool openSink(std::string &error) override;
  PhCanvasEncoder::Sink &sink() override { return *_publisher; }
  void closeSink() override;

private:
  PhRtmpPublisher::Destination _destination;
  std::unique_ptr<PhRtmpPublisher> _publisher;
};

class PhRtmpOutputResource : public PhOutputResource {
public:
  PhRtmpOutputResource();
  ~PhRtmpOutputResource() override;

  std::unique_ptr<PhOutputTarget>
  createTarget(const PhOutputBinding &binding) override;
  PhVector2i defaultResolution() const override { return _resolution; }

  // rtmp://host[:port]/app, or with the stream key as its last segment.
  void setUrl(const std::string &url);
  std::string getUrl() const { return _url; }
  // Kept apart from the URL so the URL can be shown without the secret.
  void setStreamKey(const std::string &key);
  std::string getStreamKey() const { return _streamKey; }
  void setResolution(const PhVector2i &resolution);
  PhVector2i getResolution() const { return _resolution; }
  void setBitrate(int kbps);
  int getBitrate() const { return _bitrateKbps; }
  // Seconds; YouTube and Twitch ask for two.
  void setKeyframeInterval(double seconds);
  double getKeyframeInterval() const { return _keyframeInterval; }

private:
  std::string _url = "rtmp://localhost:1935/live";
  std::string _streamKey;
  PhVector2i _resolution{1280, 720};
  int _bitrateKbps = 4500;
  double _keyframeInterval = 2.0;
};
