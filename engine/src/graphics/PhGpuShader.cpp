#include "PhGpuShader.hpp"
#include "PhByteArray.hpp"
#include "PhReflection.hpp"
#include <SDL3/SDL.h>
#include <SDL3/SDL_gpu.h>
#include <iostream>
#include <string>

struct PhGpuShader::Impl {
  SDL_GPUDevice *device = nullptr;
  SDL_GPUShader *vertexShader = nullptr;
  SDL_GPUShader *fragmentShader = nullptr;

  // Configuration data
  PhByteArray vertexSpirv;
  PhByteArray fragmentSpirv;
  std::string vertexEntryPoint = "main";
  std::string fragmentEntryPoint = "main";

  // Resource counts
  uint32_t numVertexUniformBuffers = 0;
  uint32_t numFragmentUniformBuffers = 0;
  uint32_t numFragmentSamplers = 0;
};

PhGpuShader::PhGpuShader() : _impl(std::make_unique<Impl>()) {}

PhGpuShader::~PhGpuShader() { destroy(); }

PhGpuShader::PhGpuShader(PhGpuShader &&) noexcept = default;
PhGpuShader &PhGpuShader::operator=(PhGpuShader &&) noexcept = default;

void PhGpuShader::destroy() {
  if (_impl->device) {
    if (_impl->vertexShader) {
      SDL_ReleaseGPUShader(_impl->device, _impl->vertexShader);
      _impl->vertexShader = nullptr;
    }
    if (_impl->fragmentShader) {
      SDL_ReleaseGPUShader(_impl->device, _impl->fragmentShader);
      _impl->fragmentShader = nullptr;
    }
  }
  _impl->device = nullptr;
}

bool PhGpuShader::isValid() const {
  return _impl->vertexShader != nullptr && _impl->fragmentShader != nullptr;
}

bool PhGpuShader::hasStage(PhGpuShaderStage stage) const {
  switch (stage) {
  case PhGpuShaderStage::Vertex:
    return _impl->vertexShader != nullptr;
  case PhGpuShaderStage::Fragment:
    return _impl->fragmentShader != nullptr;
  case PhGpuShaderStage::Compute:
    return false; // Not yet supported
  default:
    return false;
  }
}

bool PhGpuShader::loadVertexSpirv(const PhByteArray &spirv,
                                   const std::string &entryPoint) {
  if (spirv.empty()) {
    std::cerr << "Error: Vertex SPIR-V data is empty." << std::endl;
    return false;
  }
  _impl->vertexSpirv = spirv;
  _impl->vertexEntryPoint = entryPoint;
  return true;
}

bool PhGpuShader::loadFragmentSpirv(const PhByteArray &spirv,
                                     const std::string &entryPoint) {
  if (spirv.empty()) {
    std::cerr << "Error: Fragment SPIR-V data is empty." << std::endl;
    return false;
  }
  _impl->fragmentSpirv = spirv;
  _impl->fragmentEntryPoint = entryPoint;
  return true;
}

bool PhGpuShader::loadVertexSpirvFromFile(const std::string &path,
                                           const std::string &entryPoint) {
  size_t size;
  void *code = SDL_LoadFile(path.c_str(), &size);
  if (!code) {
    std::cerr << "Error: Failed to load vertex shader file: " << path << " - "
              << SDL_GetError() << std::endl;
    return false;
  }

  PhByteArray spirv(static_cast<const uint8_t *>(code), size);
  SDL_free(code);

  return loadVertexSpirv(spirv, entryPoint);
}

bool PhGpuShader::loadFragmentSpirvFromFile(const std::string &path,
                                             const std::string &entryPoint) {
  size_t size;
  void *code = SDL_LoadFile(path.c_str(), &size);
  if (!code) {
    std::cerr << "Error: Failed to load fragment shader file: " << path << " - "
              << SDL_GetError() << std::endl;
    return false;
  }

  PhByteArray spirv(static_cast<const uint8_t *>(code), size);
  SDL_free(code);

  return loadFragmentSpirv(spirv, entryPoint);
}

void PhGpuShader::setVertexUniformBufferCount(uint32_t count) {
  _impl->numVertexUniformBuffers = count;
}

void PhGpuShader::setFragmentUniformBufferCount(uint32_t count) {
  _impl->numFragmentUniformBuffers = count;
}

void PhGpuShader::setFragmentSamplerCount(uint32_t count) {
  _impl->numFragmentSamplers = count;
}

bool PhGpuShader::create() {
  if (!_impl->device) {
    std::cerr << "Error: PhGpuShader has no associated device." << std::endl;
    return false;
  }

  if (_impl->vertexShader || _impl->fragmentShader) {
    std::cerr << "Error: Shader already created." << std::endl;
    return false;
  }

  if (_impl->vertexSpirv.empty()) {
    std::cerr << "Error: Vertex shader SPIR-V is empty." << std::endl;
    return false;
  }

  if (_impl->fragmentSpirv.empty()) {
    std::cerr << "Error: Fragment shader SPIR-V is empty." << std::endl;
    return false;
  }

  // Create vertex shader
  SDL_GPUShaderCreateInfo vertexCreateInfo{};
  vertexCreateInfo.code = _impl->vertexSpirv.data();
  vertexCreateInfo.code_size = _impl->vertexSpirv.size();
  vertexCreateInfo.entrypoint = _impl->vertexEntryPoint.c_str();
  vertexCreateInfo.format = SDL_GPU_SHADERFORMAT_SPIRV;
  vertexCreateInfo.stage = SDL_GPU_SHADERSTAGE_VERTEX;
  vertexCreateInfo.num_samplers = 0;
  vertexCreateInfo.num_storage_textures = 0;
  vertexCreateInfo.num_storage_buffers = 0;
  vertexCreateInfo.num_uniform_buffers = _impl->numVertexUniformBuffers;
  vertexCreateInfo.props = 0;

  _impl->vertexShader =
      SDL_CreateGPUShader(_impl->device, &vertexCreateInfo);
  if (!_impl->vertexShader) {
    std::cerr << "Error: Failed to create vertex shader: " << SDL_GetError()
              << std::endl;
    return false;
  }

  // Create fragment shader
  SDL_GPUShaderCreateInfo fragmentCreateInfo{};
  fragmentCreateInfo.code = _impl->fragmentSpirv.data();
  fragmentCreateInfo.code_size = _impl->fragmentSpirv.size();
  fragmentCreateInfo.entrypoint = _impl->fragmentEntryPoint.c_str();
  fragmentCreateInfo.format = SDL_GPU_SHADERFORMAT_SPIRV;
  fragmentCreateInfo.stage = SDL_GPU_SHADERSTAGE_FRAGMENT;
  fragmentCreateInfo.num_samplers = _impl->numFragmentSamplers;
  fragmentCreateInfo.num_storage_textures = 0;
  fragmentCreateInfo.num_storage_buffers = 0;
  fragmentCreateInfo.num_uniform_buffers = _impl->numFragmentUniformBuffers;
  fragmentCreateInfo.props = 0;

  _impl->fragmentShader =
      SDL_CreateGPUShader(_impl->device, &fragmentCreateInfo);
  if (!_impl->fragmentShader) {
    std::cerr << "Error: Failed to create fragment shader: " << SDL_GetError()
              << std::endl;
    SDL_ReleaseGPUShader(_impl->device, _impl->vertexShader);
    _impl->vertexShader = nullptr;
    return false;
  }

  return true;
}

void PhGpuShader::initInternal(void *device, void *vertexShader,
                                void *fragmentShader) {
  _impl->device = static_cast<SDL_GPUDevice *>(device);
  _impl->vertexShader = static_cast<SDL_GPUShader *>(vertexShader);
  _impl->fragmentShader = static_cast<SDL_GPUShader *>(fragmentShader);
}

void *PhGpuShader::nativeVertexShader() const { return _impl->vertexShader; }

void *PhGpuShader::nativeFragmentShader() const {
  return _impl->fragmentShader;
}

PH_REGISTRATION {
  PhType<PhGpuShader>("PhGpuShader")
      .constructor<>()
      .method("destroy", &PhGpuShader::destroy)
      .method("isValid", &PhGpuShader::isValid);
}
