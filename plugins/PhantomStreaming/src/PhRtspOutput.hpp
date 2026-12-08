#pragma once

#include <math/PhVector.hpp>
#include <resource/output/PhOutputResource.hpp>
#include "PhEncodedOutputTarget.hpp"
#include "PhRtspStream.hpp"

#include <memory>
#include <string>

class PhRtspServer;

// A canvas served over RTSP: rtsp://<this machine>:<port>/<stream name>, for
// VLC, ffplay, recorders and video walls.
class PhRtspOutputTarget : public PhEncodedOutputTarget {
public:
  PhRtspOutputTarget(std::string streamName, uint16_t port,
                     PhCanvasEncoder::Settings settings);
  ~PhRtspOutputTarget() override;
  std::string describe() const override;

protected:
  bool openSink(std::string &error) override;
  PhCanvasEncoder::Sink &sink() override { return *_stream; }
  void closeSink() override;

private:
  std::string _streamName;
  uint16_t _port = 0;
  std::shared_ptr<PhRtspServer> _server;
  std::shared_ptr<PhRtspStream> _stream;
};

class PhRtspOutputResource : public PhOutputResource {
public:
  PhRtspOutputResource();
  ~PhRtspOutputResource() override;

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
  std::string getUrl() const;

private:
  std::string _streamName;
  PhVector2i _resolution{1280, 720};
  int _bitrateKbps = 4000;
  int _port = 8554;
};
