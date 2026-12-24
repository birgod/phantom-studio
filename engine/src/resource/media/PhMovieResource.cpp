#include "resource/media/PhMovieResource.hpp"

#include "asset/PhAssetMeta.hpp"
#include "codec/image/impl/PhGifReader.hpp"
#include "core/PhLog.hpp"
#include "core/PhObjectMeta.hpp"
#include "media/PhMediaPlayer.hpp"
#include "media/PhVideoReadingSettings.hpp"
#include "os/PhFilePath.hpp"
#include "reflection/PhReflection.hpp"
#include "render/PhPictureColorSpace.hpp"

#include <avbridge.h>

struct PhMovieResource::Impl {
  std::string sourcePath;
  bool hasVideo = false;
  bool hasAudio = false;
  int width = 0;
  int height = 0;
  double frameRate = 0.0;
  double duration = 0.0;

  PhVideoReadingSettings look{
      {"As the file says.", "The movie is as its file says."}};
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

void PhMovieResource::setColorSpace(const std::string &name) {
  if (_impl->look.setColorSpace(name))
    notifyPropertyChanged("colorSpace");
}

std::string PhMovieResource::colorSpace() const {
  return _impl->look.colorSpace();
}

bool PhMovieResource::hasColorSpace() const { return !colorSpace().empty(); }

std::string PhMovieResource::colorSpaceOptions() const {
  return phColorSpaceOptions("As the file says");
}

void PhMovieResource::setLevels(PhVideoLevels to) {
  if (_impl->look.setLevels(to))
    notifyPropertyChanged("levels");
}

PhVideoLevels PhMovieResource::levels() const { return _impl->look.levels(); }

PhDiagnostic PhMovieResource::status() const { return _impl->look.status(); }

void PhMovieResource::readColorSpace() {
  if (_impl->look.read())
    notifyPropertyChanged("status");
}
void PhMovieResource::onEdited() { readColorSpace(); }

void PhMovieResource::onLoad() {
  readColorSpace();
  if (_impl->sourcePath.empty())
    return;

  if (PhGifReader gif; gif.openFile(_impl->sourcePath)) {
    _impl->duration = gif.duration();
    _impl->hasVideo = true;
    _impl->hasAudio = false;
    _impl->width = gif.width();
    _impl->height = gif.height();
    _impl->frameRate = gif.pictureCount() / gif.duration();
    return;
  }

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

bool PhMovieResource::claimsFile(const std::string &path) {
  PhGifReader gif;
  return gif.openFile(path) && gif.pictureCount() > 1;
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
  // Before the first picture, which would else be shown as the file says it is.
  readColorSpace();
  // Bound by path rather than by a reference back here: the file is the whole
  // of what this asset contributes, and a player that outlives the reference
  // still knows what it is playing.
  auto player = std::make_shared<PhMediaPlayer>();
  player->setSourcePath(_impl->sourcePath);
  player->setReading(_impl->look.reading());
  return player;
}

PH_REGISTRATION {
  PhEnum<PhVideoLevels>("VideoLevels")
      .module("Media")
      .value("Auto", PhVideoLevels::Auto)
      .value("Video", PhVideoLevels::Video)
      .value("Full", PhVideoLevels::Full);

  PhType<PhMovieResource>("MovieResource")
      .module("Resource")
      .constructor<>()
      .base<PhMediaResource>()
      .typeMeta(PhMeta::Extensions, "mp4 mov mkv webm avi m4v gif")
      .typeMeta(PhMeta::ClaimsFile, "claimsFile")
      .typeMeta(PhMeta::AssetPreview, "video")
      .typeMeta(PhMeta::AssetIcon, "player-play")
      .typeMeta(PhMeta::AssetColor, "#4fc1ff")
      .staticMethod("claimsFile", &PhMovieResource::claimsFile)
      .meta(PhMeta::Internal)
      .meta(PhMeta::Description,
            "Whether the file at a path is a picture that moves.")
      .property("sourcePath", &PhMovieResource::sourcePath,
                &PhMovieResource::setSourcePath)
      .meta(PhMeta::Widget, "path")
      .meta(PhMeta::PathFilter,
            "Video (*.mp4 *.mov *.mkv *.webm *.avi *.m4v *.gif)")
      .property("colorSpace", &PhMovieResource::colorSpace,
                &PhMovieResource::setColorSpace)
      .meta(PhMeta::OptionsMethod, "colorSpaceOptions")
      .meta(PhMeta::NamesFromProvider, "color")
      .meta(PhMeta::Description,
            "What the numbers in the pictures are in, such as a camera's log "
            "(ARRI LogC, S-Log3, V-Log): they are turned into the light they "
            "stand for, as an HDR movie's are. Empty is what the file says of "
            "itself. Needs a plugin that manages colour (OpenColorIO).")
      .method("colorSpaceOptions", &PhMovieResource::colorSpaceOptions)
      .meta(PhMeta::ReadOnly)
      .readOnlyProperty("hasColorSpace", &PhMovieResource::hasColorSpace)
      .meta(PhMeta::EditorVisible, false)
      .meta(PhMeta::Transient)
      .readOnlyProperty("status", &PhMovieResource::status)
      .meta(PhMeta::EditorVisibleWhen, "hasColorSpace")
      .meta(PhMeta::Transient)
      .meta(PhMeta::Description, "Whether the colour space could be used.")
      .property("levels", &PhMovieResource::levels, &PhMovieResource::setLevels)
      .meta(PhMeta::Description,
            "Which codes the pictures use: Video has black on 16 and white on "
            "235 of 255, Full uses all of them. Auto is what the file "
            "says, which is often wrong for a camera's log: S-Log3 is Full "
            "even in a ProRes that says Video. Too much contrast, or blacks "
            "that are lost, mean Full.")
      .readOnlyProperty("duration", &PhMovieResource::duration)
      .readOnlyProperty("hasVideo", &PhMovieResource::hasVideo)
      .readOnlyProperty("hasAudio", &PhMovieResource::hasAudio)
      .readOnlyProperty("width", &PhMovieResource::width)
      .readOnlyProperty("height", &PhMovieResource::height)
      .readOnlyProperty("frameRate", &PhMovieResource::frameRate);
}
