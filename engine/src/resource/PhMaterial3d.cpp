#include "PhMaterial3d.hpp"
#include "PhGpuCommandBuffer.hpp"
#include "PhGpuPipeline.hpp"
#include "PhGpuTexture.hpp"
#include <iostream>
#include <unordered_map>

struct PhMaterial3d::Impl {
  std::shared_ptr<PhGpuPipeline> shader;

  std::unordered_map<std::string, std::shared_ptr<PhGpuTexture>> textures;
  std::unordered_map<std::string, float> floatParams;
  std::unordered_map<std::string, PhVector4f> vectorParams;
  std::unordered_map<std::string, PhColor> colorParams;
  std::unordered_map<std::string, PhMatrix4f> matrixParams;
};

PhMaterial3d::PhMaterial3d() : _impl(std::make_unique<Impl>()) {}

PhMaterial3d::~PhMaterial3d() = default;

void PhMaterial3d::setShader(std::shared_ptr<PhGpuPipeline> pipeline) {
  _impl->shader = pipeline;
}

std::shared_ptr<PhGpuPipeline> PhMaterial3d::getShader() const {
  return _impl->shader;
}

void PhMaterial3d::setTexture(const std::string &name,
                               std::shared_ptr<PhGpuTexture> texture) {
  _impl->textures[name] = texture;
}

std::shared_ptr<PhGpuTexture>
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
  if (!_impl->shader) {
    std::cerr << "Material has no shader pipeline." << std::endl;
    return;
  }

  // Bind graphics pipeline
  commandBuffer.bindGraphicsPipeline(*(_impl->shader));

  // TODO: Bind textures and parameters
  // This will require implementing uniform buffer support or push constants
  // For now, we just bind the pipeline
}
