#include "PhMaterial3d.hpp"
#include "PhEngine.hpp"
#include "PhGpuCommandBuffer.hpp"
#include "PhGpuDevice.hpp"
#include "PhGpuPipeline.hpp"
#include "PhGpuSampler.hpp"
#include "PhGpuShader.hpp"
#include "PhGpuTexture.hpp"
#include "PhGraphicsServer.hpp"
#include "PhMesh3d.hpp"
#include "PhTexture.hpp"
#include <iostream>
#include <unordered_map>

struct PhMaterial3d::Impl {
  std::unique_ptr<PhGpuShader> gpuShader; // owned when created via loadShader()
  std::shared_ptr<PhGpuPipeline> pipeline;

  std::unordered_map<std::string, std::shared_ptr<PhTexture>> textures;
  std::unordered_map<std::string, float> floatParams;
  std::unordered_map<std::string, PhVector4f> vectorParams;
  std::unordered_map<std::string, PhColor> colorParams;
  std::unordered_map<std::string, PhMatrix4f> matrixParams;
};

PhMaterial3d::PhMaterial3d() : _impl(std::make_unique<Impl>()) {}

PhMaterial3d::~PhMaterial3d() = default;

bool PhMaterial3d::loadShader(const std::string &vertSpvPath,
                               const std::string &fragSpvPath) {
  auto *gs = PhEngine::getInstance().getServer<PhGraphicsServer>();
  if (!gs || !gs->getDevice()) {
    std::cerr << "PhMaterial3d::loadShader: no GPU device available." << std::endl;
    return false;
  }
  auto *device = gs->getDevice();

  // --- Shader ---
  auto gpuShader = device->newShader();
  if (!gpuShader->loadVertexSpirvFromFile(vertSpvPath) ||
      !gpuShader->loadFragmentSpirvFromFile(fragSpvPath)) {
    std::cerr << "PhMaterial3d::loadShader: failed to load SPIR-V: "
              << vertSpvPath << " / " << fragSpvPath << std::endl;
    return false;
  }
  gpuShader->setVertexUniformBufferCount(1); // TransformBlock (MVP)
  gpuShader->setFragmentSamplerCount(1);     // colorTexture
  if (!gpuShader->create() || !gpuShader->isValid()) {
    std::cerr << "PhMaterial3d::loadShader: failed to create shader." << std::endl;
    return false;
  }

  // --- Pipeline (standard PhMesh3d::Vertex layout) ---
  auto pipeline = device->newPipeline();

  PhGpuGraphicsPipelineDesc desc;
  desc.shader = gpuShader.get();
  desc.topology = PhGpuPrimitiveTopology::TriangleList;

  PhGpuVertexBinding binding0;
  binding0.binding = 0;
  binding0.stride = sizeof(PhMesh3d::Vertex); // 48 bytes
  binding0.inputRate = PhGpuVertexInputRate::Vertex;
  desc.vertexBindings.push_back(binding0);

  PhGpuVertexAttribute posAttr;
  posAttr.location = 0;
  posAttr.binding = 0;
  posAttr.format = PhGpuVertexFormat::Float3;
  posAttr.offset = offsetof(PhMesh3d::Vertex, position);
  desc.vertexAttributes.push_back(posAttr);

  PhGpuVertexAttribute normalAttr;
  normalAttr.location = 1;
  normalAttr.binding = 0;
  normalAttr.format = PhGpuVertexFormat::Float3;
  normalAttr.offset = offsetof(PhMesh3d::Vertex, normal);
  desc.vertexAttributes.push_back(normalAttr);

  PhGpuVertexAttribute colorAttr;
  colorAttr.location = 2;
  colorAttr.binding = 0;
  colorAttr.format = PhGpuVertexFormat::Float4;
  colorAttr.offset = offsetof(PhMesh3d::Vertex, color);
  desc.vertexAttributes.push_back(colorAttr);

  PhGpuVertexAttribute texCoordAttr;
  texCoordAttr.location = 3;
  texCoordAttr.binding = 0;
  texCoordAttr.format = PhGpuVertexFormat::Float2;
  texCoordAttr.offset = offsetof(PhMesh3d::Vertex, texCoord);
  desc.vertexAttributes.push_back(texCoordAttr);

  desc.colorAttachmentFormats.push_back(PhGpuTextureFormat::RGBA8);

  pipeline->setDescriptor(desc);
  if (!pipeline->create()) {
    std::cerr << "PhMaterial3d::loadShader: failed to create pipeline." << std::endl;
    return false;
  }

  _impl->gpuShader = std::move(gpuShader);
  _impl->pipeline = std::move(pipeline);
  return true;
}

void PhMaterial3d::setShader(std::shared_ptr<PhGpuPipeline> pipeline) {
  _impl->pipeline = pipeline;
}

std::shared_ptr<PhGpuPipeline> PhMaterial3d::getShader() const {
  return _impl->pipeline;
}

void PhMaterial3d::setTexture(const std::string &name,
                               std::shared_ptr<PhTexture> texture) {
  _impl->textures[name] = texture;
}

std::shared_ptr<PhTexture>
PhMaterial3d::getTexture(const std::string &name) const {
  auto it = _impl->textures.find(name);
  if (it != _impl->textures.end()) {
    return it->second;
  }
  return nullptr;
}

void PhMaterial3d::setFloat(const std::string &name, float value) {
  _impl->floatParams[name] = value;
}

float PhMaterial3d::getFloat(const std::string &name) const {
  auto it = _impl->floatParams.find(name);
  if (it != _impl->floatParams.end()) {
    return it->second;
  }
  return 0.0f;
}

void PhMaterial3d::setVector(const std::string &name,
                              const PhVector4f &value) {
  _impl->vectorParams[name] = value;
}

PhVector4f PhMaterial3d::getVector(const std::string &name) const {
  auto it = _impl->vectorParams.find(name);
  if (it != _impl->vectorParams.end()) {
    return it->second;
  }
  return PhVector4f(0.0f, 0.0f, 0.0f, 0.0f);
}

void PhMaterial3d::setColor(const std::string &name, const PhColor &value) {
  _impl->colorParams[name] = value;
}

PhColor PhMaterial3d::getColor(const std::string &name) const {
  auto it = _impl->colorParams.find(name);
  if (it != _impl->colorParams.end()) {
    return it->second;
  }
  return PhColor(0.0f, 0.0f, 0.0f, 1.0f);
}

void PhMaterial3d::setMatrix(const std::string &name, const PhMatrix4f &value) {
  _impl->matrixParams[name] = value;
}

PhMatrix4f PhMaterial3d::getMatrix(const std::string &name) const {
  auto it = _impl->matrixParams.find(name);
  if (it != _impl->matrixParams.end()) {
    return it->second;
  }
  return PhMatrix4f::Identity();
}

void PhMaterial3d::bind(PhGpuCommandBuffer &commandBuffer) {
  // Bind graphics pipeline if available
  if (_impl->pipeline) {
    commandBuffer.bindGraphicsPipeline(*(_impl->pipeline));
  }

  // Bind textures by well-known name → slot mapping
  // slot 0: "colorTexture"  (matches mesh.frag layout(set=2, binding=0))
  auto bindAt = [&](const std::string &name, uint32_t slot) {
    auto it = _impl->textures.find(name);
    if (it == _impl->textures.end()) return;
    auto &texture = it->second;
    if (texture && texture->isGpuReady()) {
      auto *gpuTexture = texture->getGpuTexture();
      auto *gpuSampler = texture->getGpuSampler();
      if (gpuTexture && gpuSampler) {
        commandBuffer.bindFragmentSampler(slot, *gpuTexture, *gpuSampler);
      }
    }
  };

  bindAt("colorTexture", 0);
}
