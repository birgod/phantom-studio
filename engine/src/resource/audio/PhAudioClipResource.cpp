#include "resource/audio/PhAudioClipResource.hpp"

#include "PhEngine.hpp"
#include "asset/PhAssetMeta.hpp"
#include "audio/PhAudioClip.hpp"
#include "audio/PhResample.hpp"
#include "audio/device/PhAudioServer.hpp"
#include "codec/PhCodecs.hpp"
#include "core/PhSnapshot.hpp"
#include "media/PhMediaDecoder.hpp"
#include "os/PhFile.hpp"
#include "os/PhFilePath.hpp"
#include "reflection/PhReflection.hpp"

#include <atomic>
#include <mutex>
#include <string_view>
#include <vector>

namespace {
// A format an audio codec reads is read by the engine itself: sample-exact, and
// with no media backend. Kept at the file's width (the voice maps channels) but
// brought to the mixer's rate, which the voice does not convert.
std::shared_ptr<PhAudioClip> decodeWithCodec(const std::string &path,
                                             int sampleRate) {
  const size_t dot = path.find_last_of("./\\");
  const std::string_view extension =
      dot != std::string::npos && path[dot] == '.'
          ? std::string_view(path).substr(dot + 1)
          : std::string_view();
  if (!PhAudioCodecFor(nullptr, 0, extension))
    return nullptr;
  PhFile file(path);
  if (!file.open(PhFile::ReadOnly))
    return nullptr;
  const std::vector<uint8_t> bytes = file.readAllBytes();
  PhAudioDecodeResult decoded;
  // One the codec cannot read (ADPCM in a WAV) may still be the backend's.
  if (!PhDecodeAudio(bytes.data(), bytes.size(), decoded, extension))
    return nullptr;
  auto pcm = std::make_shared<std::vector<float>>(
      decoded.sampleRate == sampleRate
          ? std::move(decoded.samples)
          : phResample(decoded.samples.data(), decoded.frameCount(),
                       decoded.channels, decoded.sampleRate, sampleRate));
  return std::make_shared<PhAudioClip>(std::move(pcm), decoded.channels,
                                       sampleRate);
}
} // namespace

struct PhAudioClipResource::Impl {
  // Written on the engine's thread; a loading thread reads a copy.
  mutable std::mutex pathMutex;
  std::string sourcePath;
  PhSnapshot<PhAudioClip> clip{std::make_shared<const PhAudioClip>()};
  // The clip is the file's, as decoded: it can be let go and decoded again.
  std::atomic<bool> clipFromSource{false};

  std::string path() const {
    std::lock_guard lock(pathMutex);
    return sourcePath;
  }
};

PhAudioClipResource::PhAudioClipResource() : _impl(std::make_unique<Impl>()) {}

PhAudioClipResource::~PhAudioClipResource() = default;

void PhAudioClipResource::setSourcePath(const std::string &path) {
  const std::string shortened = PhFilePath::shorten(path);
  {
    std::lock_guard lock(_impl->pathMutex);
    if (_impl->sourcePath == shortened)
      return;
    _impl->sourcePath = shortened;
  }
  // What plays keeps the clip it has until the new file is decoded.
  edited();
}

const std::string &PhAudioClipResource::sourcePath() const {
  return _impl->sourcePath;
}

bool PhAudioClipResource::loadSource(const std::string &path) {
  setSourcePath(path);
  return true;
}

bool PhAudioClipResource::loadsInBackground() const {
  return !_impl->path().empty();
}

void PhAudioClipResource::setClip(std::shared_ptr<const PhAudioClip> clip) {
  publishClip(std::move(clip), false);
}

void PhAudioClipResource::publishClip(std::shared_ptr<const PhAudioClip> clip,
                                      bool fromSource) {
  if (!clip)
    clip = std::make_shared<const PhAudioClip>();
  _impl->clip.set(std::move(clip));
  _impl->clipFromSource = fromSource;
  notifyPropertyChanged("duration");
  // Set from outside a load (code, a test): those playing it are told here.
  // A load tells them as it becomes Ready.
  if (loadStatus() == PhResourceStatus::Ready) {
    incrementVersion();
    changed().notify({PhResourceStatus::Ready, version()});
  }
}

std::shared_ptr<const PhAudioClip> PhAudioClipResource::clip() const {
  return _impl->clip.get();
}

void PhAudioClipResource::onLoad() {
  const std::string path = _impl->path();
  if (path.empty())
    return;

  // Decode at the mixer's format so the voice can be pulled without
  // resampling. With no server -- a headless tool just reading a file -- the
  // defaults stand in.
  auto *server = PhEngine::instance().findSubsystem<PhAudioServer>();
  const PhAudioFormat format = server ? server->format() : PhAudioFormat{};

  if (auto clip = decodeWithCodec(path, format.sampleRate)) {
    publishClip(std::move(clip), true);
    return;
  }

  PhMediaDecoder decoder;
  if (!decoder.open(path, /*video*/ false, /*audio*/ true, format.sampleRate,
                    format.channels))
    return;
  if (!decoder.info().hasAudio)
    return;

  auto pcm = std::make_shared<std::vector<float>>();
  const int channels = format.channels;
  const int chunkFrames = 4096;
  std::vector<float> chunk(static_cast<size_t>(chunkFrames) * channels);
  for (;;) {
    int frames = decoder.readAudio(chunk.data(), chunkFrames);
    if (frames <= 0)
      break;
    pcm->insert(pcm->end(), chunk.begin(),
                chunk.begin() + static_cast<size_t>(frames) * channels);
  }

  publishClip(std::make_shared<PhAudioClip>(std::move(pcm), channels,
                                            format.sampleRate),
              true);
}

size_t PhAudioClipResource::contentBytes() const {
  const auto clip = _impl->clip.get();
  return clip->samples() ? clip->samples()->size() * sizeof(float) : 0;
}

bool PhAudioClipResource::canReleaseContent() const {
  return _impl->clipFromSource && !_impl->path().empty();
}

void PhAudioClipResource::onUnload() {
  _impl->clip.set(std::make_shared<const PhAudioClip>());
  _impl->clipFromSource = false;
}

// The clip that plays is replaced once the new one is decoded, not dropped
// first: no gap of silence.
void PhAudioClipResource::onReload() { onLoad(); }
void PhAudioClipResource::onEdited() { onLoad(); }

int PhAudioClipResource::frameCount() const {
  return _impl->clip.get()->frameCount();
}

int PhAudioClipResource::channels() const {
  return _impl->clip.get()->channels();
}

int PhAudioClipResource::sampleRate() const {
  return _impl->clip.get()->sampleRate();
}

double PhAudioClipResource::duration() const {
  return _impl->clip.get()->duration();
}

PH_REGISTRATION {
  PhType<PhAudioClipResource>("AudioClipResource")
      .module("Resource")
      .typeMeta(PhMeta::Category, "Media")
      .constructor<>()
      .base<PhResource>()
      // Empty, it is there to be recorded to.
      .typeMeta(PhMeta::Creatable)
      // What the media backend opens, plus whatever the audio codecs read.
      .typeMeta(PhMeta::Extensions, "mp3 ogg flac aac m4a")
      .typeMeta(PhMeta::CodecExtensions, "AudioCodecInterface")
      .typeMeta(PhMeta::AssetPreview, "audio")
      .property("sourcePath", &PhAudioClipResource::sourcePath,
                &PhAudioClipResource::setSourcePath)
      .meta(PhMeta::Widget, "path")
      .meta(PhMeta::PathFilter, "Audio (*.wav *.mp3 *.ogg *.flac *.aac *.m4a)")
      .readOnlyProperty("duration", &PhAudioClipResource::duration);
}
