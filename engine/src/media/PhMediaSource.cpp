#include "PhMediaSource.hpp"
#include "PhLogger.hpp"
#include "PhReflection.hpp"
#include <avbridge.h>

struct PhMediaSource::Impl {
  std::string sourcePath;
  bool hasVideo = false;
  bool hasAudio = false;
  int width = 0;
  int height = 0;
  double frameRate = 0.0;
  double duration = 0.0;
};

PhMediaSource::PhMediaSource() : _impl(std::make_unique<Impl>()) {}

PhMediaSource::~PhMediaSource() = default;

void PhMediaSource::setSourcePath(const std::string &path) {
  _impl->sourcePath = path;
}

const std::string &PhMediaSource::getSourcePath() const {
  return _impl->sourcePath;
}

bool PhMediaSource::loadSource(const std::string &path) {
  setSourcePath(path);
  return true;
}

void PhMediaSource::onLoad() {
  if (_impl->sourcePath.empty())
    return;

  avb_media_probe probe{};
  if (avb_probe_media(_impl->sourcePath.c_str(), nullptr, &probe) != AVB_OK) {
    PH_LOG_WARN("PhMediaSource: probe failed for '{}': {}", _impl->sourcePath,
                probe.error);
    return;
  }

  _impl->duration = probe.duration_sec;
  _impl->hasVideo = probe.video.available != 0;
  _impl->hasAudio = probe.audio.available != 0;
  _impl->width = probe.video.width;
  _impl->height = probe.video.height;
  _impl->frameRate = probe.video.frame_rate;
}

bool PhMediaSource::hasVideo() const { return _impl->hasVideo; }
bool PhMediaSource::hasAudio() const { return _impl->hasAudio; }
int PhMediaSource::width() const { return _impl->width; }
int PhMediaSource::height() const { return _impl->height; }
double PhMediaSource::frameRate() const { return _impl->frameRate; }
double PhMediaSource::duration() const { return _impl->duration; }

PH_REGISTRATION {
  PhType<PhMediaSource>("PhMediaSource")
      .constructor<>()
      .base_class<PhResource>()
      .type_meta("extensions", "mp4 mov mkv webm avi m4v")
      .property("sourcePath", &PhMediaSource::getSourcePath,
                &PhMediaSource::setSourcePath)
      .property_meta("widget", "path")
      .property_meta("pathFilter", "Video (*.mp4 *.mov *.mkv *.webm *.avi *.m4v)")
      .readonly_property("duration", &PhMediaSource::duration)
      .readonly_property("hasVideo", &PhMediaSource::hasVideo)
      .readonly_property("hasAudio", &PhMediaSource::hasAudio)
      .readonly_property("width", &PhMediaSource::width)
      .readonly_property("height", &PhMediaSource::height)
      .readonly_property("frameRate", &PhMediaSource::frameRate);
}
