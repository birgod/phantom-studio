#include "scene/3d/components/PhMediaPlayerComponent3d.hpp"

#include "core/PhByteArray.hpp"
#include "core/PhImage.hpp"
#include "core/PhMesh3d.hpp"
#include "core/PhObjectMeta.hpp"
#include "core/PhPlayPaceRegistration.hpp"
#include "core/PhPrimitiveMesh3d.hpp"
#include "gpu/PhGpuBuffer.hpp"
#include "gpu/PhGpuCommandBuffer.hpp"
#include "gpu/PhGpuTexture.hpp"
#include "media/PhMediaPlayback.hpp"
#include "reflection/PhReflection.hpp"
#include "resource/3d/PhMaterial3dResource.hpp"
#include "resource/3d/PhMesh3dResource.hpp"
#include "resource/3d/PhUnlitMaterial3dResource.hpp"
#include "resource/texture/PhImageTextureResource.hpp"
#include "scene/3d/PhNode3d.hpp"
#include "scene/PhSceneMeta.hpp"
#include "video/PhVideoFrame.hpp"

#include <cmath>
#include <memory>
#include <vector>

struct PhMediaPlayerComponent3d::Impl {
  PhMediaPlayback playback;
  bool playOnStart = true;
  std::shared_ptr<PhImageTextureResource> frameTexture =
      std::make_shared<PhImageTextureResource>(PhTextureWrap::ClampToEdge);
  std::shared_ptr<const PhImage> lastFrame;
  uint64_t lastFrameCount = 0; // last frame pushed to the texture
  std::shared_ptr<PhMesh3dResource> quad;
  std::shared_ptr<PhUnlitMaterial3dResource> material;
  bool gpuReady = false;
};

PhMediaPlayerComponent3d::PhMediaPlayerComponent3d()
    : _impl(std::make_unique<Impl>()) {}

PhMediaPlayerComponent3d::~PhMediaPlayerComponent3d() = default;

void PhMediaPlayerComponent3d::setSource(PhRef<PhResource> source) {
  if (_impl->playback.setSource(std::move(source)))
    notifyPropertyChanged("source");
}

PhRef<PhResource> PhMediaPlayerComponent3d::source() const {
  return _impl->playback.source();
}

void PhMediaPlayerComponent3d::setSensor(const std::string &name) {
  if (_impl->playback.setSensor(name))
    notifyPropertyChanged("sensor");
}

const std::string &PhMediaPlayerComponent3d::sensor() const {
  return _impl->playback.sensor();
}

std::string PhMediaPlayerComponent3d::sourceOptions() const {
  return PhMediaPlayback::sourceOptions();
}

std::string PhMediaPlayerComponent3d::sensorOptions() const {
  return _impl->playback.sensorOptions();
}

bool PhMediaPlayerComponent3d::hasDeviceSource() const {
  return _impl->playback.isDeviceSource();
}

void PhMediaPlayerComponent3d::setLoop(bool loop) {
  if (_impl->playback.setLoop(loop))
    notifyPropertyChanged("loop");
}
bool PhMediaPlayerComponent3d::loop() const { return _impl->playback.loop(); }

void PhMediaPlayerComponent3d::onPaceChanged(const PhPlayPace &pace,
                                             const char *property) {
  _impl->playback.setPace(pace);
  notifyPropertyChanged(property);
}

const PhTransport *PhMediaPlayerComponent3d::pacedPlayer() const {
  return _impl->playback.transport();
}

void PhMediaPlayerComponent3d::setVolume(float volume) {
  if (_impl->playback.setVolume(volume))
    notifyPropertyChanged("volume");
}
float PhMediaPlayerComponent3d::volume() const {
  return _impl->playback.volume();
}

void PhMediaPlayerComponent3d::setAudioBus(const std::string &bus) {
  if (_impl->playback.setAudioBus(bus))
    notifyPropertyChanged("audioBus");
}
const std::string &PhMediaPlayerComponent3d::audioBus() const {
  return _impl->playback.audioBus();
}

void PhMediaPlayerComponent3d::setMute(bool mute) {
  if (_impl->playback.setMute(mute))
    notifyPropertyChanged("mute");
}
bool PhMediaPlayerComponent3d::mute() const { return _impl->playback.mute(); }

void PhMediaPlayerComponent3d::setPlaying(bool playing) {
  _impl->playback.setPlaying(playing);
  notifyPropertyChanged("playing");
}
bool PhMediaPlayerComponent3d::isPlaying() const {
  return _impl->playback.isPlaying();
}

void PhMediaPlayerComponent3d::setPlayOnStart(bool playOnStart) {
  if (_impl->playOnStart == playOnStart)
    return;
  _impl->playOnStart = playOnStart;
  notifyPropertyChanged("playOnStart");
}
bool PhMediaPlayerComponent3d::playOnStart() const {
  return _impl->playOnStart;
}

double PhMediaPlayerComponent3d::duration() const {
  return _impl->playback.duration();
}

bool PhMediaPlayerComponent3d::hasPositionedSource() const {
  return _impl->playback.isPositioned();
}

void PhMediaPlayerComponent3d::play() { _impl->playback.play(); }
void PhMediaPlayerComponent3d::pause() { _impl->playback.pause(); }
void PhMediaPlayerComponent3d::stop() { _impl->playback.stop(); }
void PhMediaPlayerComponent3d::seek(double seconds) {
  _impl->playback.seek(seconds);
}

PhTransport *PhMediaPlayerComponent3d::transport() {
  return _impl->playback.transport();
}

bool PhMediaPlayerComponent3d::hasLiveContent() const {
  // A stopped scene renders on demand, so a component whose picture arrives on
  // its own has to say so or its frames never reach the viewport -- a camera
  // shows one frame and freezes, a movie plays only while something else in the
  // scene happens to be moving.
  return _impl->playback.source().isValid();
}

bool PhMediaPlayerComponent3d::ensureGpu() {
  if (_impl->gpuReady)
    return true;
  if (_impl->quad) {
    // Buffers were not ready last time (no device yet); retry the upload.
    _impl->quad->prepareGpuResources();
    _impl->gpuReady = _impl->quad->vertexBuffer() && _impl->quad->indexBuffer();
    return _impl->gpuReady;
  }

  // The upright picture surface, shared with everything else that shows one --
  // including the test that reads a rendered pixel back to keep the picture the
  // right way up.
  _impl->quad =
      std::make_shared<PhMesh3dResource>(PhPrimitiveMesh3d::makeQuadGeometry());
  _impl->quad->prepareGpuResources();

  _impl->material = std::make_shared<PhUnlitMaterial3dResource>();
  _impl->material->setBaseColorMap(
      std::static_pointer_cast<PhTextureResource>(_impl->frameTexture));

  _impl->gpuReady = _impl->quad->vertexBuffer() && _impl->quad->indexBuffer();
  return _impl->gpuReady;
}

void PhMediaPlayerComponent3d::onUpdateContent() {
  // Taking the frame belongs here rather than in render3d: the scene is drawn
  // once per view (a 3D panel has a main view and a camera preview), and a
  // source with a playhead advances every time it is asked -- so taking frames
  // while drawing consumed one per view and showed one of them.
  //
  // Acquire first, then compare (see PhMediaPlayback::acquire).
  const PhVideoFrame frame = _impl->playback.acquire();
  const uint64_t count = _impl->playback.frameCount();
  if (count != _impl->lastFrameCount) {
    if (frame.isValid() && frame.image) {
      _impl->frameTexture->pushImage(frame.image);
      _impl->lastFrame = frame.image;
      _impl->lastFrameCount = count;
    }
  }
  _impl->frameTexture->update();
}

void PhMediaPlayerComponent3d::render3d(const PhRender3dContext &context) {
  if (!ensureGpu())
    return;

  // No picture yet, so nothing to show: the material would otherwise fall back
  // to white and draw a blank screen where the movie is going to be.
  PhGpuTexture *picture = _impl->frameTexture->gpuTexture();
  if (!picture || !picture->isValid())
    return;

  auto *owner = node();
  const PhMatrix4f model =
      owner ? owner->worldMatrix() : PhMatrix4f::Identity();

  PhMaterialRenderContext ctx;
  ctx.mvp = context.viewProjection * model;
  ctx.modelMatrix = model;
  ctx.cameraPosition = context.cameraPosition;
  ctx.time = context.time;
  ctx.fog = context.fog;
  ctx.sampleCount = context.sampleCount;

  const PhMesh3dResource::View quad = _impl->quad->view();
  auto *vb = quad.vertexBuffer();
  auto *ib = quad.indexBuffer();
  if (!vb || !ib)
    return;
  ctx.vertexLayout = quad.vertexLayout();

  PhGpuCommandBuffer &cb = context.commandBuffer;
  cb.bindVertexBuffer(0, *vb, 0);
  cb.bindIndexBuffer(*ib, 0, false);
  if (!_impl->material->bind(cb, ctx))
    return;
  cb.drawIndexed(_impl->quad->indexCount(), 1, 0, 0, 0);
}

PhTouch3d
PhMediaPlayerComponent3d::touchPicture(const PhPictureRay3d &ray) const {
  const auto *owner = node();
  if (!owner || !_impl->lastFrame)
    return {};
  const PhMatrix4f toLocal = owner->worldMatrix().inverse();
  const auto local = [&](const PhVector3f &v, float w) {
    const auto at = toLocal * PhVector4f(v.x(), v.y(), v.z(), w);
    return PhVector3f(at(0), at(1), at(2));
  };
  const PhVector3f origin = local(ray.origin, 1.0f);
  const PhVector3f direction = local(ray.direction, 0.0f);
  if (direction.z() == 0.0f)
    return {};
  const float t = -origin.z() / direction.z();
  const PhVector3f at = origin + direction * t;
  // The quad's corners are half a unit from the middle, and its left is where
  // x is most (PhPrimitiveMesh3d::makeQuadGeometry).
  if (!(t > 0.0f) || std::abs(at.x()) > 0.5f || std::abs(at.y()) > 0.5f)
    return {};
  PhTouch3d touch;
  touch.t = t;
  touch.uv = {0.5f - at.x(), 0.5f - at.y()};
  const Eigen::Vector3f normal =
      toLocal.toEigen().topLeftCorner<3, 3>().transpose() *
      Eigen::Vector3f::UnitZ();
  if (normal.squaredNorm() > 0.0f)
    touch.normal = PhVector3f(normal.normalized());
  return touch;
}

void PhMediaPlayerComponent3d::onLoad() { _impl->playback.setActive(true); }
void PhMediaPlayerComponent3d::onUnload() { _impl->playback.setActive(false); }

void PhMediaPlayerComponent3d::onStart() {
  if (_impl->playOnStart)
    _impl->playback.play();
}

void PhMediaPlayerComponent3d::onStop() {
  _impl->playback.stop();
  _impl->quad.reset();
  _impl->material.reset();
  _impl->gpuReady = false;
}

PH_REGISTRATION {
  PhType<PhMediaPlayerComponent3d> type("MediaPlayerComponent3d");
  type.module("Scene3d")
      .constructor<>()
      .base<PhComponent3d>()
      .typeMeta(PhMeta::NodePreset, "Media Player")
      .typeMeta(PhMeta::PresetCategory, "3D")
      .method("sourceOptions", &PhMediaPlayerComponent3d::sourceOptions)
      .meta(PhMeta::ReadOnly)
      .method("sensorOptions", &PhMediaPlayerComponent3d::sensorOptions)
      .meta(PhMeta::ReadOnly)
      .property("source", &PhMediaPlayerComponent3d::source,
                &PhMediaPlayerComponent3d::setSource)
      .meta(PhMeta::NoLease)
      .meta(PhMeta::OptionsMethod, "sourceOptions")
      .meta(PhMeta::Description,
            "What to show: a movie, a stream, a capture card, or a device "
            "with a picture (a webcam, a depth camera).")
      .readOnlyProperty("hasDeviceSource",
                        &PhMediaPlayerComponent3d::hasDeviceSource)
      .meta(PhMeta::EditorVisible, false)
      .property("sensor", &PhMediaPlayerComponent3d::sensor,
                &PhMediaPlayerComponent3d::setSensor)
      .meta(PhMeta::OptionsMethod, "sensorOptions")
      .meta(PhMeta::EditorVisibleWhen, "hasDeviceSource")
      .meta(PhMeta::Description,
            "Which of the device's sensors. Empty is the first with a "
            "picture.")
      // What EditorVisibleWhen below asks. Not a row of its own -- it says
      // something about the source, which already has one.
      .readOnlyProperty("hasPositionedSource",
                        &PhMediaPlayerComponent3d::hasPositionedSource)
      .meta(PhMeta::EditorVisible, false)
      .property("loop", &PhMediaPlayerComponent3d::loop,
                &PhMediaPlayerComponent3d::setLoop)
      .meta(PhMeta::EditorVisibleWhen, "hasPositionedSource");
  phRegisterPace(type, "hasPositionedSource");
  type.property("volume", &PhMediaPlayerComponent3d::volume,
                &PhMediaPlayerComponent3d::setVolume)
      .meta(PhMeta::EditorVisibleWhen, "hasPositionedSource")
      .property("mute", &PhMediaPlayerComponent3d::mute,
                &PhMediaPlayerComponent3d::setMute)
      .meta(PhMeta::EditorVisibleWhen, "hasPositionedSource")
      .property("audioBus", &PhMediaPlayerComponent3d::audioBus,
                &PhMediaPlayerComponent3d::setAudioBus)
      .meta(PhMeta::Widget, "audioBus")
      .meta(PhMeta::Description,
            "The mix the sound is heard on. Empty is the master mix.")
      .meta(PhMeta::EditorVisibleWhen, "hasPositionedSource")
      .property("playing", &PhMediaPlayerComponent3d::isPlaying,
                &PhMediaPlayerComponent3d::setPlaying)
      .meta(PhMeta::Transient)
      .meta(PhMeta::EditorVisibleWhen, "hasPositionedSource")
      .property("playOnStart", &PhMediaPlayerComponent3d::playOnStart,
                &PhMediaPlayerComponent3d::setPlayOnStart)
      .meta(PhMeta::EditorVisibleWhen, "hasPositionedSource")
      .readOnlyProperty("duration", &PhMediaPlayerComponent3d::duration)
      .meta(PhMeta::EditorVisibleWhen, "hasPositionedSource")
      .method("play", &PhMediaPlayerComponent3d::play)
      .method("pause", &PhMediaPlayerComponent3d::pause)
      .method("stop", &PhMediaPlayerComponent3d::stop)
      .method("seek", &PhMediaPlayerComponent3d::seek);
}
