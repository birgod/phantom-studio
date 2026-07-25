#include "PhMediaSourceResource.hpp"
#include "PhFilePath.hpp"
#include "PhLog.hpp"
#include "PhReflection.hpp"
#include <avbridge.h>

struct PhMediaSourceResource::Impl {
  std::string sourcePath;
  bool hasVideo = false;
  bool hasAudio = false;
  int width = 0;
  int height = 0;
  double frameRate = 0.0;
  double duration = 0.0;
};

PhMediaSourceResource::PhMediaSourceResource()
    : _impl(std::make_unique<Impl>()) {}

PhMediaSourceResource::~PhMediaSourceResource() = default;

void PhMediaSourceResource::setSourcePath(const std::string &path) {
  _impl->sourcePath = PhFilePath::shorten(path);
}

const std::string &PhMediaSourceResource::getSourcePath() const {
  return _impl->sourcePath;
}

bool PhMediaSourceResource::loadSource(const std::string &path) {
  setSourcePath(path);
  return true;
}

void PhMediaSourceResource::onLoad() {
  if (_impl->sourcePath.empty())
    return;

  const std::string resolved = PhFilePath::resolveString(_impl->sourcePath);
  avb_media_probe probe{};
  if (avb_probe_media(resolved.c_str(), nullptr, &probe) != AVB_OK) {
    PH_LOG_WARN("PhMediaSourceResource: probe failed for '{}': {}",
                _impl->sourcePath, probe.error);
    return;
  }

  _impl->duration = probe.duration_sec;
  _impl->hasVideo = probe.video.available != 0;
  _impl->hasAudio = probe.audio.available != 0;
  _impl->width = probe.video.width;
  _impl->height = probe.video.height;
  _impl->frameRate = probe.video.frame_rate;
}

bool PhMediaSourceResource::hasVideo() const { return _impl->hasVideo; }
bool PhMediaSourceResource::hasAudio() const { return _impl->hasAudio; }
int PhMediaSourceResource::width() const { return _impl->width; }
int PhMediaSourceResource::height() const { return _impl->height; }
double PhMediaSourceResource::frameRate() const { return _impl->frameRate; }
double PhMediaSourceResource::duration() const { return _impl->duration; }

PH_REGISTRATION {
  PhType<PhMediaSourceResource>("PhMediaSourceResource")
      .module("Phantom.Resource")
      .constructor<>()
      .base_class<PhResource>()
      .type_meta(PhMeta::Extensions, "mp4 mov mkv webm avi m4v")
      .type_meta(PhMeta::AssetKind, "media")
      .type_meta(PhMeta::AssetPreview, "video")
      .type_meta(PhMeta::AssetIcon, "player-play")
      .type_meta(PhMeta::AssetColor, "#4fc1ff")
      .property("sourcePath", &PhMediaSourceResource::getSourcePath,
                &PhMediaSourceResource::setSourcePath)
      .property_meta(PhMeta::Widget, "path")
      .property_meta(PhMeta::PathFilter,
                     "Video (*.mp4 *.mov *.mkv *.webm *.avi *.m4v)")
      .readonly_property("duration", &PhMediaSourceResource::duration)
      .readonly_property("hasVideo", &PhMediaSourceResource::hasVideo)
      .readonly_property("hasAudio", &PhMediaSourceResource::hasAudio)
      .readonly_property("width", &PhMediaSourceResource::width)
      .readonly_property("height", &PhMediaSourceResource::height)
      .readonly_property("frameRate", &PhMediaSourceResource::frameRate);
}
