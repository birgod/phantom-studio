#pragma once

#include <gpu/PhGpuTexture.hpp>

#include <memory>
#include <string>

#include <d3d11.h>
#include <dxgi.h>
#include <wrl/client.h>

// Where Spout's textures and the engine's meet.
//
// Spout shares a Direct3D 11 texture by a KMT handle (the legacy kind,
// IDXGIResource::GetSharedHandle), and Direct3D 12 opens only NT handles -- so
// the engine cannot open a Spout texture, and a Spout receiver cannot open one
// of the engine's. Between the two sits a texture of this plugin's own Direct3D
// 11 device that both sides *can* open: shared by NT handle, with a keyed
// mutex. The engine opens it as PhGpuExternalTexture::D3D11KeyedMutexHandle,
// whose mutex SDL takes with key 0 around every submission that uses it; this
// side takes the same key around every Direct3D 11 copy into or out of it, and
// that is all the ordering between the two devices there is.
//
// The copy between this and the Spout texture is one CopyResource on the GPU.
// No pixel passes through CPU memory in either direction.
namespace PhSpoutD3D11 {

// Whether this engine can open a bridge at all: it runs SDL's direct3d12
// driver, carrying the patch that opens shared textures. Asked by the plugin
// once and by everything that would otherwise fail later and less clearly.
bool available();
// Why not, when available() is false.
std::string unavailableReason();

// A Direct3D 11 device on the adapter the engine's Direct3D 12 device is on:
// a shared texture opens only on the adapter that made it. Null on failure.
//
// One per receiver and per sender, never shared: an immediate context is not
// thread-safe, and each of them drives its own from its own thread.
Microsoft::WRL::ComPtr<ID3D11Device> createDevice();

// The engine format a DXGI format is, for the ones a bridge can carry.
// Unknown for the rest. SRGB variants map to their UNORM pair: CopyResource
// copies between formats of one typeless group, and the bridge is always the
// UNORM one -- the pixels are the same bytes, read without conversion.
PhGpuTextureFormat engineFormat(DXGI_FORMAT format);
DXGI_FORMAT bridgeFormat(DXGI_FORMAT format);

} // namespace PhSpoutD3D11

class PhSpoutBridge {
public:
  // A `width` x `height` texture of `format` on `device`, opened by the engine
  // with `usage`. Null when either side refuses it -- most likely because the
  // engine's device is on another adapter.
  static std::unique_ptr<PhSpoutBridge> create(ID3D11Device *device,
                                               uint32_t width, uint32_t height,
                                               DXGI_FORMAT format,
                                               PhGpuTextureUsage usage);
  ~PhSpoutBridge();

  PhSpoutBridge(const PhSpoutBridge &) = delete;
  PhSpoutBridge &operator=(const PhSpoutBridge &) = delete;

  // The texture as this device sees it. Touch it only between lock() and
  // unlock().
  ID3D11Texture2D *d3d11() const { return _d3d11.Get(); }
  // The same memory as the engine sees it. Its own submissions take the mutex
  // themselves.
  PhGpuTexture &engine() const { return *_engine; }

  uint32_t width() const { return _width; }
  uint32_t height() const { return _height; }
  DXGI_FORMAT format() const { return _format; }

  // Take the keyed mutex for this device's work. It is held by the engine only
  // while a submission is being handed to its queue, so the wait is short; a
  // timeout means the engine is wedged, and the frame is skipped.
  bool lock(unsigned timeoutMs = 100);
  void unlock();

private:
  PhSpoutBridge() = default;

  Microsoft::WRL::ComPtr<ID3D11Texture2D> _d3d11;
  Microsoft::WRL::ComPtr<IDXGIKeyedMutex> _mutex;
  std::unique_ptr<PhGpuTexture> _engine;
  uint32_t _width = 0;
  uint32_t _height = 0;
  DXGI_FORMAT _format = DXGI_FORMAT_UNKNOWN;
  bool _locked = false;
};
