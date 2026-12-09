#pragma once

#include "PhEncodedOutputTarget.hpp"
#include "PhHlsEncoder.hpp"
#include "PhHlsStream.hpp"

#include <memory>
#include <string>

class PhHlsServer;

// One HLS stream: the canvas, encoded and cut into LL-HLS segments.
class PhHlsOutputTarget : public PhEncodedOutputTarget {
public:
  PhHlsOutputTarget(std::string streamName, uint16_t port,
                    PhHlsEncoder::Settings encoder,
                    PhHlsStream::Settings stream);
  ~PhHlsOutputTarget() override;

  std::string describe() const override;

protected:
  bool openSink(std::string &error) override;
  PhCanvasEncoder::Sink &sink() override { return *_sink; }
  void closeSink() override;
  // HEVC Main 10 in fMP4, with VIDEO-RANGE in the multivariant playlist.
  bool protocolCarriesHdr() const override { return true; }

private:
  std::string _streamName;
  uint16_t _port = 0;
  PhHlsStream::Settings _streamSettings;
  std::shared_ptr<PhHlsServer> _server;
  std::shared_ptr<PhHlsStream> _stream;
  std::unique_ptr<PhHlsSink> _sink;
};
