#include "PhMediaPlayerComponent2d.hpp"
#include "PhByteArray.hpp"
#include "PhEngine.hpp"
#include "PhGpuBuffer.hpp"
#include "PhGpuCommandBuffer.hpp"
#include "PhGpuDevice.hpp"
#include "PhGpuPipeline.hpp"
#include "PhGpuSampler.hpp"
#include "PhGpuServer.hpp"
#include "PhGpuShader.hpp"
#include "PhGpuTexture.hpp"
#include "PhImage.hpp"
#include "PhImageTextureResource.hpp"
#include "PhMediaPlayer.hpp"
#include "PhMediaSourceResource.hpp"
#include "PhNode2d.hpp"
#include "PhReflection.hpp"
#include <cstring>

namespace {
struct SpriteVertex {
  float x, y, u, v;
};
struct SpriteVertUniform {
  float mvp[16];
};
struct SpriteFragUniform {
  float tint[4];
  int flags[4]; // flags[0]: hasTexture
};
} // namespace

struct PhMediaPlayerComponent2d::Impl {
  PhMediaPlayer player; // owned playback core
  bool playOnStart = true;
  std::shared_ptr<PhImageTextureResource> frameTexture =
      std::make_shared<PhImageTextureResource>();
  std::shared_ptr<PhImage> lastFrame; // last frame pushed to the texture

  std::unique_ptr<PhGpuShader> gpuShader;
  std::unique_ptr<PhGpuBuffer> vertexBuffer;
  std::unique_ptr<PhGpuBuffer> indexBuffer;
  std::shared_ptr<PhGpuPipeline> pipeline;
};

PhMediaPlayerComponent2d::PhMediaPlayerComponent2d()
    : _impl(std::make_unique<Impl>()) {}

PhMediaPlayerComponent2d::~PhMediaPlayerComponent2d() = default;

void PhMediaPlayerComponent2d::setSource(
    PhSharedRef<PhMediaSourceResource> source) {
  if (_impl->player.getSource().shared() == source.shared())
    return;
  _impl->player.setSource(source);
  notifyPropertyChanged("source");
}

PhSharedRef<PhMediaSourceResource> PhMediaPlayerComponent2d::getSource() const {
  return _impl->player.getSource();
}

PhMediaPlayer &PhMediaPlayerComponent2d::player() { return _impl->player; }
const PhMediaPlayer &PhMediaPlayerComponent2d::player() const {
  return _impl->player;
}

void PhMediaPlayerComponent2d::setLoop(bool loop) {
  if (_impl->player.loop() == loop)
    return;
  _impl->player.setLoop(loop);
  notifyPropertyChanged("loop");
}
bool PhMediaPlayerComponent2d::getLoop() const { return _impl->player.loop(); }

void PhMediaPlayerComponent2d::setVolume(float volume) {
  if (_impl->player.volume() == volume)
    return;
  _impl->player.setVolume(volume);
  notifyPropertyChanged("volume");
}
float PhMediaPlayerComponent2d::getVolume() const {
  return _impl->player.volume();
}

void PhMediaPlayerComponent2d::setMute(bool mute) {
  if (_impl->player.mute() == mute)
    return;
  _impl->player.setMute(mute);
  notifyPropertyChanged("mute");
}
bool PhMediaPlayerComponent2d::getMute() const { return _impl->player.mute(); }

void PhMediaPlayerComponent2d::setPlaying(bool playing) {
  _impl->player.setPlaying(playing);
  notifyPropertyChanged("playing");
}
bool PhMediaPlayerComponent2d::isPlaying() const {
  return _impl->player.isPlaying();
}

void PhMediaPlayerComponent2d::setPlayOnStart(bool playOnStart) {
  if (_impl->playOnStart == playOnStart)
    return;
  _impl->playOnStart = playOnStart;
  notifyPropertyChanged("playOnStart");
}
bool PhMediaPlayerComponent2d::getPlayOnStart() const {
  return _impl->playOnStart;
}

double PhMediaPlayerComponent2d::duration() const {
  return _impl->player.duration();
}

void PhMediaPlayerComponent2d::play() { _impl->player.play(); }
void PhMediaPlayerComponent2d::pause() { _impl->player.pause(); }
void PhMediaPlayerComponent2d::stop() { _impl->player.stop(); }
void PhMediaPlayerComponent2d::seek(double seconds) {
  _impl->player.seek(seconds);
}

bool PhMediaPlayerComponent2d::ensurePipeline() {
  if (_impl->pipeline)
    return true;

  auto *gs = PhEngine::getInstance().getSubsystem<PhGpuServer>();
  if (!gs || !gs->getDevice())
    return false;
  auto *device = gs->getDevice();

  auto shader = device->newShader();
  if (!shader->loadVertexBytecodeFromFile("exe://shader/sprite.vert.spv") ||
      !shader->loadFragmentBytecodeFromFile("exe://shader/sprite.frag.spv"))
    return false;
  shader->setVertexUniformBufferCount(1);
  shader->setFragmentSamplerCount(1);
  shader->setFragmentUniformBufferCount(1);
  if (!shader->create() || !shader->isValid())
    return false;

  PhGpuGraphicsPipelineDesc desc;
  desc.shader = shader.get();
  desc.topology = PhGpuPrimitiveTopology::TriangleList;

  PhGpuVertexAttribute posAttr;
  posAttr.location = 0;
  posAttr.binding = 0;
  posAttr.format = PhGpuVertexFormat::Float2;
  posAttr.offset = 0;
  desc.vertexAttributes.push_back(posAttr);

  PhGpuVertexAttribute uvAttr;
  uvAttr.location = 1;
  uvAttr.binding = 0;
  uvAttr.format = PhGpuVertexFormat::Float2;
  uvAttr.offset = sizeof(float) * 2;
  desc.vertexAttributes.push_back(uvAttr);

  PhGpuVertexBinding vb;
  vb.binding = 0;
  vb.stride = sizeof(SpriteVertex);
  vb.inputRate = PhGpuVertexInputRate::Vertex;
  desc.vertexBindings.push_back(vb);

  desc.colorAttachmentFormats.push_back(PhGpuTextureFormat::RGBA8);
  desc.sampleCount = gs->getMsaaSampleCount();
  desc.depthTestEnable = false;
  desc.depthWriteEnable = false;
  desc.depthAttachmentFormat = PhGpuTextureFormat::Unknown;
  desc.blendEnable = true;
  desc.srcColorBlendFactor = PhGpuBlendFactor::SrcAlpha;
  desc.dstColorBlendFactor = PhGpuBlendFactor::OneMinusSrcAlpha;
  desc.colorBlendOp = PhGpuBlendOp::Add;
  desc.srcAlphaBlendFactor = PhGpuBlendFactor::One;
  desc.dstAlphaBlendFactor = PhGpuBlendFactor::OneMinusSrcAlpha;
  desc.alphaBlendOp = PhGpuBlendOp::Add;

  auto pipeline = device->newPipeline();
  pipeline->setDescriptor(desc);
  if (!pipeline->create())
    return false;

  // Unit quad (0,0)-(1,1), Y-down; V flipped (SDL3 GPU V=0 at bottom).
  SpriteVertex vertices[4] = {
      {0.0f, 0.0f, 0.0f, 1.0f},
      {1.0f, 0.0f, 1.0f, 1.0f},
      {1.0f, 1.0f, 1.0f, 0.0f},
      {0.0f, 1.0f, 0.0f, 0.0f},
  };
  auto vertBuf = device->newBuffer();
  vertBuf->setType(PhGpuBufferType::Vertex);
  vertBuf->setUsage(PhGpuBufferUsage::Static);
  vertBuf->setSize(sizeof(vertices));
  if (!vertBuf->create())
    return false;
  vertBuf->update(PhByteArray(reinterpret_cast<const uint8_t *>(vertices),
                              sizeof(vertices)));

  uint16_t indices[6] = {0, 1, 2, 0, 2, 3};
  auto idxBuf = device->newBuffer();
  idxBuf->setType(PhGpuBufferType::Index);
  idxBuf->setUsage(PhGpuBufferUsage::Static);
  idxBuf->setSize(sizeof(indices));
  if (!idxBuf->create())
    return false;
  idxBuf->update(
      PhByteArray(reinterpret_cast<const uint8_t *>(indices), sizeof(indices)));

  _impl->gpuShader = std::move(shader);
  _impl->vertexBuffer = std::move(vertBuf);
  _impl->indexBuffer = std::move(idxBuf);
  _impl->pipeline = std::move(pipeline);
  return true;
}

void PhMediaPlayerComponent2d::updateTextures() {
  auto frame = _impl->player.acquireFrame();
  if (frame && frame.get() != _impl->lastFrame.get()) {
    _impl->frameTexture->pushImage(frame);
    _impl->lastFrame = std::move(frame);
  }
  _impl->frameTexture->update();
}

bool PhMediaPlayerComponent2d::hasLiveContent() const { return true; }

void PhMediaPlayerComponent2d::render2d(PhGpuCommandBuffer &cb,
                                        const PhMatrix4f &ortho) {
  if (!ensurePipeline())
    return;
  auto *node = getNode();
  if (!node)
    return;

  PhGpuTexture *bindTex = _impl->frameTexture->getGpuTexture();
  PhGpuSampler *bindSampler = _impl->frameTexture->getGpuSampler();
  const bool hasTexture = bindTex && bindTex->isValid() && bindSampler &&
                          bindSampler->isValid();
  if (!hasTexture)
    return; // nothing decoded yet

  PhMatrix4f mvp = ortho * node->getRenderMatrix();

  cb.bindGraphicsPipeline(*_impl->pipeline);
  cb.bindVertexBuffer(0, *_impl->vertexBuffer, 0);
  cb.bindIndexBuffer(*_impl->indexBuffer, 0, true);

  SpriteVertUniform vert{};
  std::memcpy(vert.mvp, mvp.data(), sizeof(float) * 16);
  cb.pushVertexUniformData(
      0, PhByteArray(reinterpret_cast<const uint8_t *>(&vert), sizeof(vert)));

  cb.bindFragmentSampler(0, *bindTex, *bindSampler);

  const float opacity = node->opacity();
  SpriteFragUniform frag{};
  frag.tint[0] = frag.tint[1] = frag.tint[2] = opacity;
  frag.tint[3] = opacity;
  frag.flags[0] = 1;
  cb.pushFragmentUniformData(
      0, PhByteArray(reinterpret_cast<const uint8_t *>(&frag), sizeof(frag)));

  cb.drawIndexed(6, 1, 0, 0, 0);
}

void PhMediaPlayerComponent2d::onLoad() { _impl->player.open(); }
void PhMediaPlayerComponent2d::onUnload() { _impl->player.close(); }

void PhMediaPlayerComponent2d::onStart() {
  if (_impl->playOnStart)
    _impl->player.play();
}

void PhMediaPlayerComponent2d::onStop() {
  _impl->player.stop();
  _impl->pipeline.reset();
  _impl->gpuShader.reset();
  _impl->vertexBuffer.reset();
  _impl->indexBuffer.reset();
}

PH_REGISTRATION {
  PhType<PhMediaPlayerComponent2d>("PhMediaPlayerComponent2d")
      .constructor<>()
      .base_class<PhComponent2d>()
      .type_meta("nodePreset", "Media Player")
      .type_meta("presetCategory", "2D")
      .property("source", &PhMediaPlayerComponent2d::getSource,
                &PhMediaPlayerComponent2d::setSource)
      .property("loop", &PhMediaPlayerComponent2d::getLoop,
                &PhMediaPlayerComponent2d::setLoop)
      .property("volume", &PhMediaPlayerComponent2d::getVolume,
                &PhMediaPlayerComponent2d::setVolume)
      .property("mute", &PhMediaPlayerComponent2d::getMute,
                &PhMediaPlayerComponent2d::setMute)
      .property("playing", &PhMediaPlayerComponent2d::isPlaying,
                &PhMediaPlayerComponent2d::setPlaying)
      .property_meta("transient", true)
      .property("playOnStart", &PhMediaPlayerComponent2d::getPlayOnStart,
                &PhMediaPlayerComponent2d::setPlayOnStart)
      .readonly_property("duration", &PhMediaPlayerComponent2d::duration)
      .method("play", &PhMediaPlayerComponent2d::play)
      .method("pause", &PhMediaPlayerComponent2d::pause)
      .method("stop", &PhMediaPlayerComponent2d::stop)
      .method("seek", &PhMediaPlayerComponent2d::seek);
}
