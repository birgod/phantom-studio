#include "PhSpriteRendererComponent2d.hpp"
#include "PhAssetServer.hpp"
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
#include "PhImageTexture.hpp"
#include "PhNode2d.hpp"
#include "PhReflection.hpp"
#include "PhResourceServer.hpp"
#include "PhTexture.hpp"
#include "PhTypeInfo.hpp"
#include "PhTypeRegistry.hpp"
#include <cstring>

struct SpriteVertex {
  float x, y;
  float u, v;
};
static_assert(sizeof(SpriteVertex) == 16);

struct SpriteVertUniform {
  float mvp[16];
};
static_assert(sizeof(SpriteVertUniform) == 64);

struct SpriteFragUniform {
  float tint[4];
  int flags[4]; // flags[0]: hasTexture
};
static_assert(sizeof(SpriteFragUniform) == 32);

struct PhSpriteRendererComponent2d::Impl {
  PhTexture *texture = nullptr;
  std::shared_ptr<PhTexture> ownedTexture;
  std::string textureAssetPath;
  PhColor tint{1.0f, 1.0f, 1.0f, 1.0f};
  bool flipH = false;
  bool flipV = false;
  bool uvDirty = false;

  std::unique_ptr<PhGpuShader> gpuShader;
  std::unique_ptr<PhGpuBuffer> vertexBuffer;
  std::unique_ptr<PhGpuBuffer> indexBuffer;
  std::shared_ptr<PhGpuPipeline> pipeline;

  // 1x1 white fallback texture when no texture is set
  std::unique_ptr<PhGpuTexture> defaultTexture;
  std::unique_ptr<PhGpuSampler> defaultSampler;
};

PhSpriteRendererComponent2d::PhSpriteRendererComponent2d()
    : _impl(std::make_unique<Impl>()) {}

PhSpriteRendererComponent2d::~PhSpriteRendererComponent2d() = default;

void PhSpriteRendererComponent2d::setTexture(PhTexture *tex) {
  if (_impl->ownedTexture)
    _impl->ownedTexture->disabled();
  _impl->ownedTexture.reset();
  _impl->texture = tex;
}

void PhSpriteRendererComponent2d::setOwnedTexture(
    std::shared_ptr<PhTexture> tex) {
  if (_impl->ownedTexture)
    _impl->ownedTexture->disabled();
  _impl->ownedTexture = tex;
  _impl->texture = tex.get();
  if (_impl->ownedTexture)
    _impl->ownedTexture->enabled();
}
PhTexture *PhSpriteRendererComponent2d::getTexture() const {
  return _impl->texture;
}

std::shared_ptr<PhTexture>
PhSpriteRendererComponent2d::getOwnedTextureShared() const {
  return _impl->ownedTexture;
}

void PhSpriteRendererComponent2d::setTextureAssetPath(const std::string &path) {
  _impl->textureAssetPath = path;
}
const std::string &PhSpriteRendererComponent2d::getTextureAssetPath() const {
  return _impl->textureAssetPath;
}

void PhSpriteRendererComponent2d::setTint(const PhColor &tint) {
  _impl->tint = tint;
}
PhColor PhSpriteRendererComponent2d::getTint() const { return _impl->tint; }

void PhSpriteRendererComponent2d::setFlipHorizontal(bool flip) {
  if (_impl->flipH == flip)
    return;
  _impl->flipH = flip;
  _impl->uvDirty = true;
}
bool PhSpriteRendererComponent2d::isFlipHorizontal() const {
  return _impl->flipH;
}

void PhSpriteRendererComponent2d::setFlipVertical(bool flip) {
  if (_impl->flipV == flip)
    return;
  _impl->flipV = flip;
  _impl->uvDirty = true;
}
bool PhSpriteRendererComponent2d::isFlipVertical() const {
  return _impl->flipV;
}

bool PhSpriteRendererComponent2d::ensureDefaultTexture() {
  if (_impl->defaultTexture && _impl->defaultTexture->isValid())
    return true;

  auto *gs = PhEngine::getInstance().getSubsystem<PhGpuServer>();
  if (!gs || !gs->getDevice())
    return false;
  auto *device = gs->getDevice();

  auto tex = device->newTexture();
  tex->setType(PhGpuTextureType::Texture2D);
  tex->setFormat(PhGpuTextureFormat::RGBA8);
  tex->setUsage(PhGpuTextureUsage::Sampler);
  tex->setSize(1, 1);
  tex->setMipLevels(1);
  if (!tex->create())
    return false;

  PhImage white(1, 1, PhImage::Format::RGBA8);
  white.fill(255, 255, 255, 255);

  auto cmd = device->acquireCommandBuffer();
  if (!cmd)
    return false;
  tex->uploadFromImage(*cmd, white);
  cmd->submit();

  auto sampler = device->newSampler();
  sampler->setMinFilter(PhGpuSamplerFilter::Nearest);
  sampler->setMagFilter(PhGpuSamplerFilter::Nearest);
  sampler->setAddressModeU(PhGpuSamplerAddressMode::ClampToEdge);
  sampler->setAddressModeV(PhGpuSamplerAddressMode::ClampToEdge);
  sampler->setAddressModeW(PhGpuSamplerAddressMode::ClampToEdge);
  if (!sampler->create())
    return false;

  _impl->defaultTexture = std::move(tex);
  _impl->defaultSampler = std::move(sampler);
  return true;
}

bool PhSpriteRendererComponent2d::ensurePipeline() {
  if (_impl->pipeline)
    return true;

  auto *gs = PhEngine::getInstance().getSubsystem<PhGpuServer>();
  if (!gs || !gs->getDevice())
    return false;
  auto *device = gs->getDevice();

  auto shader = device->newShader();
  if (!shader->loadVertexBytecodeFromFile("exe://shader/sprite.vert.spv") ||
      !shader->loadFragmentBytecodeFromFile("exe://shader/sprite.frag.spv")) {
    return false;
  }
  shader->setVertexUniformBufferCount(1);   // set=1: mvp
  shader->setFragmentSamplerCount(1);       // set=2: colorMap
  shader->setFragmentUniformBufferCount(1); // set=3: material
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

  // Unit quad (0,0)-(1,1), Y-down; V is flipped (1 at top, 0 at bottom)
  // because the SDL3 GPU backend uses V=0 at the bottom of the texture.
  SpriteVertex vertices[4] = {
      {0.0f, 0.0f, 0.0f, 1.0f}, // top-left
      {1.0f, 0.0f, 1.0f, 1.0f}, // top-right
      {1.0f, 1.0f, 1.0f, 0.0f}, // bottom-right
      {0.0f, 1.0f, 0.0f, 0.0f}, // bottom-left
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
  // The buffer above holds unflipped UVs; sync it when flips are already set
  // (pipeline recreation after onStop).
  _impl->uvDirty = _impl->flipH || _impl->flipV;
  return true;
}

void PhSpriteRendererComponent2d::updateTextures() {
  if (_impl->texture)
    _impl->texture->update();
}

void PhSpriteRendererComponent2d::render2d(PhGpuCommandBuffer &cb,
                                           const PhMatrix4f &ortho) {
  if (!ensurePipeline())
    return;

  auto *node = getNode();
  if (!node)
    return;

  // Rebuild vertex data only when a flip flag changed: the buffer upload is a
  // synchronous GPU round-trip, far too heavy for every frame, and skipping
  // the rebuild on flips returning to false left the quad stuck flipped.
  // Base V is already inverted (1 at top, 0 at bottom); flipV restores the
  // natural V=0-at-top convention, effectively flipping the image.
  if (_impl->uvDirty) {
    const float u0 = _impl->flipH ? 1.0f : 0.0f;
    const float u1 = _impl->flipH ? 0.0f : 1.0f;
    const float v0 = _impl->flipV ? 0.0f : 1.0f; // top of quad
    const float v1 = _impl->flipV ? 1.0f : 0.0f; // bottom of quad
    SpriteVertex vertices[4] = {
        {0.0f, 0.0f, u0, v0},
        {1.0f, 0.0f, u1, v0},
        {1.0f, 1.0f, u1, v1},
        {0.0f, 1.0f, u0, v1},
    };
    if (_impl->vertexBuffer->update(PhByteArray(
            reinterpret_cast<const uint8_t *>(vertices), sizeof(vertices))))
      _impl->uvDirty = false;
  }

  PhMatrix4f mvp = ortho * node->getRenderMatrix();

  cb.bindGraphicsPipeline(*_impl->pipeline);
  cb.bindVertexBuffer(0, *_impl->vertexBuffer, 0);
  cb.bindIndexBuffer(*_impl->indexBuffer, 0, true);

  SpriteVertUniform vert{};
  std::memcpy(vert.mvp, mvp.data(), sizeof(float) * 16);
  cb.pushVertexUniformData(
      0, PhByteArray(reinterpret_cast<const uint8_t *>(&vert), sizeof(vert)));

  // getGpuTexture/Sampler trigger lazy GPU upload if needed
  PhGpuTexture *bindTex = nullptr;
  PhGpuSampler *bindSampler = nullptr;
  bool hasTexture = false;

  if (_impl->texture) {
    bindTex = _impl->texture->getGpuTexture();
    bindSampler = _impl->texture->getGpuSampler();
    hasTexture =
        bindTex && bindTex->isValid() && bindSampler && bindSampler->isValid();
  }
  if (!hasTexture && ensureDefaultTexture()) {
    bindTex = _impl->defaultTexture.get();
    bindSampler = _impl->defaultSampler.get();
  }

  if (bindTex && bindSampler)
    cb.bindFragmentSampler(0, *bindTex, *bindSampler);

  float opacity = node->opacity();
  SpriteFragUniform frag{};
  frag.tint[0] = _impl->tint.r * opacity;
  frag.tint[1] = _impl->tint.g * opacity;
  frag.tint[2] = _impl->tint.b * opacity;
  frag.tint[3] = _impl->tint.a * opacity;
  frag.flags[0] = hasTexture ? 1 : 0;
  cb.pushFragmentUniformData(
      0, PhByteArray(reinterpret_cast<const uint8_t *>(&frag), sizeof(frag)));

  cb.drawIndexed(6, 1, 0, 0, 0);
}

// Resolve the texture from the serialized asset path. Driven by reflection-set
// state so the scene archive needs no sprite-specific code.
void PhSpriteRendererComponent2d::onLoad() {
  if (!_impl->ownedTexture && !_impl->textureAssetPath.empty()) {
    auto *as = PhEngine::getInstance().getSubsystem<PhAssetServer>();
    if (as) {
      if (const PhAsset *asset = as->getByPath(_impl->textureAssetPath)) {
        auto *baseTexType = PhTypeRegistry::getType<PhTexture>();
        auto *assetTypeInfo = PhTypeRegistry::getTypeByName(asset->typeName);
        auto *rs = PhEngine::getInstance().getSubsystem<PhResourceServer>();
        if (assetTypeInfo && baseTexType &&
            assetTypeInfo->isDerivedFrom(baseTexType)) {
          if (rs && as->openAsset(_impl->textureAssetPath, rs)) {
            if (auto texture = std::dynamic_pointer_cast<PhTexture>(
                    rs->getById(asset->id)))
              _impl->ownedTexture = texture;
          }
        } else {
          auto image = std::make_shared<PhImage>();
          if (image->load(PhAssetServer::resolveSource(*asset).c_str()) &&
              image->isValid()) {
            auto texture = std::make_shared<PhImageTexture>();
            texture->setImage(image);
            _impl->ownedTexture = texture;
          }
        }
      }
    }
  }
  if (_impl->ownedTexture) {
    _impl->texture = _impl->ownedTexture.get();
    _impl->ownedTexture->enabled();
  }
}

void PhSpriteRendererComponent2d::onUnload() {
  if (_impl->ownedTexture)
    _impl->ownedTexture->disabled();
}

void PhSpriteRendererComponent2d::onStart() {}

void PhSpriteRendererComponent2d::onStop() {
  _impl->pipeline.reset();
  _impl->gpuShader.reset();
  _impl->vertexBuffer.reset();
  _impl->indexBuffer.reset();
  _impl->defaultTexture.reset();
  _impl->defaultSampler.reset();
}

PH_REGISTRATION {
  PhType<PhSpriteRendererComponent2d>("PhSpriteRendererComponent2d")
      .constructor<>()
      .base_class<PhComponent2d>()
      .type_meta("nodePreset", "Sprite")
      .type_meta("presetCategory", "2D")
      .property("textureAssetPath",
                &PhSpriteRendererComponent2d::getTextureAssetPath,
                &PhSpriteRendererComponent2d::setTextureAssetPath)
      .property_meta("editorVisible", false)
      .property(
          "tint",
          [](const PhSpriteRendererComponent2d &s) { return s.getTint(); },
          [](PhSpriteRendererComponent2d &s, const PhColor &v) {
            s.setTint(v);
          })
      .property(
          "flipHorizontal",
          [](const PhSpriteRendererComponent2d &s) {
            return s.isFlipHorizontal();
          },
          [](PhSpriteRendererComponent2d &s, bool v) {
            s.setFlipHorizontal(v);
          })
      .property(
          "flipVertical",
          [](const PhSpriteRendererComponent2d &s) {
            return s.isFlipVertical();
          },
          [](PhSpriteRendererComponent2d &s, bool v) { s.setFlipVertical(v); });
}
