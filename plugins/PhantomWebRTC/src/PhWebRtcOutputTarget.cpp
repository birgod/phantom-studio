#include "PhWebRtcOutputTarget.hpp"

#include <core/PhLog.hpp>
#include "PhWebRtcServer.hpp"

#include <algorithm>

namespace {
PhWebRtcBroadcast::Settings even(PhWebRtcBroadcast::Settings s) {
  // H.264 takes even sizes only.
  s.width = std::max(2, s.width & ~1);
  s.height = std::max(2, s.height & ~1);
  return s;
}
} // namespace

struct PhWebRtcOutputTarget::Impl {
  std::string streamName;
  uint16_t port = 0;
  PhWebRtcBroadcast::Settings settings;
  std::shared_ptr<PhWebRtcServer> server;
  std::shared_ptr<PhWebRtcBroadcast> broadcast;
};

PhWebRtcOutputTarget::PhWebRtcOutputTarget(std::string streamName,
                                           uint16_t port,
                                           PhWebRtcBroadcast::Settings settings)
    : PhReadbackOutputTarget("PhWebRtcSend", even(settings).width,
                             even(settings).height),
      _impl(std::make_unique<Impl>()) {
  _impl->streamName = streamName.empty() ? "phantom" : std::move(streamName);
  _impl->port = port;
  _impl->settings = even(std::move(settings));
}

PhWebRtcOutputTarget::~PhWebRtcOutputTarget() { close(); }

bool PhWebRtcOutputTarget::openOutput() {
  std::string error;
  _impl->server = PhWebRtcServer::acquire(_impl->port, &error);
  if (!_impl->server) {
    PH_LOG_ERROR("PhantomWebRTC: cannot serve '{}': {}", _impl->streamName,
                 error);
    return false;
  }
  _impl->broadcast = std::make_shared<PhWebRtcBroadcast>(_impl->settings);
  _impl->broadcast->setFrameRate(frameRate().toFps());
  _impl->server->publish(PhWebRtcServer::Kind::Whep, _impl->streamName,
                         _impl->broadcast);
  PH_LOG_INFO(
      "PhantomWebRTC: watch '{}' at http://localhost:{}{}", _impl->streamName,
      _impl->server->port(),
      PhWebRtcServer::path(PhWebRtcServer::Kind::Whep, _impl->streamName));
  return true;
}

void PhWebRtcOutputTarget::closeOutput() {
  if (_impl->server && _impl->broadcast)
    _impl->server->unpublish(PhWebRtcServer::Kind::Whep, _impl->streamName,
                             _impl->broadcast.get());
  if (_impl->broadcast)
    _impl->broadcast->close();
  _impl->broadcast.reset();
  _impl->server.reset();
}

void PhWebRtcOutputTarget::sendVideo(const uint8_t *rgba, int width, int) {
  // Read when the encoder opens, which is when the first viewer arrives.
  _impl->broadcast->setFrameRate(frameRate().toFps());
  _impl->broadcast->sendVideo(rgba, width * 4);
}

void PhWebRtcOutputTarget::sendAudio(const float *interleaved, int frames,
                                     int channels, int sampleRate) {
  _impl->broadcast->sendAudio(interleaved, frames, channels, sampleRate);
}

bool PhWebRtcOutputTarget::wanted() const {
  // Nobody watching: nothing is composited or read back at all.
  return _impl->broadcast && _impl->broadcast->viewerCount() > 0;
}

std::string PhWebRtcOutputTarget::describe() const {
  std::string desc = "WebRTC \"" + _impl->streamName + "\"";
  if (_impl->server && _impl->broadcast) {
    desc += " — http://localhost:" + std::to_string(_impl->server->port()) +
            PhWebRtcServer::path(PhWebRtcServer::Kind::Whep, _impl->streamName);
    const int viewers = _impl->broadcast->viewerCount();
    desc += viewers > 0 ? " — " + std::to_string(viewers) + " watching"
                        : " — nobody watching";
  }
  return desc;
}
