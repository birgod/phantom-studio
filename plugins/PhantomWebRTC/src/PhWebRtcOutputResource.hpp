#pragma once

#include <math/PhVector.hpp>
#include <resource/output/PhOutputResource.hpp>

#include <string>

// A canvas offered to browsers over WHEP, as a project resource.
//
// Watch it at http://<this machine>:<port>/whep/<stream name> -- the page
// there plays it, and any WHEP player (OBS, ffplay with a WHEP build, a
// custom page) can use the same URL.
class PhWebRtcOutputResource : public PhOutputResource {
public:
  PhWebRtcOutputResource();
  ~PhWebRtcOutputResource() override;

  std::unique_ptr<PhOutputTarget>
  createTarget(const PhOutputBinding &binding) override;

  PhVector2i defaultResolution() const override { return _resolution; }

  // The URL path's name. Empty means the asset's own name.
  void setStreamName(const std::string &name);
  std::string getStreamName() const;

  void setResolution(const PhVector2i &resolution);
  PhVector2i getResolution() const { return _resolution; }

  // Kbit/s the encoder starts at; congestion feedback only lowers it.
  void setBitrate(int kbps);
  int getBitrate() const { return _bitrateKbps; }

  void setPort(int port);
  int getPort() const { return _port; }

  // STUN/TURN servers, comma separated ("stun:stun.l.google.com:19302").
  // None are needed when the viewers are on the same network.
  void setIceServers(const std::string &servers);
  std::string getIceServers() const { return _iceServers; }

  std::string getUrl() const;

private:
  std::string _streamName;
  PhVector2i _resolution{1280, 720};
  int _bitrateKbps = 4000;
  int _port = 8889;
  std::string _iceServers;
};
