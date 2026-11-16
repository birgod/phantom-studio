// A small OpenXR runtime, reached the way any runtime is: the loader finds its
// manifest (XR_RUNTIME_JSON) and negotiates with it. It has no headset, and its
// head never stops moving; it takes the swapchain images it is given back out
// onto the CPU, so a test can look at what a wearer would have seen.
//
// What it checks is what the specification lets a runtime turn away: the order
// of the frame calls, images released before they are handed in. What it cannot
// say is that a real runtime's compositor agrees.
#define XR_USE_GRAPHICS_API_VULKAN
#if defined(_WIN32)
// And Direct3D 12, which is what the engine draws with on Windows.
#define XR_USE_GRAPHICS_API_D3D12
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

// After windows.h, which they build on.
#include <d3d12.h>
#include <dxgi1_6.h>
#include <wrl/client.h>
#endif
#include <vulkan/vulkan.h>
// openxr_platform.h goes after what it needs.
#include "PhFakeXrRuntime.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <deque>
#include <map>
#include <string>
#include <thread>
#include <vector>

#include <openxr/openxr.h>
#include <openxr/openxr_loader_negotiation.h>
#include <openxr/openxr_platform.h>

#if defined(_WIN32)
#define PH_FAKE_EXPORT __declspec(dllexport)
// The loader header already declares the negotiation entry point (the
// prototype keeps this definition honest), and MSVC refuses a later
// declaration that adds dllexport. The linker exports it by name instead.
#pragma comment(linker, "/EXPORT:xrNegotiateLoaderRuntimeInterface")
#define PH_FAKE_NEGOTIATE_EXPORT
#else
#define PH_FAKE_EXPORT __attribute__((visibility("default")))
#define PH_FAKE_NEGOTIATE_EXPORT PH_FAKE_EXPORT
#endif

namespace {

PhFakeXrControl &control() {
  static PhFakeXrControl state;
  return state;
}

void misuse(const std::string &what) {
  std::lock_guard lock(control().mutex);
  control().misuses.push_back(what);
}

struct SwapchainImage {
  VkImage image = VK_NULL_HANDLE;
  VkDeviceMemory memory = VK_NULL_HANDLE;
#if defined(_WIN32)
  Microsoft::WRL::ComPtr<ID3D12Resource> texture;
#endif
};

struct FakeSwapchain {
  int width = 0;
  int height = 0;
  std::vector<SwapchainImage> images;
  std::deque<uint32_t> acquired;
  bool waited = false;
  int64_t lastReleased = -1;
};

struct FakeAction {
  std::string name;
  XrActionType type{};
};

struct FakeSpace {
  XrReferenceSpaceType type = XR_REFERENCE_SPACE_TYPE_MAX_ENUM;
  int hand = -1;
};

struct Runtime {
  bool hasInstance = false;
  // The graphics API the instance was made for: Direct3D 12, else Vulkan.
  bool d3d12 = false;
#if defined(_WIN32)
  Microsoft::WRL::ComPtr<ID3D12Device> d3dDevice;
  Microsoft::WRL::ComPtr<ID3D12CommandQueue> d3dQueue;
  Microsoft::WRL::ComPtr<ID3D12CommandAllocator> d3dAllocator;
  Microsoft::WRL::ComPtr<ID3D12GraphicsCommandList> d3dList;
  Microsoft::WRL::ComPtr<ID3D12Fence> d3dFence;
  Microsoft::WRL::ComPtr<ID3D12Resource> d3dReadback;
  UINT64 d3dFenceValue = 0;
  HANDLE d3dEvent = nullptr;
#endif
  std::map<std::string, XrPath> paths;
  std::vector<std::string> pathNames = {""};
  PFN_vkGetInstanceProcAddr getInstanceProcAddr = nullptr;
  VkInstance vkInstance = VK_NULL_HANDLE;
  VkPhysicalDevice physical = VK_NULL_HANDLE;
  VkDevice device = VK_NULL_HANDLE;
  VkQueue queue = VK_NULL_HANDLE;
  uint32_t queueFamily = 0;
  VkCommandPool pool = VK_NULL_HANDLE;
  bool requirementsAsked = false;
  bool sessionMade = false;
  bool sessionBegun = false;
  bool actionsAttached = false;
  std::deque<XrSessionState> pendingStates;
  // Frame order.
  bool waited = false;
  bool begun = false;
  int64_t clockNs = 1'000'000'000;
  std::chrono::steady_clock::time_point nextWake;
  int64_t locatedEyes[2][3] = {};
  float located[2][3] = {};
  float locatedTurn[2][4] = {};
  int64_t pendingDisplayTime = 0;
};

Runtime rt;

// Where each eye is at a time. It never stops moving, so a picture from one
// moment cannot pass for one from another: about ten centimetres a second, and
// a quick turn of the head (up to 85 degrees a second).
void eyeAt(int eye, int64_t timeNs, XrPosef &pose) {
  const double t = static_cast<double>(timeNs) * 1e-9;
  const double yaw = 0.25 * std::sin(t * 6.0);
  const double headX = 0.1 * std::sin(t * 1.3);
  const double headY = 1.6 + 0.02 * std::cos(t * 1.1);
  const double offset = eye == 0 ? -0.032 : 0.032;
  pose.position.x = static_cast<float>(headX + offset * std::cos(yaw));
  pose.position.y = static_cast<float>(headY);
  pose.position.z = static_cast<float>(offset * std::sin(yaw));
  pose.orientation = {0.0f, static_cast<float>(std::sin(yaw / 2.0)), 0.0f,
                      static_cast<float>(std::cos(yaw / 2.0))};
}

XrFovf fovOf(int eye) {
  // Off-centre, as a headset's are, and mirroring each other.
  XrFovf fov;
  fov.angleLeft = eye == 0 ? -0.90f : -0.70f;
  fov.angleRight = eye == 0 ? 0.70f : 0.90f;
  fov.angleUp = 0.75f;
  fov.angleDown = -0.85f;
  return fov;
}

const char *pathNameOf(XrPath path) {
  return path < rt.pathNames.size() ? rt.pathNames[path].c_str() : "";
}

template <typename T> T handleOf(void *object) {
  return reinterpret_cast<T>(object);
}
template <typename Object, typename T> Object *objectOf(T handle) {
  return reinterpret_cast<Object *>(handle);
}

XRAPI_ATTR XrResult XRAPI_CALL getInstanceProcAddr(
    XrInstance instance, const char *name, PFN_xrVoidFunction *function);

XRAPI_ATTR XrResult XRAPI_CALL enumerateExtensions(const char *,
                                                   uint32_t capacity,
                                                   uint32_t *count,
                                                   XrExtensionProperties *out) {
#if defined(_WIN32)
  *count = 2;
#else
  *count = 1;
#endif
  if (capacity == 0)
    return XR_SUCCESS;
  if (capacity < *count)
    return XR_ERROR_SIZE_INSUFFICIENT;
  std::strcpy(out[0].extensionName, XR_KHR_VULKAN_ENABLE2_EXTENSION_NAME);
  out[0].extensionVersion = 2;
#if defined(_WIN32)
  std::strcpy(out[1].extensionName, XR_KHR_D3D12_ENABLE_EXTENSION_NAME);
  out[1].extensionVersion = 1;
#endif
  return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL createInstance(const XrInstanceCreateInfo *info,
                                              XrInstance *instance) {
  bool vulkan = false;
  bool d3d12 = false;
  for (uint32_t i = 0; i < info->enabledExtensionCount; ++i) {
    const char *name = info->enabledExtensionNames[i];
    vulkan =
        vulkan || std::strcmp(name, XR_KHR_VULKAN_ENABLE2_EXTENSION_NAME) == 0;
#if defined(_WIN32)
    d3d12 = d3d12 || std::strcmp(name, XR_KHR_D3D12_ENABLE_EXTENSION_NAME) == 0;
#endif
  }
  if (!vulkan && !d3d12)
    return XR_ERROR_EXTENSION_NOT_PRESENT;
  rt = Runtime{};
  rt.hasInstance = true;
  rt.d3d12 = d3d12;
  {
    std::lock_guard lock(control().mutex);
    ++control().instancesMade;
  }
  *instance = handleOf<XrInstance>(&rt);
  return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL destroyInstance(XrInstance) {
  rt.hasInstance = false;
  return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL
getInstanceProperties(XrInstance, XrInstanceProperties *properties) {
  properties->runtimeVersion = XR_MAKE_VERSION(0, 1, 0);
  std::strcpy(properties->runtimeName, "Phantom Fake Runtime");
  return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL pollEvent(XrInstance, XrEventDataBuffer *event) {
  bool lose;
  {
    std::lock_guard lock(control().mutex);
    lose = control().loseSessionNow;
    control().loseSessionNow = false;
  }
  if (lose)
    rt.pendingStates.push_back(XR_SESSION_STATE_LOSS_PENDING);
  if (rt.pendingStates.empty())
    return XR_EVENT_UNAVAILABLE;
  auto *changed = reinterpret_cast<XrEventDataSessionStateChanged *>(event);
  changed->type = XR_TYPE_EVENT_DATA_SESSION_STATE_CHANGED;
  changed->next = nullptr;
  changed->session = handleOf<XrSession>(&rt);
  changed->state = rt.pendingStates.front();
  changed->time = rt.clockNs;
  rt.pendingStates.pop_front();
  return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL resultToString(
    XrInstance, XrResult result, char text[XR_MAX_RESULT_STRING_SIZE]) {
  std::snprintf(text, XR_MAX_RESULT_STRING_SIZE, "XR_%d",
                static_cast<int>(result));
  return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL structureTypeToString(
    XrInstance, XrStructureType type, char text[XR_MAX_STRUCTURE_NAME_SIZE]) {
  std::snprintf(text, XR_MAX_STRUCTURE_NAME_SIZE, "XR_TYPE_%d",
                static_cast<int>(type));
  return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL getSystem(XrInstance,
                                         const XrSystemGetInfo *info,
                                         XrSystemId *system) {
  std::lock_guard lock(control().mutex);
  if (!control().hasHeadset)
    return XR_ERROR_FORM_FACTOR_UNAVAILABLE;
  if (info->formFactor != XR_FORM_FACTOR_HEAD_MOUNTED_DISPLAY)
    return XR_ERROR_FORM_FACTOR_UNSUPPORTED;
  *system = 1;
  return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL
getSystemProperties(XrInstance, XrSystemId, XrSystemProperties *properties) {
  std::strcpy(properties->systemName, "Fake Headset");
  return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL enumerateBlendModes(
    XrInstance, XrSystemId, XrViewConfigurationType, uint32_t capacity,
    uint32_t *count, XrEnvironmentBlendMode *modes) {
  *count = 1;
  if (capacity)
    modes[0] = XR_ENVIRONMENT_BLEND_MODE_OPAQUE;
  return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL
enumerateViewConfigurations(XrInstance, XrSystemId, uint32_t capacity,
                            uint32_t *count, XrViewConfigurationType *types) {
  *count = 1;
  if (capacity)
    types[0] = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;
  return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL enumerateViewConfigurationViews(
    XrInstance, XrSystemId, XrViewConfigurationType type, uint32_t capacity,
    uint32_t *count, XrViewConfigurationView *views) {
  if (type != XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO)
    return XR_ERROR_VIEW_CONFIGURATION_TYPE_UNSUPPORTED;
  *count = 2;
  if (capacity < 2)
    return capacity == 0 ? XR_SUCCESS : XR_ERROR_SIZE_INSUFFICIENT;
  std::lock_guard lock(control().mutex);
  for (int eye = 0; eye < 2; ++eye) {
    views[eye].recommendedImageRectWidth = control().width;
    views[eye].recommendedImageRectHeight = control().height;
    views[eye].maxImageRectWidth = 4096;
    views[eye].maxImageRectHeight = 4096;
    views[eye].recommendedSwapchainSampleCount = 1;
    views[eye].maxSwapchainSampleCount = 1;
  }
  return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL getVulkanRequirements(
    XrInstance, XrSystemId, XrGraphicsRequirementsVulkan2KHR *requirements) {
  requirements->minApiVersionSupported = XR_MAKE_VERSION(1, 1, 0);
  requirements->maxApiVersionSupported = XR_MAKE_VERSION(1, 4, 0);
  rt.requirementsAsked = true;
  return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL
createVulkanInstance(XrInstance, const XrVulkanInstanceCreateInfoKHR *info,
                     VkInstance *instance, VkResult *result) {
  rt.getInstanceProcAddr = info->pfnGetInstanceProcAddr;
  auto create = reinterpret_cast<PFN_vkCreateInstance>(
      info->pfnGetInstanceProcAddr(VK_NULL_HANDLE, "vkCreateInstance"));
  *result = create(info->vulkanCreateInfo, info->vulkanAllocator, instance);
  rt.vkInstance = *instance;
  return *result == VK_SUCCESS ? XR_SUCCESS : XR_ERROR_VALIDATION_FAILURE;
}

XRAPI_ATTR XrResult XRAPI_CALL
getVulkanDevice(XrInstance, const XrVulkanGraphicsDeviceGetInfoKHR *info,
                VkPhysicalDevice *device) {
  auto enumerate =
      reinterpret_cast<PFN_vkEnumeratePhysicalDevices>(rt.getInstanceProcAddr(
          info->vulkanInstance, "vkEnumeratePhysicalDevices"));
  uint32_t count = 0;
  enumerate(info->vulkanInstance, &count, nullptr);
  std::vector<VkPhysicalDevice> devices(count);
  enumerate(info->vulkanInstance, &count, devices.data());
  if (devices.empty())
    return XR_ERROR_RUNTIME_FAILURE;
  *device = devices[0];
  rt.physical = devices[0];
  return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL
createVulkanDevice(XrInstance, const XrVulkanDeviceCreateInfoKHR *info,
                   VkDevice *device, VkResult *result) {
  auto create = reinterpret_cast<PFN_vkCreateDevice>(
      rt.getInstanceProcAddr(rt.vkInstance, "vkCreateDevice"));
  *result = create(info->vulkanPhysicalDevice, info->vulkanCreateInfo,
                   info->vulkanAllocator, device);
  return *result == VK_SUCCESS ? XR_SUCCESS : XR_ERROR_VALIDATION_FAILURE;
}

#if defined(_WIN32)
// On the adapter the engine is: the first by high performance, as SDL picks.
XRAPI_ATTR XrResult XRAPI_CALL getD3D12Requirements(
    XrInstance, XrSystemId, XrGraphicsRequirementsD3D12KHR *requirements) {
  Microsoft::WRL::ComPtr<IDXGIFactory6> factory;
  Microsoft::WRL::ComPtr<IDXGIAdapter1> adapter;
  DXGI_ADAPTER_DESC1 desc{};
  if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory))) ||
      FAILED(factory->EnumAdapterByGpuPreference(
          0, DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE, IID_PPV_ARGS(&adapter))) ||
      FAILED(adapter->GetDesc1(&desc)))
    return XR_ERROR_RUNTIME_FAILURE;
  requirements->adapterLuid = desc.AdapterLuid;
  requirements->minFeatureLevel = D3D_FEATURE_LEVEL_11_0;
  rt.requirementsAsked = true;
  return XR_SUCCESS;
}

// Runs what the list recorded on the session's queue, and waits for it.
void runD3D12() {
  rt.d3dList->Close();
  ID3D12CommandList *lists[] = {rt.d3dList.Get()};
  rt.d3dQueue->ExecuteCommandLists(1, lists);
  rt.d3dQueue->Signal(rt.d3dFence.Get(), ++rt.d3dFenceValue);
  if (rt.d3dFence->GetCompletedValue() < rt.d3dFenceValue) {
    rt.d3dFence->SetEventOnCompletion(rt.d3dFenceValue, rt.d3dEvent);
    WaitForSingleObject(rt.d3dEvent, INFINITE);
  }
}

void recordD3D12() {
  rt.d3dAllocator->Reset();
  rt.d3dList->Reset(rt.d3dAllocator.Get(), nullptr);
}

void transitionD3D12(ID3D12Resource *resource, D3D12_RESOURCE_STATES from,
                     D3D12_RESOURCE_STATES to) {
  D3D12_RESOURCE_BARRIER barrier{};
  barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
  barrier.Transition.pResource = resource;
  barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
  barrier.Transition.StateBefore = from;
  barrier.Transition.StateAfter = to;
  rt.d3dList->ResourceBarrier(1, &barrier);
}
#endif

PFN_vkVoidFunction vk(const char *name) {
  return rt.getInstanceProcAddr(rt.vkInstance, name);
}

template <typename F> F deviceFunction(const char *name) {
  auto get =
      reinterpret_cast<PFN_vkGetDeviceProcAddr>(vk("vkGetDeviceProcAddr"));
  return reinterpret_cast<F>(get(rt.device, name));
}

XRAPI_ATTR XrResult XRAPI_CALL createSession(XrInstance,
                                             const XrSessionCreateInfo *info,
                                             XrSession *session) {
  if (!rt.requirementsAsked) {
    misuse("xrCreateSession before asking the graphics requirements");
    return XR_ERROR_GRAPHICS_REQUIREMENTS_CALL_MISSING;
  }
#if defined(_WIN32)
  if (rt.d3d12) {
    const auto *d3d =
        static_cast<const XrGraphicsBindingD3D12KHR *>(info->next);
    if (!d3d || d3d->type != XR_TYPE_GRAPHICS_BINDING_D3D12_KHR ||
        !d3d->device || !d3d->queue) {
      misuse("xrCreateSession without a Direct3D 12 binding");
      return XR_ERROR_GRAPHICS_DEVICE_INVALID;
    }
    rt.d3dDevice = d3d->device;
    rt.d3dQueue = d3d->queue;
    if (FAILED(rt.d3dDevice->CreateCommandAllocator(
            D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&rt.d3dAllocator))) ||
        FAILED(rt.d3dDevice->CreateCommandList(
            0, D3D12_COMMAND_LIST_TYPE_DIRECT, rt.d3dAllocator.Get(), nullptr,
            IID_PPV_ARGS(&rt.d3dList))) ||
        FAILED(rt.d3dDevice->CreateFence(0, D3D12_FENCE_FLAG_NONE,
                                         IID_PPV_ARGS(&rt.d3dFence))))
      return XR_ERROR_RUNTIME_FAILURE;
    rt.d3dList->Close();
    rt.d3dEvent = CreateEvent(nullptr, FALSE, FALSE, nullptr);
    rt.sessionMade = true;
    rt.pendingStates = {XR_SESSION_STATE_IDLE, XR_SESSION_STATE_READY};
    *session = handleOf<XrSession>(&rt);
    return XR_SUCCESS;
  }
#endif
  const auto *binding =
      static_cast<const XrGraphicsBindingVulkan2KHR *>(info->next);
  if (!binding || binding->type != XR_TYPE_GRAPHICS_BINDING_VULKAN2_KHR) {
    misuse("xrCreateSession without a Vulkan binding");
    return XR_ERROR_GRAPHICS_DEVICE_INVALID;
  }
  rt.device = binding->device;
  rt.queueFamily = binding->queueFamilyIndex;
  deviceFunction<PFN_vkGetDeviceQueue>("vkGetDeviceQueue")(
      rt.device, rt.queueFamily, binding->queueIndex, &rt.queue);
  VkCommandPoolCreateInfo pool{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
  pool.queueFamilyIndex = rt.queueFamily;
  pool.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
  deviceFunction<PFN_vkCreateCommandPool>("vkCreateCommandPool")(
      rt.device, &pool, nullptr, &rt.pool);
  rt.sessionMade = true;
  rt.pendingStates = {XR_SESSION_STATE_IDLE, XR_SESSION_STATE_READY};
  *session = handleOf<XrSession>(&rt);
  return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL destroySession(XrSession) {
#if defined(_WIN32)
  if (rt.d3d12) {
    // Nothing of the session's is still running on the queue.
    recordD3D12();
    runD3D12();
    CloseHandle(rt.d3dEvent);
    rt.d3dEvent = nullptr;
    rt.d3dReadback.Reset();
    rt.d3dList.Reset();
    rt.d3dAllocator.Reset();
    rt.d3dFence.Reset();
    rt.d3dQueue.Reset();
    rt.d3dDevice.Reset();
    rt.sessionMade = false;
    return XR_SUCCESS;
  }
#endif
  deviceFunction<PFN_vkDeviceWaitIdle>("vkDeviceWaitIdle")(rt.device);
  deviceFunction<PFN_vkDestroyCommandPool>("vkDestroyCommandPool")(
      rt.device, rt.pool, nullptr);
  rt.sessionMade = false;
  return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL beginSession(XrSession,
                                            const XrSessionBeginInfo *info) {
  if (info->primaryViewConfigurationType !=
      XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO)
    return XR_ERROR_VIEW_CONFIGURATION_TYPE_UNSUPPORTED;
  rt.sessionBegun = true;
  rt.pendingStates.push_back(XR_SESSION_STATE_SYNCHRONIZED);
  rt.pendingStates.push_back(XR_SESSION_STATE_VISIBLE);
  rt.pendingStates.push_back(XR_SESSION_STATE_FOCUSED);
  rt.nextWake = std::chrono::steady_clock::now();
  return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL endSession(XrSession) {
  rt.sessionBegun = false;
  return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL requestExit(XrSession) {
  rt.pendingStates.push_back(XR_SESSION_STATE_STOPPING);
  return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL enumerateSpaces(XrSession, uint32_t capacity,
                                               uint32_t *count,
                                               XrReferenceSpaceType *types) {
  *count = 3;
  if (capacity >= 3) {
    types[0] = XR_REFERENCE_SPACE_TYPE_VIEW;
    types[1] = XR_REFERENCE_SPACE_TYPE_LOCAL;
    types[2] = XR_REFERENCE_SPACE_TYPE_STAGE;
  }
  return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL createReferenceSpace(
    XrSession, const XrReferenceSpaceCreateInfo *info, XrSpace *space) {
  *space = handleOf<XrSpace>(new FakeSpace{info->referenceSpaceType, -1});
  return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL destroySpace(XrSpace space) {
  delete objectOf<FakeSpace>(space);
  return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL locateSpace(XrSpace space, XrSpace, XrTime time,
                                           XrSpaceLocation *location) {
  const auto *fake = objectOf<FakeSpace>(space);
  location->locationFlags = XR_SPACE_LOCATION_POSITION_VALID_BIT |
                            XR_SPACE_LOCATION_ORIENTATION_VALID_BIT;
  XrPosef left, right;
  eyeAt(0, time, left);
  eyeAt(1, time, right);
  if (fake->hand >= 0) {
    location->pose.orientation = {0, 0, 0, 1};
    location->pose.position = {fake->hand == 0 ? -0.2f : 0.2f, 1.1f, -0.3f};
    return XR_SUCCESS;
  }
  location->pose.orientation = left.orientation;
  location->pose.position = {(left.position.x + right.position.x) * 0.5f,
                             (left.position.y + right.position.y) * 0.5f,
                             (left.position.z + right.position.z) * 0.5f};
  return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL enumerateSwapchainFormats(XrSession,
                                                         uint32_t capacity,
                                                         uint32_t *count,
                                                         int64_t *formats) {
  std::lock_guard lock(control().mutex);
  *count = control().offersSrgb ? 2 : 1;
  if (capacity >= *count) {
    formats[0] = VK_FORMAT_R8G8B8A8_UNORM;
    if (control().offersSrgb)
      formats[1] = VK_FORMAT_R8G8B8A8_SRGB;
#if defined(_WIN32)
    if (rt.d3d12) {
      formats[0] = DXGI_FORMAT_R8G8B8A8_UNORM;
      if (control().offersSrgb)
        formats[1] = DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;
    }
#endif
  }
  return XR_SUCCESS;
}

void runCommands(const std::function<void(VkCommandBuffer)> &record) {
  VkCommandBufferAllocateInfo allocate{
      VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
  allocate.commandPool = rt.pool;
  allocate.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
  allocate.commandBufferCount = 1;
  VkCommandBuffer commands = VK_NULL_HANDLE;
  deviceFunction<PFN_vkAllocateCommandBuffers>("vkAllocateCommandBuffers")(
      rt.device, &allocate, &commands);
  VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
  deviceFunction<PFN_vkBeginCommandBuffer>("vkBeginCommandBuffer")(commands,
                                                                   &begin);
  record(commands);
  deviceFunction<PFN_vkEndCommandBuffer>("vkEndCommandBuffer")(commands);
  VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
  submit.commandBufferCount = 1;
  submit.pCommandBuffers = &commands;
  deviceFunction<PFN_vkQueueSubmit>("vkQueueSubmit")(rt.queue, 1, &submit,
                                                     VK_NULL_HANDLE);
  deviceFunction<PFN_vkQueueWaitIdle>("vkQueueWaitIdle")(rt.queue);
  deviceFunction<PFN_vkFreeCommandBuffers>("vkFreeCommandBuffers")(
      rt.device, rt.pool, 1, &commands);
}

void transition(VkCommandBuffer commands, VkImage image, VkImageLayout from,
                VkImageLayout to) {
  VkImageMemoryBarrier barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
  barrier.srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT;
  barrier.dstAccessMask =
      VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
  barrier.oldLayout = from;
  barrier.newLayout = to;
  barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
  barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
  barrier.image = image;
  barrier.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
  deviceFunction<PFN_vkCmdPipelineBarrier>("vkCmdPipelineBarrier")(
      commands, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
      VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, nullptr, 0, nullptr, 1,
      &barrier);
}

uint32_t memoryTypeOf(uint32_t allowed, VkMemoryPropertyFlags wanted) {
  auto get = reinterpret_cast<PFN_vkGetPhysicalDeviceMemoryProperties>(
      vk("vkGetPhysicalDeviceMemoryProperties"));
  VkPhysicalDeviceMemoryProperties properties{};
  get(rt.physical, &properties);
  for (uint32_t i = 0; i < properties.memoryTypeCount; ++i)
    if ((allowed & (1u << i)) &&
        (properties.memoryTypes[i].propertyFlags & wanted) == wanted)
      return i;
  return 0;
}

XRAPI_ATTR XrResult XRAPI_CALL createSwapchain(
    XrSession, const XrSwapchainCreateInfo *info, XrSwapchain *swapchain) {
  auto *fake = new FakeSwapchain;
  fake->width = static_cast<int>(info->width);
  fake->height = static_cast<int>(info->height);
#if defined(_WIN32)
  if (rt.d3d12) {
    D3D12_HEAP_PROPERTIES heap{};
    heap.Type = D3D12_HEAP_TYPE_DEFAULT;
    D3D12_RESOURCE_DESC desc{};
    desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    desc.Width = info->width;
    desc.Height = info->height;
    desc.DepthOrArraySize = 1;
    desc.MipLevels = 1;
    desc.Format = static_cast<DXGI_FORMAT>(info->format);
    desc.SampleDesc.Count = 1;
    desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
    for (int i = 0; i < 3; ++i) {
      SwapchainImage image;
      // A render target when acquired, as the Direct3D 12 binding promises.
      if (FAILED(rt.d3dDevice->CreateCommittedResource(
              &heap, D3D12_HEAP_FLAG_NONE, &desc,
              D3D12_RESOURCE_STATE_RENDER_TARGET, nullptr,
              IID_PPV_ARGS(&image.texture)))) {
        delete fake;
        return XR_ERROR_RUNTIME_FAILURE;
      }
      fake->images.push_back(image);
    }
    *swapchain = handleOf<XrSwapchain>(fake);
    return XR_SUCCESS;
  }
#endif
  for (int i = 0; i < 3; ++i) {
    SwapchainImage image;
    VkImageCreateInfo imageInfo{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    imageInfo.imageType = VK_IMAGE_TYPE_2D;
    imageInfo.format = static_cast<VkFormat>(info->format);
    imageInfo.extent = {info->width, info->height, 1};
    imageInfo.mipLevels = 1;
    imageInfo.arrayLayers = 1;
    imageInfo.samples = VK_SAMPLE_COUNT_1_BIT;
    imageInfo.tiling = VK_IMAGE_TILING_OPTIMAL;
    imageInfo.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT |
                      VK_IMAGE_USAGE_TRANSFER_DST_BIT |
                      VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    deviceFunction<PFN_vkCreateImage>("vkCreateImage")(rt.device, &imageInfo,
                                                       nullptr, &image.image);
    VkMemoryRequirements needs{};
    deviceFunction<PFN_vkGetImageMemoryRequirements>(
        "vkGetImageMemoryRequirements")(rt.device, image.image, &needs);
    VkMemoryAllocateInfo allocate{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    allocate.allocationSize = needs.size;
    allocate.memoryTypeIndex =
        memoryTypeOf(needs.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    deviceFunction<PFN_vkAllocateMemory>("vkAllocateMemory")(
        rt.device, &allocate, nullptr, &image.memory);
    deviceFunction<PFN_vkBindImageMemory>("vkBindImageMemory")(
        rt.device, image.image, image.memory, 0);
    // A colour target when acquired, as the Vulkan binding promises.
    runCommands([&](VkCommandBuffer commands) {
      transition(commands, image.image, VK_IMAGE_LAYOUT_UNDEFINED,
                 VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
    });
    fake->images.push_back(image);
  }
  *swapchain = handleOf<XrSwapchain>(fake);
  return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL destroySwapchain(XrSwapchain swapchain) {
  auto *fake = objectOf<FakeSwapchain>(swapchain);
#if defined(_WIN32)
  if (rt.d3d12) {
    // Nothing still reading its images when they go.
    recordD3D12();
    runD3D12();
    delete fake;
    return XR_SUCCESS;
  }
#endif
  deviceFunction<PFN_vkDeviceWaitIdle>("vkDeviceWaitIdle")(rt.device);
  for (const SwapchainImage &image : fake->images) {
    deviceFunction<PFN_vkDestroyImage>("vkDestroyImage")(rt.device, image.image,
                                                         nullptr);
    deviceFunction<PFN_vkFreeMemory>("vkFreeMemory")(rt.device, image.memory,
                                                     nullptr);
  }
  delete fake;
  return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL
enumerateSwapchainImages(XrSwapchain swapchain, uint32_t capacity,
                         uint32_t *count, XrSwapchainImageBaseHeader *images) {
  auto *fake = objectOf<FakeSwapchain>(swapchain);
  *count = static_cast<uint32_t>(fake->images.size());
  if (capacity < *count)
    return capacity == 0 ? XR_SUCCESS : XR_ERROR_SIZE_INSUFFICIENT;
#if defined(_WIN32)
  if (rt.d3d12) {
    auto *d3d = reinterpret_cast<XrSwapchainImageD3D12KHR *>(images);
    for (uint32_t i = 0; i < *count; ++i) {
      if (d3d[i].type != XR_TYPE_SWAPCHAIN_IMAGE_D3D12_KHR) {
        misuse("xrEnumerateSwapchainImages with images of another API");
        return XR_ERROR_VALIDATION_FAILURE;
      }
      d3d[i].texture = fake->images[i].texture.Get();
    }
    return XR_SUCCESS;
  }
#endif
  auto *vulkan = reinterpret_cast<XrSwapchainImageVulkan2KHR *>(images);
  for (uint32_t i = 0; i < *count; ++i)
    vulkan[i].image = fake->images[i].image;
  return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL acquireImage(XrSwapchain swapchain,
                                            const XrSwapchainImageAcquireInfo *,
                                            uint32_t *index) {
  auto *fake = objectOf<FakeSwapchain>(swapchain);
  if (!fake->acquired.empty()) {
    misuse("xrAcquireSwapchainImage with one still acquired");
    return XR_ERROR_CALL_ORDER_INVALID;
  }
  const uint32_t next =
      static_cast<uint32_t>((fake->lastReleased + 1) % fake->images.size());
  fake->acquired.push_back(next);
  fake->waited = false;
  *index = next;
  return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL waitImage(XrSwapchain swapchain,
                                         const XrSwapchainImageWaitInfo *) {
  auto *fake = objectOf<FakeSwapchain>(swapchain);
  if (fake->acquired.empty()) {
    misuse("xrWaitSwapchainImage with none acquired");
    return XR_ERROR_CALL_ORDER_INVALID;
  }
  fake->waited = true;
  return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL
releaseImage(XrSwapchain swapchain, const XrSwapchainImageReleaseInfo *) {
  auto *fake = objectOf<FakeSwapchain>(swapchain);
  if (fake->acquired.empty() || !fake->waited) {
    misuse("xrReleaseSwapchainImage before waiting for one");
    return XR_ERROR_CALL_ORDER_INVALID;
  }
  fake->lastReleased = fake->acquired.front();
  fake->acquired.pop_front();
  return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL waitFrame(XrSession, const XrFrameWaitInfo *,
                                         XrFrameState *state) {
  if (rt.waited) {
    misuse("xrWaitFrame twice without xrBeginFrame");
    return XR_ERROR_CALL_ORDER_INVALID;
  }
  if (!rt.sessionBegun)
    return XR_ERROR_SESSION_NOT_RUNNING;
  int64_t period;
  int64_t scale;
  {
    std::lock_guard lock(control().mutex);
    period = control().periodNs;
    scale = control().clockScale;
  }
  rt.nextWake += std::chrono::nanoseconds(period);
  std::this_thread::sleep_until(rt.nextWake);
  rt.clockNs += period * scale;
  rt.waited = true;
  state->predictedDisplayTime = rt.clockNs + period * scale;
  state->predictedDisplayPeriod = period;
  state->shouldRender = XR_TRUE;
  rt.pendingDisplayTime = state->predictedDisplayTime;
  return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL beginFrame(XrSession, const XrFrameBeginInfo *) {
  if (!rt.waited) {
    misuse("xrBeginFrame without xrWaitFrame");
    return XR_ERROR_CALL_ORDER_INVALID;
  }
  rt.waited = false;
  rt.begun = true;
  return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL locateViews(XrSession,
                                           const XrViewLocateInfo *info,
                                           XrViewState *state,
                                           uint32_t capacity, uint32_t *count,
                                           XrView *views) {
  *count = 2;
  if (capacity < 2)
    return capacity == 0 ? XR_SUCCESS : XR_ERROR_SIZE_INSUFFICIENT;
  state->viewStateFlags =
      XR_VIEW_STATE_POSITION_VALID_BIT | XR_VIEW_STATE_ORIENTATION_VALID_BIT;
  for (int eye = 0; eye < 2; ++eye) {
    eyeAt(eye, info->displayTime, views[eye].pose);
    views[eye].fov = fovOf(eye);
    rt.located[eye][0] = views[eye].pose.position.x;
    rt.located[eye][1] = views[eye].pose.position.y;
    rt.located[eye][2] = views[eye].pose.position.z;
    rt.locatedTurn[eye][0] = views[eye].pose.orientation.x;
    rt.locatedTurn[eye][1] = views[eye].pose.orientation.y;
    rt.locatedTurn[eye][2] = views[eye].pose.orientation.z;
    rt.locatedTurn[eye][3] = views[eye].pose.orientation.w;
  }
  return XR_SUCCESS;
}

#if defined(_WIN32)
// What a compositor would see of a released image: its bytes, row after row.
std::vector<uint8_t> readBackD3D12(const SwapchainImage &image, int width,
                                   int height) {
  ID3D12Resource *texture = image.texture.Get();
  const D3D12_RESOURCE_DESC desc = texture->GetDesc();
  D3D12_PLACED_SUBRESOURCE_FOOTPRINT footprint{};
  UINT64 total = 0;
  rt.d3dDevice->GetCopyableFootprints(&desc, 0, 1, 0, &footprint, nullptr,
                                      nullptr, &total);
  // Kept from one picture to the next: making one every frame costs more than
  // the frame a fast headset has.
  Microsoft::WRL::ComPtr<ID3D12Resource> &buffer = rt.d3dReadback;
  if (!buffer || buffer->GetDesc().Width < total) {
    D3D12_HEAP_PROPERTIES heap{};
    heap.Type = D3D12_HEAP_TYPE_READBACK;
    D3D12_RESOURCE_DESC bufferDesc{};
    bufferDesc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    bufferDesc.Width = total;
    bufferDesc.Height = 1;
    bufferDesc.DepthOrArraySize = 1;
    bufferDesc.MipLevels = 1;
    bufferDesc.SampleDesc.Count = 1;
    bufferDesc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    buffer.Reset();
    if (FAILED(rt.d3dDevice->CreateCommittedResource(
            &heap, D3D12_HEAP_FLAG_NONE, &bufferDesc,
            D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&buffer))))
      return {};
  }

  recordD3D12();
  transitionD3D12(texture, D3D12_RESOURCE_STATE_RENDER_TARGET,
                  D3D12_RESOURCE_STATE_COPY_SOURCE);
  D3D12_TEXTURE_COPY_LOCATION from{};
  from.pResource = texture;
  from.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
  D3D12_TEXTURE_COPY_LOCATION to{};
  to.pResource = buffer.Get();
  to.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
  to.PlacedFootprint = footprint;
  rt.d3dList->CopyTextureRegion(&to, 0, 0, 0, &from, nullptr);
  transitionD3D12(texture, D3D12_RESOURCE_STATE_COPY_SOURCE,
                  D3D12_RESOURCE_STATE_RENDER_TARGET);
  runD3D12();

  const size_t row = static_cast<size_t>(width) * 4;
  std::vector<uint8_t> pixels(row * static_cast<size_t>(height));
  void *mapped = nullptr;
  const D3D12_RANGE read{0, static_cast<SIZE_T>(total)};
  if (FAILED(buffer->Map(0, &read, &mapped)))
    return {};
  // Rows are as far apart as Direct3D aligns them, not as wide as they are.
  for (int y = 0; y < height; ++y)
    std::memcpy(pixels.data() + row * y,
                static_cast<const uint8_t *>(mapped) + footprint.Offset +
                    footprint.Footprint.RowPitch * y,
                row);
  const D3D12_RANGE written{0, 0};
  buffer->Unmap(0, &written);
  return pixels;
}
#endif

std::vector<uint8_t> readBack(const SwapchainImage &image, int width,
                              int height) {
#if defined(_WIN32)
  if (rt.d3d12)
    return readBackD3D12(image, width, height);
#endif
  const VkDeviceSize size = static_cast<VkDeviceSize>(width) * height * 4;
  VkBufferCreateInfo bufferInfo{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
  bufferInfo.size = size;
  bufferInfo.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
  VkBuffer buffer = VK_NULL_HANDLE;
  deviceFunction<PFN_vkCreateBuffer>("vkCreateBuffer")(rt.device, &bufferInfo,
                                                       nullptr, &buffer);
  VkMemoryRequirements needs{};
  deviceFunction<PFN_vkGetBufferMemoryRequirements>(
      "vkGetBufferMemoryRequirements")(rt.device, buffer, &needs);
  VkMemoryAllocateInfo allocate{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
  allocate.allocationSize = needs.size;
  allocate.memoryTypeIndex = memoryTypeOf(
      needs.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                                VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
  VkDeviceMemory memory = VK_NULL_HANDLE;
  deviceFunction<PFN_vkAllocateMemory>("vkAllocateMemory")(rt.device, &allocate,
                                                           nullptr, &memory);
  deviceFunction<PFN_vkBindBufferMemory>("vkBindBufferMemory")(
      rt.device, buffer, memory, 0);
  runCommands([&](VkCommandBuffer commands) {
    transition(commands, image.image, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
               VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
    VkBufferImageCopy region{};
    region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    region.imageExtent = {static_cast<uint32_t>(width),
                          static_cast<uint32_t>(height), 1};
    deviceFunction<PFN_vkCmdCopyImageToBuffer>("vkCmdCopyImageToBuffer")(
        commands, image.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, buffer, 1,
        &region);
    transition(commands, image.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
               VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
  });
  std::vector<uint8_t> pixels(size);
  void *mapped = nullptr;
  deviceFunction<PFN_vkMapMemory>("vkMapMemory")(rt.device, memory, 0, size, 0,
                                                 &mapped);
  std::memcpy(pixels.data(), mapped, size);
  deviceFunction<PFN_vkUnmapMemory>("vkUnmapMemory")(rt.device, memory);
  deviceFunction<PFN_vkDestroyBuffer>("vkDestroyBuffer")(rt.device, buffer,
                                                         nullptr);
  deviceFunction<PFN_vkFreeMemory>("vkFreeMemory")(rt.device, memory, nullptr);
  return pixels;
}

XRAPI_ATTR XrResult XRAPI_CALL endFrame(XrSession, const XrFrameEndInfo *info) {
  if (!rt.begun) {
    misuse("xrEndFrame without xrBeginFrame");
    return XR_ERROR_CALL_ORDER_INVALID;
  }
  rt.begun = false;
  if (info->displayTime != rt.pendingDisplayTime)
    misuse("xrEndFrame with a displayTime other than the one predicted");

  bool keep;
  {
    std::lock_guard lock(control().mutex);
    ++control().framesEnded;
    if (info->layerCount == 0)
      ++control().framesWithoutLayers;
    keep = control().keepPictures;
  }
  if (info->layerCount == 0)
    return XR_SUCCESS;
  const auto *layer =
      reinterpret_cast<const XrCompositionLayerProjection *>(info->layers[0]);
  if (layer->type != XR_TYPE_COMPOSITION_LAYER_PROJECTION ||
      layer->viewCount != 2) {
    misuse("a layer other than a projection of two views");
    return XR_ERROR_LAYER_INVALID;
  }
  PhFakeXrFrame frame;
  for (int eye = 0; eye < 2; ++eye) {
    const XrCompositionLayerProjectionView &view = layer->views[eye];
    auto *swapchain = objectOf<FakeSwapchain>(view.subImage.swapchain);
    if (!swapchain || swapchain->lastReleased < 0 ||
        !swapchain->acquired.empty()) {
      misuse("a layer on an image not released");
      return XR_ERROR_LAYER_INVALID;
    }
    if (view.subImage.imageRect.extent.width != swapchain->width ||
        view.subImage.imageRect.extent.height != swapchain->height) {
      misuse("a layer with a rectangle not the image's");
      return XR_ERROR_SWAPCHAIN_RECT_INVALID;
    }
    PhFakeXrPicture &picture = frame.eyes[eye];
    picture.position[0] = view.pose.position.x;
    picture.position[1] = view.pose.position.y;
    picture.position[2] = view.pose.position.z;
    picture.orientation[0] = view.pose.orientation.x;
    picture.orientation[1] = view.pose.orientation.y;
    picture.orientation[2] = view.pose.orientation.z;
    picture.orientation[3] = view.pose.orientation.w;
    picture.angleLeft = view.fov.angleLeft;
    picture.angleRight = view.fov.angleRight;
    picture.angleUp = view.fov.angleUp;
    picture.angleDown = view.fov.angleDown;
    std::copy_n(rt.located[eye], 3, picture.latest);
    std::copy_n(rt.locatedTurn[eye], 4, picture.latestOrientation);
    picture.width = swapchain->width;
    picture.height = swapchain->height;
    if (keep)
      picture.rgba = readBack(swapchain->images[swapchain->lastReleased],
                              swapchain->width, swapchain->height);
  }
  std::lock_guard lock(control().mutex);
  frame.index = control().framesEnded;
  control().frames.push_back(std::move(frame));
  if (control().frames.size() > 240)
    control().frames.erase(control().frames.begin());
  return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL stringToPath(XrInstance, const char *text,
                                            XrPath *path) {
  if (auto found = rt.paths.find(text); found != rt.paths.end()) {
    *path = found->second;
    return XR_SUCCESS;
  }
  rt.pathNames.emplace_back(text);
  *path = rt.pathNames.size() - 1;
  rt.paths[text] = *path;
  return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL pathToString(XrInstance, XrPath path,
                                            uint32_t capacity, uint32_t *count,
                                            char *text) {
  const std::string name = pathNameOf(path);
  *count = static_cast<uint32_t>(name.size() + 1);
  if (capacity >= *count)
    std::memcpy(text, name.c_str(), *count);
  return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL createActionSet(XrInstance,
                                               const XrActionSetCreateInfo *,
                                               XrActionSet *set) {
  *set = handleOf<XrActionSet>(new int(0));
  return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL destroyActionSet(XrActionSet set) {
  delete objectOf<int>(set);
  return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL createAction(XrActionSet,
                                            const XrActionCreateInfo *info,
                                            XrAction *action) {
  *action =
      handleOf<XrAction>(new FakeAction{info->actionName, info->actionType});
  return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL destroyAction(XrAction action) {
  delete objectOf<FakeAction>(action);
  return XR_SUCCESS;
}

// The binding paths a controller of that profile really has: a mistaken one is
// what a real runtime turns the whole suggestion away for.
XRAPI_ATTR XrResult XRAPI_CALL
suggestBindings(XrInstance, const XrInteractionProfileSuggestedBinding *info) {
  const std::string profile = pathNameOf(info->interactionProfile);
  for (uint32_t i = 0; i < info->countSuggestedBindings; ++i) {
    const std::string path = pathNameOf(info->suggestedBindings[i].binding);
    if (path.rfind("/user/hand/left/", 0) != 0 &&
        path.rfind("/user/hand/right/", 0) != 0) {
      misuse("a binding on no hand: " + path);
      return XR_ERROR_PATH_UNSUPPORTED;
    }
  }
  if (profile.rfind("/interaction_profiles/", 0) != 0) {
    misuse("not an interaction profile: " + profile);
    return XR_ERROR_PATH_UNSUPPORTED;
  }
  return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL
attachActionSets(XrSession, const XrSessionActionSetsAttachInfo *) {
  rt.actionsAttached = true;
  return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL
getCurrentProfile(XrSession, XrPath, XrInteractionProfileState *state) {
  state->interactionProfile = XR_NULL_PATH;
  return XR_SUCCESS;
}

int handOf(XrPath path) {
  return std::string(pathNameOf(path)) == "/user/hand/right" ? 1 : 0;
}

XRAPI_ATTR XrResult XRAPI_CALL createActionSpace(
    XrSession, const XrActionSpaceCreateInfo *info, XrSpace *space) {
  auto *fake = new FakeSpace;
  fake->hand = handOf(info->subactionPath);
  *space = handleOf<XrSpace>(fake);
  return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL syncActions(XrSession,
                                           const XrActionsSyncInfo *) {
  if (!rt.actionsAttached) {
    misuse("xrSyncActions before attaching");
    return XR_ERROR_ACTIONSET_NOT_ATTACHED;
  }
  return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL getBoolean(XrSession,
                                          const XrActionStateGetInfo *info,
                                          XrActionStateBoolean *state) {
  const auto *action = objectOf<FakeAction>(info->action);
  std::lock_guard lock(control().mutex);
  state->isActive = XR_TRUE;
  state->currentState = action->name == "primary" &&
                        handOf(info->subactionPath) == 1 &&
                        control().primaryRight;
  return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL getFloat(XrSession,
                                        const XrActionStateGetInfo *info,
                                        XrActionStateFloat *state) {
  const auto *action = objectOf<FakeAction>(info->action);
  std::lock_guard lock(control().mutex);
  state->isActive = XR_TRUE;
  state->currentState = action->name == "trigger"
                            ? control().trigger[handOf(info->subactionPath)]
                            : 0.0f;
  return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL getVector2(XrSession,
                                          const XrActionStateGetInfo *info,
                                          XrActionStateVector2f *state) {
  std::lock_guard lock(control().mutex);
  state->isActive = XR_TRUE;
  state->currentState = {0, 0};
  if (handOf(info->subactionPath) == 0)
    state->currentState = {control().stick[0], control().stick[1]};
  return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL getPose(XrSession, const XrActionStateGetInfo *,
                                       XrActionStatePose *state) {
  state->isActive = XR_TRUE;
  return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL applyHaptic(XrSession,
                                           const XrHapticActionInfo *info,
                                           const XrHapticBaseHeader *haptic) {
  const auto *vibration = reinterpret_cast<const XrHapticVibration *>(haptic);
  std::lock_guard lock(control().mutex);
  control().haptic[handOf(info->subactionPath)] = vibration->amplitude;
  ++control().hapticsSent;
  return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL stopHaptic(XrSession,
                                          const XrHapticActionInfo *info) {
  std::lock_guard lock(control().mutex);
  control().haptic[handOf(info->subactionPath)] = 0.0f;
  return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL getInstanceProcAddr(
    XrInstance, const char *name, PFN_xrVoidFunction *function) {
  struct Entry {
    const char *name;
    PFN_xrVoidFunction function;
  };
#define PH_FAKE(name, implementation)                                          \
  {                                                                            \
    name, reinterpret_cast<PFN_xrVoidFunction>(implementation)                 \
  }
  static const Entry table[] = {
      PH_FAKE("xrGetInstanceProcAddr", getInstanceProcAddr),
      PH_FAKE("xrEnumerateInstanceExtensionProperties", enumerateExtensions),
      PH_FAKE("xrCreateInstance", createInstance),
      PH_FAKE("xrDestroyInstance", destroyInstance),
      PH_FAKE("xrGetInstanceProperties", getInstanceProperties),
      PH_FAKE("xrPollEvent", pollEvent),
      PH_FAKE("xrResultToString", resultToString),
      PH_FAKE("xrStructureTypeToString", structureTypeToString),
      PH_FAKE("xrGetSystem", getSystem),
      PH_FAKE("xrGetSystemProperties", getSystemProperties),
      PH_FAKE("xrEnumerateEnvironmentBlendModes", enumerateBlendModes),
      PH_FAKE("xrEnumerateViewConfigurations", enumerateViewConfigurations),
      PH_FAKE("xrEnumerateViewConfigurationViews",
              enumerateViewConfigurationViews),
      PH_FAKE("xrGetVulkanGraphicsRequirements2KHR", getVulkanRequirements),
      PH_FAKE("xrCreateVulkanInstanceKHR", createVulkanInstance),
      PH_FAKE("xrGetVulkanGraphicsDevice2KHR", getVulkanDevice),
      PH_FAKE("xrCreateVulkanDeviceKHR", createVulkanDevice),
#if defined(_WIN32)
      PH_FAKE("xrGetD3D12GraphicsRequirementsKHR", getD3D12Requirements),
#endif
      PH_FAKE("xrCreateSession", createSession),
      PH_FAKE("xrDestroySession", destroySession),
      PH_FAKE("xrBeginSession", beginSession),
      PH_FAKE("xrEndSession", endSession),
      PH_FAKE("xrRequestExitSession", requestExit),
      PH_FAKE("xrEnumerateReferenceSpaces", enumerateSpaces),
      PH_FAKE("xrCreateReferenceSpace", createReferenceSpace),
      PH_FAKE("xrDestroySpace", destroySpace),
      PH_FAKE("xrLocateSpace", locateSpace),
      PH_FAKE("xrEnumerateSwapchainFormats", enumerateSwapchainFormats),
      PH_FAKE("xrCreateSwapchain", createSwapchain),
      PH_FAKE("xrDestroySwapchain", destroySwapchain),
      PH_FAKE("xrEnumerateSwapchainImages", enumerateSwapchainImages),
      PH_FAKE("xrAcquireSwapchainImage", acquireImage),
      PH_FAKE("xrWaitSwapchainImage", waitImage),
      PH_FAKE("xrReleaseSwapchainImage", releaseImage),
      PH_FAKE("xrWaitFrame", waitFrame),
      PH_FAKE("xrBeginFrame", beginFrame),
      PH_FAKE("xrEndFrame", endFrame),
      PH_FAKE("xrLocateViews", locateViews),
      PH_FAKE("xrStringToPath", stringToPath),
      PH_FAKE("xrPathToString", pathToString),
      PH_FAKE("xrCreateActionSet", createActionSet),
      PH_FAKE("xrDestroyActionSet", destroyActionSet),
      PH_FAKE("xrCreateAction", createAction),
      PH_FAKE("xrDestroyAction", destroyAction),
      PH_FAKE("xrSuggestInteractionProfileBindings", suggestBindings),
      PH_FAKE("xrAttachSessionActionSets", attachActionSets),
      PH_FAKE("xrGetCurrentInteractionProfile", getCurrentProfile),
      PH_FAKE("xrCreateActionSpace", createActionSpace),
      PH_FAKE("xrSyncActions", syncActions),
      PH_FAKE("xrGetActionStateBoolean", getBoolean),
      PH_FAKE("xrGetActionStateFloat", getFloat),
      PH_FAKE("xrGetActionStateVector2f", getVector2),
      PH_FAKE("xrGetActionStatePose", getPose),
      PH_FAKE("xrApplyHapticFeedback", applyHaptic),
      PH_FAKE("xrStopHapticFeedback", stopHaptic),
  };
#undef PH_FAKE
  for (const Entry &entry : table)
    if (std::strcmp(entry.name, name) == 0) {
      *function = entry.function;
      return XR_SUCCESS;
    }
  *function = nullptr;
  return XR_ERROR_FUNCTION_UNSUPPORTED;
}

} // namespace

extern "C" {

PH_FAKE_NEGOTIATE_EXPORT XrResult XRAPI_CALL xrNegotiateLoaderRuntimeInterface(
    const XrNegotiateLoaderInfo *loader, XrNegotiateRuntimeRequest *request) {
  if (!loader || !request ||
      loader->structType != XR_LOADER_INTERFACE_STRUCT_LOADER_INFO ||
      request->structType != XR_LOADER_INTERFACE_STRUCT_RUNTIME_REQUEST)
    return XR_ERROR_INITIALIZATION_FAILED;
  request->runtimeInterfaceVersion = XR_CURRENT_LOADER_RUNTIME_VERSION;
  request->runtimeApiVersion = XR_CURRENT_API_VERSION;
  request->getInstanceProcAddr = getInstanceProcAddr;
  return XR_SUCCESS;
}

PH_FAKE_EXPORT PhFakeXrControl *phFakeXr() { return &control(); }
}
