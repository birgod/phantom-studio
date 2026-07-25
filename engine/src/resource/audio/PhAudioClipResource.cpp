#include "PhAudioClipResource.hpp"
#include "PhAudioClip.hpp"
#include "PhFilePath.hpp"
#include "PhMediaDecoder.hpp"
#include "PhReflection.hpp"
#include "PhSoundServer.hpp"
#include <vector>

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

  PhMediaDecoder decoder;
  if (!decoder.open(_impl->sourcePath, /*video*/ false, /*audio*/ true,
                    PhSoundServer::kSampleRate, PhSoundServer::kChannels))
    return;
  if (!decoder.info().hasAudio)
    return;

  auto pcm = std::make_shared<std::vector<float>>();
  const int channels = PhSoundServer::kChannels;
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
                                        PhSoundServer::kSampleRate));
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
  PhType<PhAudioClipResource>("PhAudioClipResource")
      .module("Phantom.Resource")
      .type_meta(PhMeta::Category, "Media")
      .constructor<>()
      .base_class<PhResource>()
      .type_meta(PhMeta::Extensions, "wav mp3 ogg flac aac m4a")
      .type_meta(PhMeta::AssetPreview, "audio")
      .property("sourcePath", &PhAudioClipResource::getSourcePath,
                &PhAudioClipResource::setSourcePath)
      .property_meta(PhMeta::Widget, "path")
      .property_meta(PhMeta::PathFilter,
                     "Audio (*.wav *.mp3 *.ogg *.flac *.aac *.m4a)")
      .readonly_property("duration", &PhAudioClipResource::duration);
}
