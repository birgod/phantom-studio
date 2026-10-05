#include "PhSharedFrameSurface.hpp"
#include <PhGpuTexture.hpp>
#include <PhLog.hpp>
#include <QQuickWindow>
#include <QSGRendererInterface>
#include <QSGTexture>
#include <atomic>
#include <vector>

namespace {
std::atomic<bool> engineRefused{false};
}

void PhSharedFrameSurface::noteEngineRefused() { engineRefused = true; }

bool PhSharedFrameSurface::engineRefuses() { return engineRefused; }

#if defined(Q_OS_WIN)
#include <QtQuick/qsgtexture_platform.h>
#include <d3d12.h>
#include <dxgi1_6.h>
#include <windows.h>
#include <wrl/client.h>

using Microsoft::WRL::ComPtr;

class PhSharedFrameSurface::Device {
public:
  ComPtr<ID3D12Device> d3d12;
};

struct PhSharedFrameSurface::Impl {
  QSize size;
  // Ours as Qt's device sees them. The engine opens the same memory by the
  // handles the swapchain carries.
  std::vector<ComPtr<ID3D12Resource>> textures;
  std::shared_ptr<PhGpuSharedSwapchain> swapchain;
};

std::shared_ptr<PhSharedFrameSurface::Device>
PhSharedFrameSurface::deviceOf(QQuickWindow *window) {
  if (!window || !PhGpuTexture::supportsExternal())
    return nullptr;
  // The way back to pixels, for telling a fault in the sharing from one in
  // what is drawn.
  if (qEnvironmentVariable("PH_SHARED_VIEW_TEXTURES") == QLatin1String("0"))
    return nullptr;
  QSGRendererInterface *renderer = window->rendererInterface();
  if (!renderer || renderer->graphicsApi() != QSGRendererInterface::Direct3D12)
    return nullptr;
  auto *d3d12 = static_cast<ID3D12Device *>(
      renderer->getResource(window, QSGRendererInterface::DeviceResource));
  if (!d3d12)
    return nullptr;
  auto device = std::make_shared<Device>();
  device->d3d12 = d3d12;
  return device;
}

std::shared_ptr<PhSharedFrameSurface>
PhSharedFrameSurface::create(const std::shared_ptr<Device> &device,
                             const QSize &pixelSize) {
  if (!device || !device->d3d12 || pixelSize.isEmpty() || engineRefused)
    return nullptr;

  PhGpuSharedSwapchain::Desc desc;
  desc.width = static_cast<uint32_t>(pixelSize.width());
  desc.height = static_cast<uint32_t>(pixelSize.height());
  desc.format = PhGpuTextureFormat::RGBA8;
  desc.usage = PhGpuTextureUsage::Sampler | PhGpuTextureUsage::ColorTarget;

  D3D12_HEAP_PROPERTIES heap{};
  heap.Type = D3D12_HEAP_TYPE_DEFAULT;
  D3D12_RESOURCE_DESC textureDesc{};
  textureDesc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
  textureDesc.Width = desc.width;
  textureDesc.Height = desc.height;
  textureDesc.DepthOrArraySize = 1;
  textureDesc.MipLevels = 1;
  textureDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
  textureDesc.SampleDesc.Count = 1;
  // What the swapchain's usage says the engine may do with them.
  textureDesc.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;

  std::vector<ComPtr<ID3D12Resource>> textures;
  std::vector<HANDLE> handles;
  const auto closeHandles = [](const std::vector<HANDLE> &opened) {
    for (HANDLE handle : opened)
      CloseHandle(handle);
  };

  for (uint32_t i = 0; i < PhGpuSharedSwapchain::kTextureCount; ++i) {
    // COMMON, and left there: it is the state a shared texture rests in, the
    // one each side can read it from without knowing what the other did.
    ComPtr<ID3D12Resource> texture;
    HANDLE handle = nullptr;
    if (FAILED(device->d3d12->CreateCommittedResource(
            &heap, D3D12_HEAP_FLAG_SHARED, &textureDesc,
            D3D12_RESOURCE_STATE_COMMON, nullptr, IID_PPV_ARGS(&texture))) ||
        FAILED(device->d3d12->CreateSharedHandle(texture.Get(), nullptr,
                                                 GENERIC_ALL, nullptr,
                                                 &handle))) {
      closeHandles(handles);
      return nullptr;
    }
    textures.push_back(std::move(texture));
    handles.push_back(handle);
    desc.textures.push_back({PhGpuExternalTexture::Kind::D3D12Handle,
                             reinterpret_cast<uintptr_t>(handle)});
  }

  std::shared_ptr<PhSharedFrameSurface> surface(new PhSharedFrameSurface);
  surface->_impl->size = pixelSize;
  surface->_impl->textures = std::move(textures);
  // The handles stay open as long as anyone holds the swapchain: the runtime
  // opens them when it gets to the request, which may be after this surface
  // has been replaced by one of another size.
  surface->_impl->swapchain = std::make_shared<PhGpuSharedSwapchain>(
      std::move(desc), [handles = std::move(handles), closeHandles] {
        closeHandles(handles);
      });
  return surface;
}

QSGTexture *PhSharedFrameSurface::createTexture(int index, QQuickWindow *window,
                                                bool hasAlpha) const {
  if (!window || index < 0 ||
      static_cast<size_t>(index) >= _impl->textures.size())
    return nullptr;
  // Qt is told the texture is already where a pixel shader reads it, so it
  // issues no transition of its own: a texture in COMMON is promoted to that
  // state by being read, and decays back when the frame has run.
  return QNativeInterface::QSGD3D12Texture::fromNative(
      _impl->textures[index].Get(), D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE,
      window, _impl->size,
      hasAlpha ? QQuickWindow::TextureHasAlphaChannel
               : QQuickWindow::CreateTextureOptions{});
}

void PhSharedFrameSurface::useEngineAdapter() {
  if (qEnvironmentVariableIsSet("QT_D3D_ADAPTER_INDEX"))
    return;

  ComPtr<IDXGIFactory6> factory;
  if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory))))
    return;
  // How the engine's device picks its adapter (SDL's Direct3D 12 driver).
  ComPtr<IDXGIAdapter1> engineAdapter;
  DXGI_ADAPTER_DESC1 engineDesc{};
  if (FAILED(factory->EnumAdapterByGpuPreference(
          0, DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE,
          IID_PPV_ARGS(&engineAdapter))) ||
      FAILED(engineAdapter->GetDesc1(&engineDesc)))
    return;

  // Qt takes the first adapter unless told which.
  ComPtr<IDXGIAdapter1> adapter;
  for (UINT index = 0;
       factory->EnumAdapters1(index, &adapter) != DXGI_ERROR_NOT_FOUND;
       ++index) {
    DXGI_ADAPTER_DESC1 desc{};
    if (SUCCEEDED(adapter->GetDesc1(&desc)) &&
        desc.AdapterLuid.LowPart == engineDesc.AdapterLuid.LowPart &&
        desc.AdapterLuid.HighPart == engineDesc.AdapterLuid.HighPart) {
      if (index != 0) {
        qputenv("QT_D3D_ADAPTER_INDEX", QByteArray::number(index));
        PH_LOG_INFO("Editor draws on adapter {} ({}), the one the engine is on",
                    index,
                    QString::fromWCharArray(desc.Description).toStdString());
      }
      return;
    }
    adapter.Reset();
  }
}

#else // !Q_OS_WIN

class PhSharedFrameSurface::Device {};

struct PhSharedFrameSurface::Impl {
  QSize size;
  std::shared_ptr<PhGpuSharedSwapchain> swapchain;
};

std::shared_ptr<PhSharedFrameSurface::Device>
PhSharedFrameSurface::deviceOf(QQuickWindow *) {
  return nullptr;
}

std::shared_ptr<PhSharedFrameSurface>
PhSharedFrameSurface::create(const std::shared_ptr<Device> &, const QSize &) {
  return nullptr;
}

QSGTexture *PhSharedFrameSurface::createTexture(int, QQuickWindow *,
                                                bool) const {
  return nullptr;
}

void PhSharedFrameSurface::useEngineAdapter() {}

#endif

PhSharedFrameSurface::PhSharedFrameSurface()
    : _impl(std::make_unique<Impl>()) {}

PhSharedFrameSurface::~PhSharedFrameSurface() = default;

const QSize &PhSharedFrameSurface::size() const { return _impl->size; }

const std::shared_ptr<PhGpuSharedSwapchain> &
PhSharedFrameSurface::swapchain() const {
  return _impl->swapchain;
}
