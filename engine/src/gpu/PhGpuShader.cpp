#include "gpu/PhGpuShader.hpp"

#include "core/PhByteArray.hpp"
#include "core/PhLog.hpp"
#include "os/PhFile.hpp"
#include "reflection/PhReflection.hpp"

#include <string>
#include <string_view>

#include <SDL3/SDL_gpu.h>

struct PhGpuShader::Impl {
  std::weak_ptr<SDL_GPUDevice> device;
  SDL_GPUShader *vertexShader = nullptr;
  SDL_GPUShader *fragmentShader = nullptr;

  PhByteArray vertexCode;
  PhByteArray fragmentCode;
  std::string vertexEntryPoint = "main";
  std::string fragmentEntryPoint = "main";

  uint32_t numVertexUniformBuffers = 0;
  uint32_t numFragmentUniformBuffers = 0;
  uint32_t numFragmentSamplers = 0;
  uint32_t numVertexSamplers = 0;
  uint32_t numVertexStorageBuffers = 0;
  uint32_t numFragmentStorageBuffers = 0;
};

PhGpuShader::PhGpuShader() : _impl(std::make_unique<Impl>()) {}

PhGpuShader::~PhGpuShader() { destroy(); }

PhGpuShader::PhGpuShader(PhGpuShader &&) noexcept = default;
PhGpuShader &PhGpuShader::operator=(PhGpuShader &&) noexcept = default;

void PhGpuShader::destroy() {
  const std::shared_ptr<SDL_GPUDevice> gpu = _impl->device.lock();
  if (gpu.get()) {
    if (_impl->vertexShader) {
      SDL_ReleaseGPUShader(gpu.get(), _impl->vertexShader);
      _impl->vertexShader = nullptr;
    }
    if (_impl->fragmentShader) {
      SDL_ReleaseGPUShader(gpu.get(), _impl->fragmentShader);
      _impl->fragmentShader = nullptr;
    }
  }
  _impl->device.reset();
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

bool PhGpuShader::loadVertexBytecode(const PhByteArray &bytecode,
                                     const std::string &entryPoint) {
  if (bytecode.empty())
    return false;
  _impl->vertexCode = bytecode;
  _impl->vertexEntryPoint = entryPoint;
  return true;
}

bool PhGpuShader::loadFragmentBytecode(const PhByteArray &bytecode,
                                       const std::string &entryPoint) {
  if (bytecode.empty())
    return false;
  _impl->fragmentCode = bytecode;
  _impl->fragmentEntryPoint = entryPoint;
  return true;
}

static std::string resolveShaderPathForBackend(const std::string &path) {
  constexpr std::string_view spirvExtension = ".spv";
  if (path.size() >= spirvExtension.size() &&
      path.compare(path.size() - spirvExtension.size(), spirvExtension.size(),
                   spirvExtension) == 0) {
#if defined(_WIN32)
    return path.substr(0, path.size() - spirvExtension.size()) + ".dxil";
#elif defined(__APPLE__)
    return path.substr(0, path.size() - spirvExtension.size()) + ".msl";
#endif
  }
  return path;
}

static std::string
resolveShaderEntryPointForBackend(const std::string &entryPoint) {
#if defined(__APPLE__)
  if (entryPoint == "main")
    return "main0";
#endif
  return entryPoint;
}

static bool readShaderBytes(const std::string &path, PhByteArray &out) {
  const std::string resolvedPath = resolveShaderPathForBackend(path);
  PhFile file(resolvedPath);
  if (!file.open(PhFile::ReadOnly)) {
    PH_LOG_ERROR("Failed to open shader '{}'", resolvedPath);
    return false;
  }
  const auto bytes = file.readAllBytes();
  out = PhByteArray(bytes.data(), bytes.size());
  return true;
}

bool PhGpuShader::loadVertexBytecodeFromFile(const std::string &path,
                                             const std::string &entryPoint) {
  PhByteArray bytecode;
  return readShaderBytes(path, bytecode) &&
         loadVertexBytecode(bytecode,
                            resolveShaderEntryPointForBackend(entryPoint));
}

bool PhGpuShader::loadFragmentBytecodeFromFile(const std::string &path,
                                               const std::string &entryPoint) {
  PhByteArray bytecode;
  return readShaderBytes(path, bytecode) &&
         loadFragmentBytecode(bytecode,
                              resolveShaderEntryPointForBackend(entryPoint));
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

void PhGpuShader::setVertexSamplerCount(uint32_t count) {
  _impl->numVertexSamplers = count;
}

void PhGpuShader::setVertexStorageBufferCount(uint32_t count) {
  _impl->numVertexStorageBuffers = count;
}

void PhGpuShader::setFragmentStorageBufferCount(uint32_t count) {
  _impl->numFragmentStorageBuffers = count;
}

bool PhGpuShader::create() {
  const std::shared_ptr<SDL_GPUDevice> gpu = _impl->device.lock();
  if (!gpu)
    return false;

  if (_impl->vertexShader || _impl->fragmentShader)
    return false;

  if (_impl->vertexCode.empty())
    return false;

  if (_impl->fragmentCode.empty())
    return false;

#if defined(__APPLE__)
  constexpr SDL_GPUShaderFormat shaderFormat = SDL_GPU_SHADERFORMAT_MSL;
#elif defined(_WIN32)
  constexpr SDL_GPUShaderFormat shaderFormat = SDL_GPU_SHADERFORMAT_DXIL;
#else
  constexpr SDL_GPUShaderFormat shaderFormat = SDL_GPU_SHADERFORMAT_SPIRV;
#endif

  SDL_GPUShaderCreateInfo vertexCreateInfo{};
  vertexCreateInfo.code = _impl->vertexCode.data();
  vertexCreateInfo.code_size = _impl->vertexCode.size();
  vertexCreateInfo.entrypoint = _impl->vertexEntryPoint.c_str();
  vertexCreateInfo.format = shaderFormat;
  vertexCreateInfo.stage = SDL_GPU_SHADERSTAGE_VERTEX;
  vertexCreateInfo.num_samplers = _impl->numVertexSamplers;
  vertexCreateInfo.num_storage_textures = 0;
  vertexCreateInfo.num_storage_buffers = _impl->numVertexStorageBuffers;
  vertexCreateInfo.num_uniform_buffers = _impl->numVertexUniformBuffers;
  vertexCreateInfo.props = 0;

  _impl->vertexShader = SDL_CreateGPUShader(gpu.get(), &vertexCreateInfo);
  if (!_impl->vertexShader) {
    PH_LOG_ERROR("Failed to create vertex shader: {}", SDL_GetError());
    return false;
  }

  SDL_GPUShaderCreateInfo fragmentCreateInfo{};
  fragmentCreateInfo.code = _impl->fragmentCode.data();
  fragmentCreateInfo.code_size = _impl->fragmentCode.size();
  fragmentCreateInfo.entrypoint = _impl->fragmentEntryPoint.c_str();
  fragmentCreateInfo.format = shaderFormat;
  fragmentCreateInfo.stage = SDL_GPU_SHADERSTAGE_FRAGMENT;
  fragmentCreateInfo.num_samplers = _impl->numFragmentSamplers;
  fragmentCreateInfo.num_storage_textures = 0;
  fragmentCreateInfo.num_storage_buffers = _impl->numFragmentStorageBuffers;
  fragmentCreateInfo.num_uniform_buffers = _impl->numFragmentUniformBuffers;
  fragmentCreateInfo.props = 0;

  _impl->fragmentShader = SDL_CreateGPUShader(gpu.get(), &fragmentCreateInfo);
  if (!_impl->fragmentShader) {
    PH_LOG_ERROR("Failed to create fragment shader: {}", SDL_GetError());
    SDL_ReleaseGPUShader(gpu.get(), _impl->vertexShader);
    _impl->vertexShader = nullptr;
    return false;
  }

  return true;
}

void PhGpuShader::initInternal(const std::weak_ptr<SDL_GPUDevice> &device,
                               void *vertexShader, void *fragmentShader) {
  _impl->device = device;
  _impl->vertexShader = static_cast<SDL_GPUShader *>(vertexShader);
  _impl->fragmentShader = static_cast<SDL_GPUShader *>(fragmentShader);
}

void *PhGpuShader::nativeVertexShader() const { return _impl->vertexShader; }

void *PhGpuShader::nativeFragmentShader() const {
  return _impl->fragmentShader;
}

PH_REGISTRATION {
  PhType<PhGpuShader>("GpuShader")
      .module("Gpu")
      .constructor<>()
      .method("destroy", &PhGpuShader::destroy)
      .method("isValid", &PhGpuShader::isValid);
}
