#include "resource/audio/PhAudioClipResource.hpp"

#include "PhEngine.hpp"
#include "audio/PhAudioClip.hpp"
#include "audio/PhResample.hpp"
#include "audio/device/PhAudioServer.hpp"
#include "codec/PhCodecs.hpp"
#include "media/PhMediaDecoder.hpp"
#include "os/PhFile.hpp"
#include "os/PhFilePath.hpp"
#include "reflection/PhReflection.hpp"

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
  std::string sourcePath;
  std::shared_ptr<PhAudioClip> clip = std::make_shared<PhAudioClip>();
};

PhAudioClipResource::PhAudioClipResource() : _impl(std::make_unique<Impl>()) {}

PhAudioClipResource::~PhAudioClipResource() = default;

void PhAudioClipResource::setSourcePath(const std::string &path) {
  _impl->sourcePath = PhFilePath::shorten(path);
  _impl->clip = std::make_shared<PhAudioClip>();
}

const std::string &PhAudioClipResource::getSourcePath() const {
  return _impl->sourcePath;
}

bool PhAudioClipResource::loadSource(const std::string &path) {
  setSourcePath(path);
  return true;
}

void PhAudioClipResource::setClip(std::shared_ptr<PhAudioClip> clip) {
  _impl->clip = clip ? std::move(clip) : std::make_shared<PhAudioClip>();
  setSize(_impl->clip->samples()
              ? _impl->clip->samples()->size() * sizeof(float)
              : 0);
  notifyPropertyChanged("duration");
}

const std::shared_ptr<PhAudioClip> &PhAudioClipResource::getClip() const {
  return _impl->clip;
}

void PhAudioClipResource::onLoad() {
  if (_impl->clip->isValid() || _impl->sourcePath.empty())
    return;

  // Decode at the mixer's format so the voice can be pulled without
  // resampling. With no server -- a headless tool just reading a file -- the
  // defaults stand in.
  auto *server = PhEngine::getInstance().findSubsystem<PhAudioServer>();
  const PhAudioFormat format = server ? server->format() : PhAudioFormat{};

  if (auto clip = decodeWithCodec(_impl->sourcePath, format.sampleRate)) {
    setClip(std::move(clip));
    return;
  }

  PhMediaDecoder decoder;
  if (!decoder.open(_impl->sourcePath, /*video*/ false, /*audio*/ true,
                    format.sampleRate, format.channels))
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

  setClip(std::make_shared<PhAudioClip>(std::move(pcm), channels,
                                        format.sampleRate));
}

int PhAudioClipResource::frameCount() const {
  return _impl->clip->frameCount();
}

int PhAudioClipResource::channels() const { return _impl->clip->channels(); }

int PhAudioClipResource::sampleRate() const {
  return _impl->clip->sampleRate();
}

double PhAudioClipResource::duration() const { return _impl->clip->duration(); }

PH_REGISTRATION {
  PhType<PhAudioClipResource>("AudioClipResource")
      .module("Resource")
      .type_meta(PhMeta::Category, "Media")
      .constructor<>()
      .base_class<PhResource>()
      // What the media backend opens, plus whatever the audio codecs read.
      .type_meta(PhMeta::Extensions, "mp3 ogg flac aac m4a")
      .type_meta(PhMeta::CodecExtensions, "AudioCodecInterface")
      .type_meta(PhMeta::AssetPreview, "audio")
      .property("sourcePath", &PhAudioClipResource::getSourcePath,
                &PhAudioClipResource::setSourcePath)
      .meta(PhMeta::Widget, "path")
      .meta(PhMeta::PathFilter, "Audio (*.wav *.mp3 *.ogg *.flac *.aac *.m4a)")
      .readonly_property("duration", &PhAudioClipResource::duration);
}
