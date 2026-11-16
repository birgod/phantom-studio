#include "PhXrD3D12.hpp"

#ifdef _WIN32

#include <gpu/PhGpuTexture.hpp>

#include <algorithm>
#include <format>

using Microsoft::WRL::ComPtr;

namespace {

// What the engine opens the shared images as: what SDL makes a texture of the
// swapchain's usage from (sampled and drawn into).
constexpr DXGI_FORMAT kSharedFormat = DXGI_FORMAT_R8G8B8A8_UNORM;
// The runtime's images, sRGB: the engine's picture is display-encoded already,
// and that is how a compositor is told so. The two formats copy byte for byte.
constexpr DXGI_FORMAT kSwapchainFormat = DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;

std::string narrow(const wchar_t *text) {
  const int size =
      WideCharToMultiByte(CP_UTF8, 0, text, -1, nullptr, 0, nullptr, nullptr);
  if (size <= 1)
    return {};
  std::string result(static_cast<size_t>(size - 1), '\0');
  WideCharToMultiByte(CP_UTF8, 0, text, -1, result.data(), size, nullptr,
                      nullptr);
  return result;
}

bool sameLuid(const LUID &a, const LUID &b) {
  return a.LowPart == b.LowPart && a.HighPart == b.HighPart;
}

D3D12_RESOURCE_BARRIER transition(ID3D12Resource *resource,
                                  D3D12_RESOURCE_STATES from,
                                  D3D12_RESOURCE_STATES to) {
  D3D12_RESOURCE_BARRIER barrier{};
  barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
  barrier.Transition.pResource = resource;
  barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
  barrier.Transition.StateBefore = from;
  barrier.Transition.StateAfter = to;
  return barrier;
}

} // namespace

std::shared_ptr<PhXrGraphics>
phXrOpenD3D12(XrInstance instance, XrSystemId system, std::string &why) {
  return PhXrD3D12::open(instance, system, why);
}

PhXrD3D12::~PhXrD3D12() {
  if (_queue && _fence && _event) {
    // Nothing of ours is still running when the device goes.
    _queue->Signal(_fence.Get(), ++_fenceValue);
    if (_fence->GetCompletedValue() < _fenceValue &&
        SUCCEEDED(_fence->SetEventOnCompletion(_fenceValue, _event)))
      WaitForSingleObject(_event, INFINITE);
  }
  if (_event)
    CloseHandle(_event);
}

std::shared_ptr<PhXrD3D12> PhXrD3D12::open(XrInstance xr, XrSystemId system,
                                           std::string &why) {
  PFN_xrGetD3D12GraphicsRequirementsKHR getRequirements = nullptr;
  if (XR_FAILED(xrGetInstanceProcAddr(
          xr, "xrGetD3D12GraphicsRequirementsKHR",
          reinterpret_cast<PFN_xrVoidFunction *>(&getRequirements))) ||
      !getRequirements) {
    why = "The OpenXR runtime has no Direct3D 12 support.";
    return nullptr;
  }
  // Required before a session, whatever the answer is.
  XrGraphicsRequirementsD3D12KHR requirements{
      XR_TYPE_GRAPHICS_REQUIREMENTS_D3D12_KHR};
  if (XR_FAILED(getRequirements(xr, system, &requirements))) {
    why = "The OpenXR runtime does not say what it needs of Direct3D 12.";
    return nullptr;
  }

  ComPtr<IDXGIFactory6> factory;
  if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory)))) {
    why = "No DXGI on this machine.";
    return nullptr;
  }
  ComPtr<IDXGIAdapter1> headsetAdapter;
  DXGI_ADAPTER_DESC1 headsetDesc{};
  if (FAILED(factory->EnumAdapterByLuid(requirements.adapterLuid,
                                        IID_PPV_ARGS(&headsetAdapter))) ||
      FAILED(headsetAdapter->GetDesc1(&headsetDesc))) {
    why = "The OpenXR runtime names a GPU this machine does not have.";
    return nullptr;
  }
  // ⚠️ The engine's device is on the adapter SDL picks -- the first by high
  // performance (PhGpuDevice asks for no other) -- and the headset's is on the
  // one its runtime says. Direct3D would refuse an image of the one on the
  // other, but only once the engine tries to open it, and with nothing to say
  // why.
  ComPtr<IDXGIAdapter1> engineAdapter;
  DXGI_ADAPTER_DESC1 engineDesc{};
  if (SUCCEEDED(factory->EnumAdapterByGpuPreference(
          0, DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE,
          IID_PPV_ARGS(&engineAdapter))) &&
      SUCCEEDED(engineAdapter->GetDesc1(&engineDesc)) &&
      !sameLuid(engineDesc.AdapterLuid, headsetDesc.AdapterLuid)) {
    why = std::format("The headset is on another GPU ({}) than the engine: run "
                      "the engine on that one.",
                      narrow(headsetDesc.Description));
    return nullptr;
  }

  std::shared_ptr<PhXrD3D12> d3d12(new PhXrD3D12());
  const D3D_FEATURE_LEVEL level =
      std::max(requirements.minFeatureLevel, D3D_FEATURE_LEVEL_11_0);
  if (FAILED(D3D12CreateDevice(headsetAdapter.Get(), level,
                               IID_PPV_ARGS(&d3d12->_device)))) {
    why = std::format("The headset's GPU ({}) has no Direct3D 12 device.",
                      narrow(headsetDesc.Description));
    return nullptr;
  }
  D3D12_COMMAND_QUEUE_DESC queueDesc{};
  queueDesc.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
  if (FAILED(d3d12->_device->CreateCommandQueue(
          &queueDesc, IID_PPV_ARGS(&d3d12->_queue))) ||
      FAILED(d3d12->_device->CreateCommandAllocator(
          D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&d3d12->_allocator))) ||
      FAILED(d3d12->_device->CreateCommandList(
          0, D3D12_COMMAND_LIST_TYPE_DIRECT, d3d12->_allocator.Get(), nullptr,
          IID_PPV_ARGS(&d3d12->_list))) ||
      FAILED(d3d12->_device->CreateFence(0, D3D12_FENCE_FLAG_NONE,
                                         IID_PPV_ARGS(&d3d12->_fence)))) {
    why = "The headset's Direct3D 12 device is out of resources.";
    return nullptr;
  }
  d3d12->_list->Close();
  d3d12->_event = CreateEvent(nullptr, FALSE, FALSE, nullptr);
  if (!d3d12->_event) {
    why = "The headset's Direct3D 12 device is out of resources.";
    return nullptr;
  }
  d3d12->_binding.device = d3d12->_device.Get();
  d3d12->_binding.queue = d3d12->_queue.Get();
  return d3d12;
}

int64_t PhXrD3D12::swapchainFormat() const { return kSwapchainFormat; }

std::vector<uint64_t> PhXrD3D12::swapchainImages(XrSwapchain swapchain) {
  uint32_t count = 0;
  xrEnumerateSwapchainImages(swapchain, 0, &count, nullptr);
  std::vector<XrSwapchainImageD3D12KHR> images(
      count, {XR_TYPE_SWAPCHAIN_IMAGE_D3D12_KHR});
  xrEnumerateSwapchainImages(
      swapchain, count, &count,
      reinterpret_cast<XrSwapchainImageBaseHeader *>(images.data()));
  std::vector<uint64_t> result;
  for (const auto &image : images)
    result.push_back(reinterpret_cast<uint64_t>(image.texture));
  return result;
}

PhXrGraphics::Shared PhXrD3D12::makeShared(uint32_t width, uint32_t height) {
  PhGpuSharedSwapchain::Desc desc;
  desc.width = width;
  desc.height = height;
  desc.format = PhGpuTextureFormat::RGBA8;

  D3D12_HEAP_PROPERTIES heap{};
  heap.Type = D3D12_HEAP_TYPE_DEFAULT;
  D3D12_RESOURCE_DESC textureDesc{};
  textureDesc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
  textureDesc.Width = width;
  textureDesc.Height = height;
  textureDesc.DepthOrArraySize = 1;
  textureDesc.MipLevels = 1;
  textureDesc.Format = kSharedFormat;
  textureDesc.SampleDesc.Count = 1;
  // What the swapchain's usage says the engine may do with them.
  textureDesc.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;

  std::vector<ComPtr<ID3D12Resource>> textures;
  std::vector<HANDLE> handles;
  const auto closeHandles = [](const std::vector<HANDLE> &opened) {
    for (HANDLE handle : opened)
      CloseHandle(handle);
  };
  Shared shared;
  for (uint32_t i = 0; i < PhGpuSharedSwapchain::kTextureCount; ++i) {
    ComPtr<ID3D12Resource> texture;
    HANDLE handle = nullptr;
    if (FAILED(_device->CreateCommittedResource(
            &heap, D3D12_HEAP_FLAG_SHARED, &textureDesc,
            D3D12_RESOURCE_STATE_COMMON, nullptr, IID_PPV_ARGS(&texture))) ||
        FAILED(_device->CreateSharedHandle(texture.Get(), nullptr, GENERIC_ALL,
                                           nullptr, &handle))) {
      closeHandles(handles);
      return {};
    }
    shared.images.push_back(reinterpret_cast<uint64_t>(texture.Get()));
    textures.push_back(std::move(texture));
    handles.push_back(handle);
    desc.textures.push_back({PhGpuExternalTexture::Kind::D3D12Handle,
                             reinterpret_cast<uintptr_t>(handle)});
  }
  // The images stay, and this device with them, for as long as anyone has the
  // swapchain: the engine opens them when it gets to it, and lets go of them
  // on a later step of its own, when the session may be long gone.
  shared.swapchain = std::make_shared<PhGpuSharedSwapchain>(
      std::move(desc),
      [self = shared_from_this(), textures = std::move(textures),
       handles = std::move(handles), closeHandles] { closeHandles(handles); });
  return shared;
}

bool PhXrD3D12::runAndWait() {
  if (FAILED(_list->Close()))
    return false;
  ID3D12CommandList *lists[] = {_list.Get()};
  _queue->ExecuteCommandLists(1, lists);
  if (FAILED(_queue->Signal(_fence.Get(), ++_fenceValue)))
    return false;
  if (_fence->GetCompletedValue() < _fenceValue) {
    if (FAILED(_fence->SetEventOnCompletion(_fenceValue, _event)) ||
        WaitForSingleObject(_event, 1000) != WAIT_OBJECT_0)
      return false;
  }
  return true;
}

bool PhXrD3D12::copy(uint64_t fromImage, uint64_t toImage, uint32_t, uint32_t) {
  auto *from = reinterpret_cast<ID3D12Resource *>(fromImage);
  auto *to = reinterpret_cast<ID3D12Resource *>(toImage);
  if (FAILED(_allocator->Reset()) ||
      FAILED(_list->Reset(_allocator.Get(), nullptr)))
    return false;
  // ⚠️ The engine's picture rests in COMMON, and has to be back there before
  // the engine draws into it again: it does not see this copy. The runtime's
  // image comes in as a render target, by the OpenXR Direct3D 12 binding's
  // rule, and goes back as one.
  const D3D12_RESOURCE_BARRIER before[] = {
      transition(from, D3D12_RESOURCE_STATE_COMMON,
                 D3D12_RESOURCE_STATE_COPY_SOURCE),
      transition(to, D3D12_RESOURCE_STATE_RENDER_TARGET,
                 D3D12_RESOURCE_STATE_COPY_DEST)};
  _list->ResourceBarrier(2, before);
  // Bytes as they are: UNORM into UNORM_SRGB, one format family.
  D3D12_TEXTURE_COPY_LOCATION source{};
  source.pResource = from;
  source.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
  D3D12_TEXTURE_COPY_LOCATION destination{};
  destination.pResource = to;
  destination.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
  _list->CopyTextureRegion(&destination, 0, 0, 0, &source, nullptr);
  const D3D12_RESOURCE_BARRIER after[] = {
      transition(from, D3D12_RESOURCE_STATE_COPY_SOURCE,
                 D3D12_RESOURCE_STATE_COMMON),
      transition(to, D3D12_RESOURCE_STATE_COPY_DEST,
                 D3D12_RESOURCE_STATE_RENDER_TARGET)};
  _list->ResourceBarrier(2, after);
  // Over before the picture is given back for the engine to draw into again.
  return runAndWait();
}

#endif
