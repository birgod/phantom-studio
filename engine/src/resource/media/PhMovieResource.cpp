#include "resource/media/PhMovieResource.hpp"

#include "asset/PhAssetMeta.hpp"
#include "core/PhLog.hpp"
#include "core/PhObjectMeta.hpp"
#include "media/PhMediaPlayer.hpp"
#include "media/PhMovieReading.hpp"
#include "os/PhFilePath.hpp"
#include "reflection/PhReflection.hpp"
#include "render/PhPictureColorSpace.hpp"

#include <format>
#include <mutex>
#include <utility>

#include <avbridge.h>

struct PhMovieResource::Impl {
  std::string sourcePath;
  bool hasVideo = false;
  bool hasAudio = false;
  int width = 0;
  int height = 0;
  double frameRate = 0.0;
  double duration = 0.0;

  mutable std::mutex colorMutex; // of the two below
  std::string colorSpace;
  PhVideoLevels levels = PhVideoLevels::FromFile;
  // What they come to, for whoever is playing it. The colour space is worked
  // out under readMutex, and again only when it or who manages colour is
  // another.
  const std::shared_ptr<PhMovieReading> reading =
      std::make_shared<PhMovieReading>();
  std::mutex readMutex;
  std::string readColorSpace;
  PhColorManagement readManagement;
  PhStatus status;
};

PhMovieResource::PhMovieResource() : _impl(std::make_unique<Impl>()) {
  _impl->status.setOwner(this);
  _impl->status.info("As the file says.");
}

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
  {
    const std::lock_guard lock(_impl->colorMutex);
    if (_impl->colorSpace == name)
      return;
    _impl->colorSpace = name;
  }
  notifyPropertyChanged("colorSpace");
}

std::string PhMovieResource::colorSpace() const {
  const std::lock_guard lock(_impl->colorMutex);
  return _impl->colorSpace;
}

bool PhMovieResource::hasColorSpace() const { return !colorSpace().empty(); }

std::string PhMovieResource::colorSpaceOptions() const {
  return phColorSpaceOptions("As the file says");
}

void PhMovieResource::setLevels(PhVideoLevels to) {
  {
    const std::lock_guard lock(_impl->colorMutex);
    if (_impl->levels == to)
      return;
    _impl->levels = to;
  }
  {
    // One of two at a time, so that neither puts back what the other changed.
    const std::lock_guard lock(_impl->readMutex);
    PhMovieReading::Choice choice = _impl->reading->get();
    choice.levels = levels();
    _impl->reading->set(std::move(choice));
  }
  notifyPropertyChanged("levels");
}

PhVideoLevels PhMovieResource::levels() const {
  const std::lock_guard lock(_impl->colorMutex);
  return _impl->levels;
}

PhDiagnostic PhMovieResource::status() const { return _impl->status.get(); }

void PhMovieResource::readColorSpace() {
  const std::lock_guard lock(_impl->readMutex);
  const std::string space = colorSpace();
  if (space == _impl->readColorSpace &&
      (space.empty() || _impl->readManagement == phColorManagement()))
    return;
  PhLightCurveRead read = phReadLightCurve(space);
  _impl->readColorSpace = space;
  _impl->readManagement = std::move(read.management);
  PhMovieReading::Choice choice = _impl->reading->get();
  choice.light = std::move(read.curve);
  if (space.empty())
    _impl->status.info("As the file says.");
  else if (choice.light)
    _impl->status.ok(
        std::format("From {}, by {}.", space, _impl->readManagement.provider));
  else
    _impl->status.warning(read.problem + " The movie is as its file says.");
  _impl->reading->set(std::move(choice));
}

void PhMovieResource::onEdited() { readColorSpace(); }

void PhMovieResource::onLoad() {
  readColorSpace();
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
  // Before the first picture, which would else be shown as the file says it is.
  readColorSpace();
  // Bound by path rather than by a reference back here: the file is the whole
  // of what this asset contributes, and a player that outlives the reference
  // still knows what it is playing.
  auto player = std::make_shared<PhMediaPlayer>();
  player->setSourcePath(_impl->sourcePath);
  player->setReading(_impl->reading);
  return player;
}

PH_REGISTRATION {
  PhEnum<PhVideoLevels>("VideoLevels")
      .module("Media")
      .value("FromFile", PhVideoLevels::FromFile)
      .value("Video", PhVideoLevels::Video)
      .value("Full", PhVideoLevels::Full);

  PhType<PhMovieResource>("MovieResource")
      .module("Resource")
      .constructor<>()
      .base<PhMediaResource>()
      .typeMeta(PhMeta::Extensions, "mp4 mov mkv webm avi m4v")
      .typeMeta(PhMeta::AssetPreview, "video")
      .typeMeta(PhMeta::AssetIcon, "player-play")
      .typeMeta(PhMeta::AssetColor, "#4fc1ff")
      .property("sourcePath", &PhMovieResource::sourcePath,
                &PhMovieResource::setSourcePath)
      .meta(PhMeta::Widget, "path")
      .meta(PhMeta::PathFilter, "Video (*.mp4 *.mov *.mkv *.webm *.avi *.m4v)")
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
            "235 of 255, Full uses all of them. FromFile is what the file "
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
