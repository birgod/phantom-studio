#include "PhSpoutBridge.hpp"

#include <PhEngine.hpp>
#include <core/PhLog.hpp>
#include <gpu/PhGpuDevice.hpp>
#include <gpu/PhGpuServer.hpp>

#include <dxgi1_6.h>

using Microsoft::WRL::ComPtr;

namespace {

// The key both sides take and give back. SDL's patch uses 0, so this does.
constexpr UINT64 kMutexKey = 0;

PhGpuDevice *engineDevice() {
  auto *gs = PhEngine::getInstance().findSubsystem<PhGpuServer>();
  return gs ? gs->getDevice() : nullptr;
}

} // namespace

bool PhSpoutD3D11::available() { return unavailableReason().empty(); }

std::string PhSpoutD3D11::unavailableReason() {
  if (!PhGpuTexture::supportsExternal())
    return "this build's SDL cannot open shared textures";
  auto *device = engineDevice();
  if (!device)
    return "the GPU is not initialized";
  const std::string driver = device->getDriverName();
  // The keyed mutex a Direct3D 11 texture is opened with exists only in the
  // engine's direct3d12 driver: Vulkan would need the KMT handle imported
  // another way, which nothing here does.
  if (driver != "direct3d12")
    return "it needs the direct3d12 GPU driver, and the engine runs " + driver;
  return {};
}

ComPtr<ID3D11Device> PhSpoutD3D11::createDevice() {
  // The adapter SDL's Direct3D 12 driver chooses when not asked for low power,
  // which the engine never asks for: the first one by high-performance
  // preference. Spout senders made by other applications may be on another
  // GPU; those cannot be opened from here, whatever device this is.
  ComPtr<IDXGIFactory6> factory;
  ComPtr<IDXGIAdapter1> adapter;
  if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory))) ||
      FAILED(factory->EnumAdapterByGpuPreference(
          0, DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE, IID_PPV_ARGS(&adapter)))) {
    PH_LOG_ERROR("PhantomSpout: no graphics adapter to share textures on");
    return nullptr;
  }

  const D3D_FEATURE_LEVEL levels[] = {D3D_FEATURE_LEVEL_11_1,
                                      D3D_FEATURE_LEVEL_11_0};
  ComPtr<ID3D11Device> device;
  // BGRA support is what Spout's default texture format needs.
  const HRESULT hr = D3D11CreateDevice(
      adapter.Get(), D3D_DRIVER_TYPE_UNKNOWN, nullptr,
      D3D11_CREATE_DEVICE_BGRA_SUPPORT, levels, ARRAYSIZE(levels),
      D3D11_SDK_VERSION, &device, nullptr, nullptr);
  if (FAILED(hr)) {
    PH_LOG_ERROR("PhantomSpout: could not create a Direct3D 11 device ({:#x})",
                 static_cast<unsigned>(hr));
    return nullptr;
  }
  return device;
}

PhGpuTextureFormat PhSpoutD3D11::engineFormat(DXGI_FORMAT format) {
  switch (bridgeFormat(format)) {
  case DXGI_FORMAT_B8G8R8A8_UNORM:
    return PhGpuTextureFormat::BGRA8;
  case DXGI_FORMAT_R8G8B8A8_UNORM:
    return PhGpuTextureFormat::RGBA8;
  case DXGI_FORMAT_R16G16B16A16_UNORM:
    return PhGpuTextureFormat::RGBA16;
  case DXGI_FORMAT_R16G16B16A16_FLOAT:
    return PhGpuTextureFormat::RGBA16F;
  case DXGI_FORMAT_R32G32B32A32_FLOAT:
    return PhGpuTextureFormat::RGBA32F;
  default:
    return PhGpuTextureFormat::Unknown;
  }
}

DXGI_FORMAT PhSpoutD3D11::bridgeFormat(DXGI_FORMAT format) {
  switch (format) {
  case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB:
    return DXGI_FORMAT_B8G8R8A8_UNORM;
  case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB:
    return DXGI_FORMAT_R8G8B8A8_UNORM;
  default:
    return format;
  }
}

std::unique_ptr<PhSpoutBridge>
PhSpoutBridge::create(ID3D11Device *device, uint32_t width, uint32_t height,
                      DXGI_FORMAT format, PhGpuTextureUsage usage) {
  auto *engine = engineDevice();
  const PhGpuTextureFormat engineFormat = PhSpoutD3D11::engineFormat(format);
  if (!device || !engine || width == 0 || height == 0 ||
      engineFormat == PhGpuTextureFormat::Unknown)
    return nullptr;

  D3D11_TEXTURE2D_DESC desc{};
  desc.Width = width;
  desc.Height = height;
  desc.MipLevels = 1;
  desc.ArraySize = 1;
  desc.Format = PhSpoutD3D11::bridgeFormat(format);
  desc.SampleDesc.Count = 1;
  desc.Usage = D3D11_USAGE_DEFAULT;
  // Render target as well as shader resource: SDL checks the usage the engine
  // opens it with against what it was made to allow, and an output renders
  // into it.
  desc.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
  desc.MiscFlags = D3D11_RESOURCE_MISC_SHARED_NTHANDLE |
                   D3D11_RESOURCE_MISC_SHARED_KEYEDMUTEX;

  std::unique_ptr<PhSpoutBridge> bridge(new PhSpoutBridge);
  ComPtr<IDXGIResource1> resource;
  HANDLE handle = nullptr;
  HRESULT hr = device->CreateTexture2D(&desc, nullptr, &bridge->_d3d11);
  if (SUCCEEDED(hr))
    hr = bridge->_d3d11.As(&bridge->_mutex);
  if (SUCCEEDED(hr))
    hr = bridge->_d3d11.As(&resource);
  if (SUCCEEDED(hr))
    hr = resource->CreateSharedHandle(
        nullptr, DXGI_SHARED_RESOURCE_READ | DXGI_SHARED_RESOURCE_WRITE,
        nullptr, &handle);
  if (FAILED(hr)) {
    PH_LOG_ERROR(
        "PhantomSpout: could not create a {}x{} shared texture ({:#x})", width,
        height, static_cast<unsigned>(hr));
    return nullptr;
  }

  bridge->_engine = engine->newTexture();
  bridge->_engine->setFormat(engineFormat);
  bridge->_engine->setSize(width, height);
  bridge->_engine->setUsage(usage);
  bridge->_engine->setExternal(
      {PhGpuExternalTexture::Kind::D3D11KeyedMutexHandle,
       reinterpret_cast<uintptr_t>(handle)});
  const bool opened = bridge->_engine->create();
  // Not kept by the engine: the texture holds the memory from here on.
  CloseHandle(handle);
  if (!opened) {
    PH_LOG_ERROR("PhantomSpout: the engine could not open the shared texture "
                 "-- is its GPU the one Direct3D 11 is on?");
    return nullptr;
  }

  bridge->_width = width;
  bridge->_height = height;
  bridge->_format = desc.Format;
  return bridge;
}

PhSpoutBridge::~PhSpoutBridge() {
  unlock();
  // The engine's view first: it is the one that may still be in flight, and
  // SDL defers its release until the GPU is done with it.
  _engine.reset();
}

bool PhSpoutBridge::lock(unsigned timeoutMs) {
  if (_locked)
    return true;
  // WAIT_TIMEOUT and WAIT_ABANDONED are successes to SUCCEEDED(); only S_OK
  // means the mutex is ours.
  _locked = _mutex && _mutex->AcquireSync(kMutexKey, timeoutMs) == S_OK;
  return _locked;
}

void PhSpoutBridge::unlock() {
  if (!_locked)
    return;
  _mutex->ReleaseSync(kMutexKey);
  _locked = false;
}
