#pragma once

#ifdef _WIN32

#define XR_USE_GRAPHICS_API_D3D12
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

// After windows.h, which they build on.
#include <d3d12.h>
#include <dxgi1_6.h>
#include <wrl/client.h>
// openxr_platform.h goes after what it needs.
#include "PhXrGraphics.hpp"

#include <memory>
#include <string>
#include <vector>

#include <openxr/openxr.h>
#include <openxr/openxr_platform.h>

// The headset's device, in Direct3D 12: what the engine draws with on Windows.
// Its images are shared by NT handle (PhGpuExternalTexture::D3D12Handle) and
// rest in COMMON, the one state both devices can use them from without telling
// each other what they did.
class PhXrD3D12 : public PhXrGraphics,
                  public std::enable_shared_from_this<PhXrD3D12> {
public:
  // Empty and with `why` said when it will not do, the headset on another GPU
  // than the engine's among them.
  static std::shared_ptr<PhXrD3D12> open(XrInstance instance, XrSystemId system,
                                         std::string &why);
  ~PhXrD3D12() override;

  const void *binding() const override { return &_binding; }
  int64_t swapchainFormat() const override;
  std::vector<uint64_t> swapchainImages(XrSwapchain swapchain) override;
  Shared makeShared(uint32_t width, uint32_t height) override;
  bool copy(uint64_t from, uint64_t to, uint32_t width,
            uint32_t height) override;

private:
  PhXrD3D12() = default;
  // Runs what was recorded since the last call, and waits for it.
  bool runAndWait();

  Microsoft::WRL::ComPtr<ID3D12Device> _device;
  Microsoft::WRL::ComPtr<ID3D12CommandQueue> _queue;
  Microsoft::WRL::ComPtr<ID3D12CommandAllocator> _allocator;
  Microsoft::WRL::ComPtr<ID3D12GraphicsCommandList> _list;
  Microsoft::WRL::ComPtr<ID3D12Fence> _fence;
  UINT64 _fenceValue = 0;
  HANDLE _event = nullptr;
  XrGraphicsBindingD3D12KHR _binding{XR_TYPE_GRAPHICS_BINDING_D3D12_KHR};
};

#endif
