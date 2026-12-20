#include "resource/media/PhMovieResource.hpp"

#include "asset/PhAssetMeta.hpp"
#include "core/PhLog.hpp"
#include "media/PhMediaPlayer.hpp"
#include "os/PhFilePath.hpp"
#include "reflection/PhReflection.hpp"

#include <avbridge.h>

struct PhMovieResource::Impl {
  std::string sourcePath;
  bool hasVideo = false;
  bool hasAudio = false;
  int width = 0;
  int height = 0;
  double frameRate = 0.0;
  double duration = 0.0;
};

PhMovieResource::PhMovieResource() : _impl(std::make_unique<Impl>()) {}

PhMovieResource::~PhMovieResource() = default;

void PhMovieResource::setSourcePath(const std::string &path) {
  _impl->sourcePath = PhFilePath::shorten(path);
}

const std::string &PhMovieResource::sourcePath() const {
  return _impl->sourcePath;
}

bool PhMovieResource::loadSource(const std::string &path) {
  setSourcePath(path);
  return true;
}

void PhMovieResource::sourceMoved(const std::string &newPath) {
  setSourcePath(newPath);
}

void PhMovieResource::onLoad() {
  if (_impl->sourcePath.empty())
    return;

  const std::string resolved = PhFilePath::resolveString(_impl->sourcePath);
  avb_media_probe probe{};
  if (avb_probe_media(resolved.c_str(), nullptr, &probe) != AVB_OK) {
    PH_LOG_WARN("PhMovieResource: probe failed for '{}': {}", _impl->sourcePath,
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

bool PhMovieResource::hasVideo() const { return _impl->hasVideo; }
bool PhMovieResource::hasAudio() const { return _impl->hasAudio; }
int PhMovieResource::width() const { return _impl->width; }
int PhMovieResource::height() const { return _impl->height; }
double PhMovieResource::frameRate() const { return _impl->frameRate; }
double PhMovieResource::duration() const { return _impl->duration; }

std::shared_ptr<PhMediaSource> PhMovieResource::openSource() {
  if (_impl->sourcePath.empty())
    return nullptr;
  // Bound by path rather than by a reference back here: the file is the whole
  // of what this asset contributes, and a player that outlives the reference
  // still knows what it is playing.
  auto player = std::make_shared<PhMediaPlayer>();
  player->setSourcePath(_impl->sourcePath);
  return player;
}

PH_REGISTRATION {
  PhType<PhMovieResource>("MovieResource")
      .module("Resource")
      .constructor<>()
      .base_class<PhMediaResource>()
      .type_meta(PhMeta::Extensions, "mp4 mov mkv webm avi m4v")
      .type_meta(PhMeta::AssetPreview, "video")
      .type_meta(PhMeta::AssetIcon, "player-play")
      .type_meta(PhMeta::AssetColor, "#4fc1ff")
      .property("sourcePath", &PhMovieResource::sourcePath,
                &PhMovieResource::setSourcePath)
      .meta(PhMeta::Widget, "path")
      .meta(PhMeta::PathFilter, "Video (*.mp4 *.mov *.mkv *.webm *.avi *.m4v)")
      .readonly_property("duration", &PhMovieResource::duration)
      .readonly_property("hasVideo", &PhMovieResource::hasVideo)
      .readonly_property("hasAudio", &PhMovieResource::hasAudio)
      .readonly_property("width", &PhMovieResource::width)
      .readonly_property("height", &PhMovieResource::height)
      .readonly_property("frameRate", &PhMovieResource::frameRate);
}
