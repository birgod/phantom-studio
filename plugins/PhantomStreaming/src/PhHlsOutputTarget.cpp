#include "PhHlsOutputTarget.hpp"

#include <core/PhLog.hpp>
#include "PhHlsServer.hpp"

PhHlsOutputTarget::PhHlsOutputTarget(std::string streamName, uint16_t port,
                                     PhHlsEncoder::Settings encoder,
                                     PhHlsStream::Settings stream)
    : PhEncodedOutputTarget(PhHlsEncoder::canvasSettings(encoder)),
      _streamName(streamName.empty() ? "phantom" : std::move(streamName)),
      _port(port), _streamSettings(stream) {
  if (_streamSettings.bandwidth <= 0)
    _streamSettings.bandwidth = encoder.bitrate + encoder.audioBitrate;
}

PhHlsOutputTarget::~PhHlsOutputTarget() { close(); }

bool PhHlsOutputTarget::openSink(std::string &error) {
  _server = PhHlsServer::acquire(_port, &error);
  if (!_server) {
    error = "cannot serve '" + _streamName + "': " + error;
    return false;
  }
  _stream = std::make_shared<PhHlsStream>(_streamSettings);
  _sink = std::make_unique<PhHlsSink>(_stream);
  _server->publish(_streamName, _stream);
  PH_LOG_INFO("PhantomStreaming: '{}' at http://localhost:{}{}main.m3u8 ({})",
              _streamName, _server->port(), PhHlsServer::path(_streamName),
              settings().color.isHdr() ? "HDR, HEVC Main 10" : "SDR, H.264");
  return true;
}

void PhHlsOutputTarget::closeSink() {
  if (_server && _stream)
    _server->unpublish(_streamName, _stream.get());
  // Requests blocked on a part that will never come go now.
  if (_stream)
    _stream->abort();
  _sink.reset();
  _stream.reset();
  _server.reset();
}

std::string PhHlsOutputTarget::describe() const {
  std::string desc = "HLS \"" + _streamName + "\"";
  if (_server)
    desc += " — http://localhost:" + std::to_string(_server->port()) +
            PhHlsServer::path(_streamName) + "main.m3u8";
  return desc;
}
