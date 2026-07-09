#include "PhAudioClipResource.hpp"
#include "PhAudioClip.hpp"
#include "PhAudioClipPlayback.hpp"
#include "PhAudioServer.hpp"
#include "PhAudioSource.hpp"
#include "PhEngine.hpp"
#include "PhFilePath.hpp"
#include "PhMediaDecoder.hpp"
#include "PhReflection.hpp"
#include <cstring>
#include <vector>

// Plays a clip's shared PCM once through the mixer.
class PhAudioClipVoice : public PhAudioSource {
public:
  PhAudioClipVoice(std::shared_ptr<const std::vector<float>> pcm, int channels)
      : _pcm(std::move(pcm)), _channels(channels) {}

  int read(float *out, int frames, int channels) override {
    if (channels != _channels)
      return 0;
    const size_t total = _pcm->size();
    const size_t want = static_cast<size_t>(frames) * channels;
    const size_t avail = total - _cursor;
    const size_t n = want < avail ? want : avail;
    std::memcpy(out, _pcm->data() + _cursor, n * sizeof(float));
    _cursor += n;
    return static_cast<int>(n / channels);
  }

  bool isFinished() const override { return _cursor >= _pcm->size(); }

private:
  std::shared_ptr<const std::vector<float>> _pcm;
  int _channels;
  size_t _cursor = 0;
};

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
  setSize(_impl->clip->samples() ? _impl->clip->samples()->size() * sizeof(float)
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
                    PhAudioServer::kSampleRate, PhAudioServer::kChannels))
    return;
  if (!decoder.info().hasAudio)
    return;

  auto pcm = std::make_shared<std::vector<float>>();
  const int channels = PhAudioServer::kChannels;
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
                                        PhAudioServer::kSampleRate));
}

int PhAudioClipResource::frameCount() const {
  return _impl->clip->frameCount();
}

int PhAudioClipResource::channels() const { return _impl->clip->channels(); }

int PhAudioClipResource::sampleRate() const {
  return _impl->clip->sampleRate();
}

double PhAudioClipResource::duration() const {
  return _impl->clip->duration();
}

bool PhAudioClipResource::play(float gain) {
  if (!_impl->clip->isValid())
    load();
  if (!_impl->clip->isValid())
    return false;

  auto *server = PhEngine::getInstance().getSubsystem<PhAudioServer>();
  if (!server || !server->isDeviceOpen())
    return false;

  auto voice = std::make_shared<PhAudioClipVoice>(_impl->clip->samples(),
                                                  _impl->clip->channels());
  voice->setGain(gain);
  server->playOneShot(std::move(voice));
  return true;
}

std::shared_ptr<PhAudioClipPlayback> PhAudioClipResource::createPlayback() {
  if (!_impl->clip->isValid())
    load();
  if (!_impl->clip->isValid())
    return nullptr;
  return std::make_shared<PhAudioClipPlayback>(
      _impl->clip->samples(), _impl->clip->channels(),
      _impl->clip->sampleRate());
}

PH_REGISTRATION {
  PhType<PhAudioClipResource>("PhAudioClipResource")
      .constructor<>()
      .base_class<PhResource>()
      .type_meta("extensions", "wav mp3 ogg flac aac m4a")
      .property("sourcePath", &PhAudioClipResource::getSourcePath,
                &PhAudioClipResource::setSourcePath)
      .property_meta("widget", "path")
      .property_meta("pathFilter",
                     "Audio (*.wav *.mp3 *.ogg *.flac *.aac *.m4a)")
      .readonly_property("duration", &PhAudioClipResource::duration)
      .method("play", &PhAudioClipResource::play);
}
