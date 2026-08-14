#include "PhMediaPlayerComponent3d.hpp"
#include "PhByteArray.hpp"
#include "PhGpuBuffer.hpp"
#include "PhGpuCommandBuffer.hpp"
#include "PhImage.hpp"
#include "PhImageTextureResource.hpp"
#include "PhMaterial3dResource.hpp"
#include "PhMediaPlayer.hpp"
#include "PhMediaSourceResource.hpp"
#include "PhMesh3d.hpp"
#include "PhMesh3dResource.hpp"
#include "PhNode3d.hpp"
#include "PhReflection.hpp"
#include "PhUnlitMaterial3dResource.hpp"
#include <memory>
#include <vector>

struct PhMediaPlayerComponent3d::Impl {
  PhMediaPlayer player; // owned playback core
  bool playOnStart = true;
  std::shared_ptr<PhImageTextureResource> frameTexture =
      std::make_shared<PhImageTextureResource>();
  std::shared_ptr<const PhImage> lastFrame;
  uint64_t lastFrameCount = 0; // last frame pushed to the texture
  std::shared_ptr<PhMesh3dResource> quad;
  std::shared_ptr<PhUnlitMaterial3dResource> material;
  bool gpuReady = false;
};

PhMediaPlayerComponent3d::PhMediaPlayerComponent3d()
    : _impl(std::make_unique<Impl>()) {
  // Frames go straight into a texture, so a codec that already stores GPU
  // blocks (HAP) should not have them expanded on the way.
  _impl->player.setAcceptCompressedVideo(true);
}

PhMediaPlayerComponent3d::~PhMediaPlayerComponent3d() = default;

void PhMediaPlayerComponent3d::setSource(
    PhSharedRef<PhMediaSourceResource> source) {
  if (_impl->player.getSource().shared() == source.shared())
    return;
  _impl->player.setSource(source);
  notifyPropertyChanged("source");
}

PhSharedRef<PhMediaSourceResource> PhMediaPlayerComponent3d::getSource() const {
  return _impl->player.getSource();
}

PhMediaPlayer &PhMediaPlayerComponent3d::player() { return _impl->player; }
const PhMediaPlayer &PhMediaPlayerComponent3d::player() const {
  return _impl->player;
}

void PhMediaPlayerComponent3d::setLoop(bool loop) {
  if (_impl->player.loop() == loop)
    return;
  _impl->player.setLoop(loop);
  notifyPropertyChanged("loop");
}
bool PhMediaPlayerComponent3d::getLoop() const { return _impl->player.loop(); }

void PhMediaPlayerComponent3d::setVolume(float volume) {
  if (_impl->player.volume() == volume)
    return;
  _impl->player.setVolume(volume);
  notifyPropertyChanged("volume");
}
float PhMediaPlayerComponent3d::getVolume() const {
  return _impl->player.volume();
}

void PhMediaPlayerComponent3d::setMute(bool mute) {
  if (_impl->player.mute() == mute)
    return;
  _impl->player.setMute(mute);
  notifyPropertyChanged("mute");
}
bool PhMediaPlayerComponent3d::getMute() const { return _impl->player.mute(); }

void PhMediaPlayerComponent3d::setPlaying(bool playing) {
  _impl->player.setPlaying(playing);
  notifyPropertyChanged("playing");
}
bool PhMediaPlayerComponent3d::isPlaying() const {
  return _impl->player.isPlaying();
}

void PhMediaPlayerComponent3d::setPlayOnStart(bool playOnStart) {
  if (_impl->playOnStart == playOnStart)
    return;
  _impl->playOnStart = playOnStart;
  notifyPropertyChanged("playOnStart");
}
bool PhMediaPlayerComponent3d::getPlayOnStart() const {
  return _impl->playOnStart;
}

double PhMediaPlayerComponent3d::duration() const {
  return _impl->player.duration();
}

void PhMediaPlayerComponent3d::play() { _impl->player.play(); }
void PhMediaPlayerComponent3d::pause() { _impl->player.pause(); }
void PhMediaPlayerComponent3d::stop() { _impl->player.stop(); }
void PhMediaPlayerComponent3d::seek(double seconds) {
  _impl->player.seek(seconds);
}

PhTransport *PhMediaPlayerComponent3d::transport() { return &_impl->player; }

bool PhMediaPlayerComponent3d::ensureGpu() {
  if (_impl->gpuReady)
    return true;
  if (_impl->quad) {
    // Buffers were not ready last time (no device yet); retry the upload.
    _impl->quad->prepareGpuResources();
    _impl->gpuReady =
        _impl->quad->getVertexBuffer() && _impl->quad->getIndexBuffer();
    return _impl->gpuReady;
  }

  // Unit XY quad centred at origin, facing +Z. UV top-left origin; V is flipped
  // so the frame shows upright (SDL3 GPU samples V=0 at the texture bottom).
  auto mesh = std::make_shared<PhMesh3d>();
  const PhVector3f n(0.0f, 0.0f, 1.0f);
  const PhColor w(1.0f, 1.0f, 1.0f, 1.0f);
  std::vector<PhMesh3d::Vertex> verts = {
      {PhVector3f(-0.5f, -0.5f, 0.0f), n, w, PhVector2f(0.0f, 0.0f)},
      {PhVector3f(0.5f, -0.5f, 0.0f), n, w, PhVector2f(1.0f, 0.0f)},
      {PhVector3f(0.5f, 0.5f, 0.0f), n, w, PhVector2f(1.0f, 1.0f)},
      {PhVector3f(-0.5f, 0.5f, 0.0f), n, w, PhVector2f(0.0f, 1.0f)},
  };
  std::vector<uint32_t> indices = {0, 1, 2, 0, 2, 3};

  mesh->setVertexData(
      PhByteArray(reinterpret_cast<const uint8_t *>(verts.data()),
                  verts.size() * sizeof(PhMesh3d::Vertex)),
      static_cast<uint32_t>(verts.size()));
  mesh->setIndexData(
      PhByteArray(reinterpret_cast<const uint8_t *>(indices.data()),
                  indices.size() * sizeof(uint32_t)),
      static_cast<uint32_t>(indices.size()));

  _impl->quad = std::make_shared<PhMesh3dResource>();
  _impl->quad->setMesh(mesh);
  _impl->quad->prepareGpuResources();

  _impl->material = std::make_shared<PhUnlitMaterial3dResource>();
  _impl->material->setBaseColorMap(
      std::static_pointer_cast<PhTextureResource>(_impl->frameTexture));

  _impl->gpuReady =
      _impl->quad->getVertexBuffer() && _impl->quad->getIndexBuffer();
  return _impl->gpuReady;
}

void PhMediaPlayerComponent3d::render3d(const PhRender3dContext &context) {
  // Acquire first: taking the frame is what advances the playhead.
  const PhVideoFrame frame = _impl->player.acquireFrame();
  const uint64_t count = _impl->player.frameCount();
  if (count != _impl->lastFrameCount) {
    if (frame.isValid() && frame.image) {
      _impl->frameTexture->pushImage(frame.image);
      _impl->lastFrame = frame.image;
      _impl->lastFrameCount = count;
    }
  }
  _impl->frameTexture->update();

  if (!ensureGpu())
    return;

  auto *node = getNode();
  const PhMatrix4f model =
      node ? node->getWorldMatrix() : PhMatrix4f::Identity();

  PhMaterialRenderContext ctx;
  ctx.mvp = context.viewProjection * model;
  ctx.modelMatrix = model;
  ctx.cameraPosition = context.cameraPosition;

  auto *vb = _impl->quad->getVertexBuffer();
  auto *ib = _impl->quad->getIndexBuffer();
  if (!vb || !ib)
    return;

  PhGpuCommandBuffer &cb = context.commandBuffer;
  cb.bindVertexBuffer(0, *vb, 0);
  cb.bindIndexBuffer(*ib, 0, false);
  if (!_impl->material->bind(cb, ctx))
    return;
  cb.drawIndexed(_impl->quad->getIndexCount(), 1, 0, 0, 0);
}

void PhMediaPlayerComponent3d::onLoad() { _impl->player.open(); }
void PhMediaPlayerComponent3d::onUnload() { _impl->player.close(); }

void PhMediaPlayerComponent3d::onStart() {
  if (_impl->playOnStart)
    _impl->player.play();
}

void PhMediaPlayerComponent3d::onStop() {
  _impl->player.stop();
  _impl->quad.reset();
  _impl->material.reset();
  _impl->gpuReady = false;
}

PH_REGISTRATION {
  PhType<PhMediaPlayerComponent3d>("MediaPlayerComponent3d")
      .module("Scene3d")
      .constructor<>()
      .base_class<PhComponent3d>()
      .type_meta(PhMeta::NodePreset, "Media Player")
      .type_meta(PhMeta::PresetCategory, "3D")
      .property("source", &PhMediaPlayerComponent3d::getSource,
                &PhMediaPlayerComponent3d::setSource)
      .property("loop", &PhMediaPlayerComponent3d::getLoop,
                &PhMediaPlayerComponent3d::setLoop)
      .property("volume", &PhMediaPlayerComponent3d::getVolume,
                &PhMediaPlayerComponent3d::setVolume)
      .property("mute", &PhMediaPlayerComponent3d::getMute,
                &PhMediaPlayerComponent3d::setMute)
      .property("playing", &PhMediaPlayerComponent3d::isPlaying,
                &PhMediaPlayerComponent3d::setPlaying)
      .meta(PhMeta::Transient, true)
      .property("playOnStart", &PhMediaPlayerComponent3d::getPlayOnStart,
                &PhMediaPlayerComponent3d::setPlayOnStart)
      .readonly_property("duration", &PhMediaPlayerComponent3d::duration)
      .method("play", &PhMediaPlayerComponent3d::play)
      .method("pause", &PhMediaPlayerComponent3d::pause)
      .method("stop", &PhMediaPlayerComponent3d::stop)
      .method("seek", &PhMediaPlayerComponent3d::seek);
}
