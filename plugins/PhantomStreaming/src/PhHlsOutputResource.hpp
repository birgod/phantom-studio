#pragma once

#include <math/PhVector.hpp>
#include <resource/output/PhOutputResource.hpp>

#include <string>

// A canvas served as low-latency HLS, as a project resource.
//
// Play http://<this machine>:<port>/hls/<stream name>/index.m3u8 in Safari,
// hls.js, VLC or ffplay -- or open http://<machine>:<port>/hls/<name>/ for a
// page that plays it.
class PhHlsOutputResource : public PhOutputResource {
public:
  PhHlsOutputResource();
  ~PhHlsOutputResource() override;

  std::unique_ptr<PhOutputTarget>
  createTarget(const PhOutputBinding &binding) override;

  PhVector2i defaultResolution() const override { return _resolution; }

  void setStreamName(const std::string &name); // empty = the asset's name
  std::string getStreamName() const;
  void setResolution(const PhVector2i &resolution);
  PhVector2i getResolution() const { return _resolution; }
  void setBitrate(int kbps);
  int getBitrate() const { return _bitrateKbps; }
  void setPort(int port);
  int getPort() const { return _port; }
  // Seconds; the encoder puts a keyframe at each.
  void setSegmentDuration(double seconds);
  double getSegmentDuration() const { return _segmentDuration; }
  // Seconds; how far behind live an LL-HLS player can sit is about three.
  void setPartDuration(double seconds);
  double getPartDuration() const { return _partDuration; }

  std::string getUrl() const;

private:
  std::string _streamName;
  PhVector2i _resolution{1280, 720};
  int _bitrateKbps = 4000;
  int _port = 8888;
  double _segmentDuration = 2.0;
  double _partDuration = 0.334;
};
