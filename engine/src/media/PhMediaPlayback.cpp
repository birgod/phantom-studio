#include "media/PhMediaPlayback.hpp"

#include "PhEngine.hpp"
#include "asset/PhAssetServer.hpp"
#include "asset/PhAssetTypeDesc.hpp"
#include "core/PhImage.hpp"
#include "core/PhImageOps.hpp"
#include "core/PhLease.hpp"
#include "core/PhTransport.hpp"
#include "media/PhMediaService.hpp"
#include "media/PhMediaSource.hpp"
#include "media/PhSensorPictureSource.hpp"
#include "media/PhVideoReading.hpp"
#include "reflection/PhTypeInfo.hpp"
#include "reflection/PhTypeRegistry.hpp"
#include "resource/device/PhSensorSourceResource.hpp"
#include "resource/device/PhVideoInputResource.hpp"
#include "resource/media/PhMediaResource.hpp"
#include "video/PhVideoFrame.hpp"

struct PhMediaPlayback::Impl {
  PhRef<PhResource> source;
  PhLease<PhResource> use; // while active
  bool active = false;
  std::string sensor;
  std::shared_ptr<PhMediaSource> opened;
  // What `opened` reads when the source is a device, so a frame does not
  // rebuild it.
  PhSensorSourceResource *openedDevice = nullptr;
  std::string openedSensor;

  bool loop = false;
  PhPlayPace pace;
  bool autoPlay = false;
  float volume = 1.0f;
  bool mute = false;
  std::string audioBus;
  bool playing = false;

  bool suspended = false;
  bool acceptCompressed = true;
  // Rises with every source opened, so frameCount() never repeats a number an
  // earlier source gave (each counts from its own start).
  uint64_t generation = 0;
  bool resumePlaying = false; // what letting go of a suspension resumes

  // The picture last taken of a live input whose signal is overruled, and what
  // it was read as, by the reading of `readRevision`. Holding it keeps a pool
  // from handing its buffer out again, so its address says which one it is.
  std::shared_ptr<const PhImage> readFrom;
  std::shared_ptr<const PhImage> readAs;
  uint64_t readRevision = 0;
  bool overruled = false;

  PhTransport *transport() const {
    return opened ? opened->transport() : nullptr;
  }

  // We run the lifecycle of what we own, and transport() already says what we
  // own: a playhead was built for us, a capture belongs to the resource and is
  // held open by the lease -- closing that here would close it for every
  // other consumer of the same device.
  void release() {
    if (opened && !opened->isLive())
      opened->close();
    opened.reset();
    openedDevice = nullptr;
    readFrom.reset();
    readAs.reset();
    overruled = false;
  }

  PhMediaResource *media() const {
    return dynamic_cast<PhMediaResource *>(source.get());
  }
  PhSensorSourceResource *device() const {
    return dynamic_cast<PhSensorSourceResource *>(source.get());
  }

  void adopt(std::shared_ptr<PhMediaSource> next) {
    opened = std::move(next);
    ++generation;
    if (!opened)
      return;
    // Frames go straight into a texture, so neither GPU-ready blocks (HAP) nor
    // a decoder's YUV should be expanded to RGBA on the CPU on the way.
    opened->setAcceptCompressedVideo(acceptCompressed);
    opened->setAudioBus(audioBus);

    auto *transport = opened->transport();
    if (!transport)
      return; // live: already running, and nothing to position
    transport->setLoop(loop);
    pace.applyTo(*transport);
    transport->setVolume(volume);
    transport->setMute(mute);
    opened->open();
    if (suspended)
      resumePlaying = autoPlay || playing;
    else if (autoPlay || playing)
      transport->play();
  }

  // Play, unless suspended -- then only remember to.
  void play() {
    if (suspended) {
      resumePlaying = true;
      return;
    }
    if (auto *t = transport())
      t->play();
  }

  // A device that hands out a media source (a stream, a capture card).
  std::shared_ptr<PhMediaService> mediaService() const {
    auto *resource = device();
    return resource ? resource->findService<PhMediaService>() : nullptr;
  }

  // A live input is asked again every frame: the resource swaps its capture
  // underneath when the device or the stream name changes, and holding the
  // old one would keep showing something nobody selected any more.
  void follow(std::shared_ptr<PhMediaSource> next) {
    if (next == opened)
      return;
    release();
    adopt(std::move(next));
  }

  void ensureSource() {
    if (!active) {
      release();
      return;
    }
    if (const auto service = mediaService()) {
      follow(service->openSource());
      return;
    }
    if (auto *resource = device()) {
      // The device's sensors are looked up by the source on every frame, so
      // it only has to be rebuilt for another device or another name.
      if (opened && openedDevice == resource && openedSensor == sensor)
        return;
      release();
      adopt(std::make_shared<PhSensorPictureSource>(
          std::static_pointer_cast<PhSensorSourceResource>(source.shared()),
          sensor));
      openedDevice = resource;
      openedSensor = sensor;
      return;
    }
    auto *resource = media();
    if (!resource) {
      release();
      return;
    }
    // A playhead is ours and is never rebuilt behind our back.
    if (opened && !opened->isLive())
      return;
    follow(resource->openSource());
  }

  // The frame to show now, read as the live input it comes from was told to.
  // Here and not in the capture, which inputs told different things may share.
  PhVideoFrame acquire() {
    const auto *input =
        dynamic_cast<const PhVideoInputResource *>(source.get());
    if (!input)
      return opened->acquireFrame();
    uint64_t revision = 0;
    const PhVideoReading::Choice choice = input->reading().get(&revision);
    const bool was =
        std::exchange(overruled, choice != PhVideoReading::Choice{});
    // The signal's own codes: made into RGBA on the way they are cut off at
    // video range. Said every time, since others that share the capture say
    // what they want of it too.
    if (overruled || was)
      opened->setAcceptCompressedVideo(overruled || acceptCompressed);
    PhVideoFrame frame = opened->acquireFrame();
    const bool other = revision != readRevision;
    readRevision = revision;
    if (!overruled || !frame.image) {
      readFrom.reset();
      readAs.reset();
      return frame;
    }
    if (other || readFrom != frame.image) {
      readFrom = frame.image;
      readAs = choice.read(frame.image, input->expandsVideoRange());
      if (!acceptCompressed && PhImageOps::needsExpansion(*readAs))
        readAs = readAs->lightCurve()
                     ? phPixelsByLightCurve(readAs)
                     : PhImageOps::convert(*readAs, PhPixelFormat::RGBA8);
    }
    PhVideoFrame shown = phVideoFrameFromImage(readAs, frame.ptsSec);
    shown.sequence = frame.sequence;
    shown.captureTimeNs = frame.captureTimeNs;
    shown.timecode = frame.timecode;
    return shown;
  }
};

PhMediaPlayback::PhMediaPlayback() : _impl(std::make_unique<Impl>()) {}

PhMediaPlayback::~PhMediaPlayback() { _impl->release(); }

bool PhMediaPlayback::setSource(PhRef<PhResource> source) {
  std::shared_ptr<PhResource> resource = source.shared();
  if (!dynamic_cast<PhMediaResource *>(resource.get()) &&
      !dynamic_cast<PhSensorSourceResource *>(resource.get()))
    resource.reset();
  if (_impl->source.shared() == resource)
    return false;
  _impl->release();
  _impl->source = resource;
  if (_impl->active)
    _impl->use = PhLease(std::move(resource));
  _impl->ensureSource();
  return true;
}

PhRef<PhResource> PhMediaPlayback::source() const { return _impl->source; }

bool PhMediaPlayback::setSensor(const std::string &name) {
  if (_impl->sensor == name)
    return false;
  _impl->sensor = name;
  _impl->ensureSource();
  return true;
}

const std::string &PhMediaPlayback::sensor() const { return _impl->sensor; }

std::string PhMediaPlayback::sensorOptions() const {
  auto *device = _impl->device();
  return device && !_impl->mediaService()
             ? PhSensorPictureSource::pictureSensorList(*device)
             : std::string();
}

// Whether the sensor row means anything: a device read through its sensors.
bool PhMediaPlayback::isDeviceSource() const {
  return _impl->device() != nullptr && !_impl->mediaService();
}

bool PhMediaPlayback::isPositioned() const {
  return _impl->media() != nullptr; // a file; a device is live
}

bool PhMediaPlayback::isSourceType(const std::string &typeName) {
  if (PhTypeRegistry::isDerivedFrom(typeName, "MediaResource"))
    return true;
  // A device that shows a picture says so the way it asks for a live preview.
  return PhTypeRegistry::isDerivedFrom(typeName, "SensorSourceResource") &&
         PhAssetTypes::describe(typeName).preview == "media";
}

std::string PhMediaPlayback::sourceOptions() {
  auto *assets = PhEngine::instance().findSubsystem<PhAssetServer>();
  if (!assets)
    return {};
  std::string choices;
  for (const PhAsset *asset : assets->allAssets()) {
    if (!asset || !asset->isValid() || !isSourceType(asset->typeName))
      continue;
    if (!choices.empty())
      choices += '\n';
    choices += asset->id + '\t' +
               (asset->originalName.empty() ? asset->id : asset->originalName);
  }
  return choices;
}

void PhMediaPlayback::setActive(bool active) {
  if (_impl->active == active)
    return;
  if (!active) {
    _impl->release(); // before the lease goes, while the source is still up
    _impl->use.reset();
    _impl->active = false;
    return;
  }
  _impl->use = PhLease(_impl->source.shared());
  _impl->active = true;
  _impl->ensureSource();
}

bool PhMediaPlayback::isActive() const { return _impl->active; }

PhVideoFrame PhMediaPlayback::acquire() {
  _impl->ensureSource();
  if (!_impl->opened)
    return {};
  return _impl->acquire();
}

uint64_t PhMediaPlayback::frameCount() const {
  // The source's count under the generation: a consumer that compares it with
  // what it last showed sees the first frame of another source as new, even
  // when that source has counted to the same number. A picture read another
  // way is another one too, also when no more of them come.
  return _impl->opened ? (_impl->generation << 40) +
                             _impl->opened->frameCount() + _impl->readRevision
                       : 0;
}

PhTransport *PhMediaPlayback::transport() const { return _impl->transport(); }

bool PhMediaPlayback::setLoop(bool loop) {
  if (_impl->loop == loop)
    return false;
  _impl->loop = loop;
  if (auto *transport = _impl->transport())
    transport->setLoop(loop);
  return true;
}
bool PhMediaPlayback::loop() const { return _impl->loop; }

bool PhMediaPlayback::setPace(const PhPlayPace &pace) {
  if (_impl->pace == pace)
    return false;
  _impl->pace = pace;
  if (auto *transport = _impl->transport())
    pace.applyTo(*transport);
  return true;
}

bool PhMediaPlayback::setAutoPlay(bool autoPlay) {
  if (_impl->autoPlay == autoPlay)
    return false;
  _impl->autoPlay = autoPlay;
  return true;
}
bool PhMediaPlayback::autoPlay() const { return _impl->autoPlay; }

bool PhMediaPlayback::setVolume(float volume) {
  if (_impl->volume == volume)
    return false;
  _impl->volume = volume;
  if (auto *transport = _impl->transport())
    transport->setVolume(volume);
  return true;
}
float PhMediaPlayback::volume() const { return _impl->volume; }

bool PhMediaPlayback::setAudioBus(const std::string &bus) {
  if (_impl->audioBus == bus)
    return false;
  _impl->audioBus = bus;
  if (_impl->opened)
    _impl->opened->setAudioBus(bus);
  return true;
}
const std::string &PhMediaPlayback::audioBus() const { return _impl->audioBus; }

bool PhMediaPlayback::setMute(bool mute) {
  if (_impl->mute == mute)
    return false;
  _impl->mute = mute;
  if (auto *transport = _impl->transport())
    transport->setMute(mute);
  return true;
}
bool PhMediaPlayback::mute() const { return _impl->mute; }

bool PhMediaPlayback::setPlaying(bool playing) {
  const bool changed = _impl->playing != playing;
  _impl->playing = playing;
  if (playing)
    _impl->play();
  else
    pauseTransport();
  return changed;
}

bool PhMediaPlayback::requestedPlaying() const { return _impl->playing; }

bool PhMediaPlayback::isPlaying() const {
  auto *transport = _impl->transport();
  return transport && transport->isPlaying();
}

double PhMediaPlayback::duration() const {
  auto *transport = _impl->transport();
  return transport ? transport->duration() : 0.0;
}

void PhMediaPlayback::play() {
  _impl->playing = true;
  _impl->play();
}
void PhMediaPlayback::pause() {
  _impl->playing = false;
  pauseTransport();
}
void PhMediaPlayback::stop() {
  _impl->playing = false;
  _impl->resumePlaying = false;
  if (auto *transport = _impl->transport())
    transport->stop();
}
void PhMediaPlayback::seek(double seconds) {
  if (auto *transport = _impl->transport())
    transport->seek(seconds);
}

void PhMediaPlayback::pauseTransport() {
  _impl->resumePlaying = false;
  if (auto *transport = _impl->transport())
    transport->pause();
}

void PhMediaPlayback::setSuspended(bool suspended) {
  if (_impl->suspended == suspended)
    return;
  _impl->suspended = suspended;
  auto *transport = _impl->transport();
  if (suspended) {
    // Before any source is open, adopt() records what it would have done.
    if (transport) {
      _impl->resumePlaying = transport->isPlaying();
      transport->pause();
    }
    return;
  }
  if (transport && _impl->resumePlaying)
    transport->play();
  _impl->resumePlaying = false;
}

bool PhMediaPlayback::isSuspended() const { return _impl->suspended; }

void PhMediaPlayback::setAcceptCompressedVideo(bool accept) {
  _impl->acceptCompressed = accept;
}
