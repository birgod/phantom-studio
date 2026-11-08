#include "PhOpenXrDeviceResource.hpp"
#include "PhOpenXrMath.hpp"
#include "PhXrGraphics.hpp"
#include <PhEngine.hpp>
#include <PhFrameStamp.hpp>
#include <PhGamepadResource.hpp>
#include <PhGpuDevice.hpp>
#include <PhGpuServer.hpp>
#include <PhLog.hpp>
#include <PhMeta.hpp>
#include <PhReflection.hpp>
#include <PhSceneRuntime.hpp>
#include <PhSensors.hpp>
#include <PhThread.hpp>
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstring>
#include <format>
#include <mutex>
#include <optional>
#include <thread>
#include <vector>

namespace {

constexpr int kEyes = 2;
constexpr int kHands = 2;
// Sessions that cannot start say why and try again.
constexpr auto kRetry = std::chrono::seconds(2);
// A rumble is sent for this long and sent again, so that it ends by itself if
// we do.
constexpr XrDuration kRumbleNs = 500'000'000;

std::mutex &allMutex() {
  static std::mutex mutex;
  return mutex;
}
std::vector<PhOpenXrDeviceResource::Impl *> &allDevices() {
  static std::vector<PhOpenXrDeviceResource::Impl *> devices;
  return devices;
}

std::string xrResultName(XrInstance instance, XrResult result) {
  char text[XR_MAX_RESULT_STRING_SIZE] = {};
  if (instance && XR_SUCCEEDED(xrResultToString(instance, result, text)))
    return text;
  return std::format("error {}", static_cast<int>(result));
}

XrPath pathOf(XrInstance instance, const std::string &text) {
  XrPath path = XR_NULL_PATH;
  xrStringToPath(instance, text.c_str(), &path);
  return path;
}

// What a picture was drawn from, kept until it has been handed in.
struct EyePlace {
  uint64_t tag = 0;
  XrPosef pose{};
  XrFovf fov{};
};

} // namespace

struct PhOpenXrDeviceResource::Impl {
  std::shared_ptr<PhPoseSensor> head = std::make_shared<PhPoseSensor>("Head");
  std::array<std::shared_ptr<PhPoseSensor>, kEyes> eyes = {
      std::make_shared<PhPoseSensor>("Left Eye"),
      std::make_shared<PhPoseSensor>("Right Eye")};
  std::array<std::shared_ptr<PhPoseSensor>, kHands> hands = {
      std::make_shared<PhPoseSensor>("Left Hand"),
      std::make_shared<PhPoseSensor>("Right Hand")};
  std::array<std::shared_ptr<PhPoseSensor>, kHands> aims = {
      std::make_shared<PhPoseSensor>("Left Aim"),
      std::make_shared<PhPoseSensor>("Right Aim")};
  std::shared_ptr<PhGamepadSensor> pad =
      std::make_shared<PhGamepadSensor>("Gamepad");
  std::array<std::shared_ptr<PhActuator>, kHands> rumble = {
      std::make_shared<PhActuator>(PhActuatorType::Level, "Rumble Left"),
      std::make_shared<PhActuator>(PhActuatorType::Level, "Rumble Right")};

  mutable std::mutex mutex;
  std::string status = "Not in use.";
  std::string runtimeName;
  float renderScale = 1.0f;
  int eyeWidth = 0;
  int eyeHeight = 0;
  // The view asked for, as the session picks it up at the top of each frame.
  std::weak_ptr<PhSceneRuntime> viewRuntime;
  std::string viewNode;
  float nearPlane = 0.05f;
  float farPlane = 1000.0f;

  PhOpenXrDeviceResource *owner = nullptr;
  std::atomic<bool> restart{false};
  std::atomic<uint64_t> framesShown{0};
  std::atomic<uint64_t> framesBlank{0};
  std::atomic<uint64_t> framesRefused{0};
  std::atomic<uint64_t> bindingsRefused{0};
  std::jthread thread;

  Impl() {
    std::lock_guard lock(allMutex());
    allDevices().push_back(this);
  }
  ~Impl() {
    stop();
    std::lock_guard lock(allMutex());
    std::erase(allDevices(), this);
  }

  void say(std::string text) {
    std::lock_guard lock(mutex);
    if (status == text)
      return;
    status = std::move(text);
  }

  void start() {
    if (thread.joinable())
      return;
    thread = std::jthread([this](std::stop_token stop) { run(stop); });
  }
  void stop() {
    if (!thread.joinable())
      return;
    thread.request_stop();
    thread.join();
    thread = std::jthread();
    if (owner)
      owner->setStreaming(false);
    say("Not in use.");
  }

  // One open-run-close of a session at a time, for as long as the device is
  // used.
  void run(std::stop_token stop) {
    PhThread::setCurrentThreadName("PhOpenXR");
    while (!stop.stop_requested()) {
      restart = false;
      std::string why;
      runSession(stop, why);
      owner->setStreaming(false);
      if (stop.stop_requested())
        break;
      if (!why.empty()) {
        say(why);
        const auto until = std::chrono::steady_clock::now() + kRetry;
        while (!stop.stop_requested() && !restart &&
               std::chrono::steady_clock::now() < until)
          std::this_thread::sleep_for(std::chrono::milliseconds(20));
      }
    }
  }

  void runSession(std::stop_token stop, std::string &why);
};

namespace {

// Everything of one session, gone together however it ends. The headset's
// graphics device outlives it for as long as the engine still has pictures
// open on it.
struct Session {
  PhOpenXrDeviceResource::Impl &device;
  XrInstance instance = XR_NULL_HANDLE;
  XrSystemId system = XR_NULL_SYSTEM_ID;
  XrSession session = XR_NULL_HANDLE;
  XrSpace space = XR_NULL_HANDLE;
  XrSpace viewSpace = XR_NULL_HANDLE;
  XrEnvironmentBlendMode blendMode = XR_ENVIRONMENT_BLEND_MODE_OPAQUE;
  std::shared_ptr<PhXrGraphics> graphics;
  uint32_t width = 0;
  uint32_t height = 0;

  struct Eye {
    XrSwapchain swapchain = XR_NULL_HANDLE;
    std::vector<uint64_t> images;
    PhXrGraphics::Shared shared;
    uint64_t viewportId = 0;
    std::array<EyePlace, 16> places{};
    size_t nextPlace = 0;
    // The picture the engine last gave us, by its tag.
    int shownIndex = -1;
    uint64_t shownTag = 0;
  };
  std::array<Eye, kEyes> eyes;

  struct Actions {
    XrActionSet set = XR_NULL_HANDLE;
    XrAction grip = XR_NULL_HANDLE;
    XrAction aim = XR_NULL_HANDLE;
    XrAction trigger = XR_NULL_HANDLE;
    XrAction squeeze = XR_NULL_HANDLE;
    XrAction stick = XR_NULL_HANDLE;
    XrAction stickClick = XR_NULL_HANDLE;
    XrAction primary = XR_NULL_HANDLE;
    XrAction secondary = XR_NULL_HANDLE;
    XrAction menu = XR_NULL_HANDLE;
    XrAction haptic = XR_NULL_HANDLE;
    std::array<XrPath, kHands> handPath{XR_NULL_PATH, XR_NULL_PATH};
    std::array<XrSpace, kHands> gripSpace{XR_NULL_HANDLE, XR_NULL_HANDLE};
    std::array<XrSpace, kHands> aimSpace{XR_NULL_HANDLE, XR_NULL_HANDLE};
  } actions;
  std::array<int64_t, kHands> rumbleUntil{0, 0};
  std::array<float, kHands> rumbleSent{0.0f, 0.0f};
  std::optional<PhGamepadFrame> padSent;
  uint64_t sequence = 0;
  uint64_t nextTag = 1;
  XrResult refusedWith = XR_SUCCESS;
  // The view as last acted on.
  std::shared_ptr<PhSceneRuntime> runtime;
  std::string anchorNode;
  float nearPlane = 0.05f;
  float farPlane = 1000.0f;

  ~Session() { close(); }

  void forgetView() {
    if (!runtime)
      return;
    runtime->setStepsOnRequest(false);
    for (Eye &eye : eyes)
      if (eye.viewportId)
        runtime->removeRenderRequest(eye.viewportId);
    runtime.reset();
    anchorNode.clear();
  }

  void close() {
    forgetView();
    for (Eye &eye : eyes) {
      if (eye.swapchain)
        xrDestroySwapchain(eye.swapchain);
      eye.swapchain = XR_NULL_HANDLE;
      eye.shared = {};
    }
    if (viewSpace)
      xrDestroySpace(viewSpace);
    if (space)
      xrDestroySpace(space);
    viewSpace = space = XR_NULL_HANDLE;
    if (session)
      xrDestroySession(session);
    session = XR_NULL_HANDLE;
    if (actions.set)
      xrDestroyActionSet(actions.set);
    actions.set = XR_NULL_HANDLE;
    if (instance)
      xrDestroyInstance(instance);
    instance = XR_NULL_HANDLE;
  }

  bool open(std::string &why);
  bool makeActions(std::string &why);
  void suggest(const char *profile,
               const std::vector<std::pair<XrAction, std::string>> &bindings);
  bool makeSwapchains(std::string &why);
  void frame();
  void takeTheView();
  void publishPoses(XrTime time, const XrView (&views)[kEyes], bool haveViews);
  void publishControllers(XrTime time);
  void sendRumble(int64_t nowNs);
  bool handIn(Eye &eye, XrCompositionLayerProjectionView &layerView);
};

bool Session::open(std::string &why) {
  // The headset is given pictures in the API the engine draws them with: the
  // engine opens no images of another.
  auto *gpu = PhEngine::getInstance().getSubsystem<PhGpuServer>();
  auto *gpuDevice = gpu ? gpu->getDevice() : nullptr;
  if (!gpuDevice) {
    why = "The engine has no GPU device.";
    return false;
  }
  const std::string driver = gpuDevice->getDriverName();
  const char *graphicsExtension = PhXrGraphics::extensionFor(driver);
  if (!graphicsExtension) {
    why = std::format("The engine draws with {}, which has no way to a "
                      "headset.",
                      driver.empty() ? std::string("no GPU driver") : driver);
    return false;
  }

  // The runtime speaks 1.0 at the least, whichever newer version this was built
  // against: asking for more turns away the older ones for nothing.
  const char *extensions[] = {graphicsExtension};
  XrInstanceCreateInfo info{XR_TYPE_INSTANCE_CREATE_INFO};
  std::strncpy(info.applicationInfo.applicationName, "Phantom Studio",
               XR_MAX_APPLICATION_NAME_SIZE - 1);
  std::strncpy(info.applicationInfo.engineName, "Phantom",
               XR_MAX_ENGINE_NAME_SIZE - 1);
  info.applicationInfo.apiVersion = XR_MAKE_VERSION(1, 0, 0);
  info.enabledExtensionCount = 1;
  info.enabledExtensionNames = extensions;
  XrResult result = xrCreateInstance(&info, &instance);
  if (result == XR_ERROR_EXTENSION_NOT_PRESENT) {
    why = std::format("The OpenXR runtime has no {} support.",
                      PhXrGraphics::nameFor(driver));
    return false;
  }
  if (XR_FAILED(result)) {
    why = "No OpenXR runtime on this machine: install or start one (SteamVR, "
          "Monado, Meta Quest Link).";
    return false;
  }

  XrInstanceProperties properties{XR_TYPE_INSTANCE_PROPERTIES};
  if (XR_SUCCEEDED(xrGetInstanceProperties(instance, &properties))) {
    std::lock_guard lock(device.mutex);
    device.runtimeName = properties.runtimeName;
  }

  XrSystemGetInfo systemInfo{XR_TYPE_SYSTEM_GET_INFO};
  systemInfo.formFactor = XR_FORM_FACTOR_HEAD_MOUNTED_DISPLAY;
  result = xrGetSystem(instance, &systemInfo, &system);
  if (XR_FAILED(result)) {
    why = "No headset: is it connected and on?";
    return false;
  }

  uint32_t viewCount = 0;
  xrEnumerateViewConfigurationViews(instance, system,
                                    XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO,
                                    0, &viewCount, nullptr);
  std::vector<XrViewConfigurationView> views(viewCount,
                                             {XR_TYPE_VIEW_CONFIGURATION_VIEW});
  if (viewCount != kEyes ||
      XR_FAILED(xrEnumerateViewConfigurationViews(
          instance, system, XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO,
          viewCount, &viewCount, views.data()))) {
    why = "The headset does not show two eyes.";
    return false;
  }
  float scale = 1.0f;
  {
    std::lock_guard lock(device.mutex);
    scale = device.renderScale;
  }
  const auto scaled = [scale](uint32_t recommended, uint32_t most) {
    return std::clamp<uint32_t>(
        static_cast<uint32_t>(static_cast<float>(recommended) * scale), 16u,
        most);
  };
  width =
      scaled(views[0].recommendedImageRectWidth, views[0].maxImageRectWidth);
  height =
      scaled(views[0].recommendedImageRectHeight, views[0].maxImageRectHeight);
  {
    std::lock_guard lock(device.mutex);
    device.eyeWidth = static_cast<int>(width);
    device.eyeHeight = static_cast<int>(height);
  }

  uint32_t blendCount = 0;
  xrEnumerateEnvironmentBlendModes(instance, system,
                                   XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO, 0,
                                   &blendCount, nullptr);
  std::vector<XrEnvironmentBlendMode> blends(blendCount);
  if (blendCount)
    xrEnumerateEnvironmentBlendModes(instance, system,
                                     XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO,
                                     blendCount, &blendCount, blends.data());
  if (!blends.empty() &&
      std::find(blends.begin(), blends.end(),
                XR_ENVIRONMENT_BLEND_MODE_OPAQUE) == blends.end())
    blendMode = blends.front();

  // On the headset's GPU, and refused when that is not the engine's.
  graphics = PhXrGraphics::open(instance, system, *gpuDevice, why);
  if (!graphics)
    return false;

  XrSessionCreateInfo sessionInfo{XR_TYPE_SESSION_CREATE_INFO};
  sessionInfo.next = graphics->binding();
  sessionInfo.systemId = system;
  result = xrCreateSession(instance, &sessionInfo, &session);
  if (XR_FAILED(result)) {
    why = std::format("The OpenXR runtime would not start a session ({}).",
                      xrResultName(instance, result));
    return false;
  }

  // The floor of the room, where the runtime knows one; else where it says the
  // wearer started.
  uint32_t spaceCount = 0;
  xrEnumerateReferenceSpaces(session, 0, &spaceCount, nullptr);
  std::vector<XrReferenceSpaceType> spaces(spaceCount);
  xrEnumerateReferenceSpaces(session, spaceCount, &spaceCount, spaces.data());
  XrReferenceSpaceCreateInfo spaceInfo{XR_TYPE_REFERENCE_SPACE_CREATE_INFO};
  spaceInfo.poseInReferenceSpace.orientation.w = 1.0f;
  spaceInfo.referenceSpaceType =
      std::find(spaces.begin(), spaces.end(), XR_REFERENCE_SPACE_TYPE_STAGE) !=
              spaces.end()
          ? XR_REFERENCE_SPACE_TYPE_STAGE
          : XR_REFERENCE_SPACE_TYPE_LOCAL;
  if (XR_FAILED(xrCreateReferenceSpace(session, &spaceInfo, &space))) {
    why = "The OpenXR runtime has no space to place things in.";
    return false;
  }
  spaceInfo.referenceSpaceType = XR_REFERENCE_SPACE_TYPE_VIEW;
  if (XR_FAILED(xrCreateReferenceSpace(session, &spaceInfo, &viewSpace))) {
    why = "The OpenXR runtime has no view space.";
    return false;
  }
  return makeActions(why) && makeSwapchains(why);
}

void Session::suggest(
    const char *profile,
    const std::vector<std::pair<XrAction, std::string>> &bindings) {
  std::vector<XrActionSuggestedBinding> suggested;
  for (const auto &[action, path] : bindings)
    suggested.push_back({action, pathOf(instance, path)});
  XrInteractionProfileSuggestedBinding info{
      XR_TYPE_INTERACTION_PROFILE_SUGGESTED_BINDING};
  info.interactionProfile = pathOf(instance, profile);
  info.countSuggestedBindings = static_cast<uint32_t>(suggested.size());
  info.suggestedBindings = suggested.data();
  // All four are in the core specification, so one turned away is a mistake
  // here: those controllers would do nothing, and nothing else would say why.
  if (const XrResult result =
          xrSuggestInteractionProfileBindings(instance, &info);
      XR_FAILED(result)) {
    device.bindingsRefused.fetch_add(1);
    PH_LOG_WARN("OpenXR: {} not taken: {}", profile,
                xrResultName(instance, result));
  }
}

bool Session::makeActions(std::string &why) {
  XrActionSetCreateInfo setInfo{XR_TYPE_ACTION_SET_CREATE_INFO};
  std::strcpy(setInfo.actionSetName, "phantom");
  std::strcpy(setInfo.localizedActionSetName, "Phantom Studio");
  if (XR_FAILED(xrCreateActionSet(instance, &setInfo, &actions.set))) {
    why = "The OpenXR runtime takes no controller actions.";
    return false;
  }
  actions.handPath = {pathOf(instance, "/user/hand/left"),
                      pathOf(instance, "/user/hand/right")};
  const auto make = [&](const char *name, const char *label, XrActionType type,
                        XrAction &action) {
    XrActionCreateInfo info{XR_TYPE_ACTION_CREATE_INFO};
    std::strcpy(info.actionName, name);
    std::strcpy(info.localizedActionName, label);
    info.actionType = type;
    info.countSubactionPaths = kHands;
    info.subactionPaths = actions.handPath.data();
    return XR_SUCCEEDED(xrCreateAction(actions.set, &info, &action));
  };
  const bool made =
      make("grip", "Hand", XR_ACTION_TYPE_POSE_INPUT, actions.grip) &&
      make("aim", "Aim", XR_ACTION_TYPE_POSE_INPUT, actions.aim) &&
      make("trigger", "Trigger", XR_ACTION_TYPE_FLOAT_INPUT, actions.trigger) &&
      make("squeeze", "Squeeze", XR_ACTION_TYPE_FLOAT_INPUT, actions.squeeze) &&
      make("stick", "Stick", XR_ACTION_TYPE_VECTOR2F_INPUT, actions.stick) &&
      make("stick_click", "Stick Click", XR_ACTION_TYPE_BOOLEAN_INPUT,
           actions.stickClick) &&
      make("primary", "A / X", XR_ACTION_TYPE_BOOLEAN_INPUT, actions.primary) &&
      make("secondary", "B / Y", XR_ACTION_TYPE_BOOLEAN_INPUT,
           actions.secondary) &&
      make("menu", "Menu", XR_ACTION_TYPE_BOOLEAN_INPUT, actions.menu) &&
      make("rumble", "Rumble", XR_ACTION_TYPE_VIBRATION_OUTPUT, actions.haptic);
  if (!made) {
    why = "The OpenXR runtime takes no controller actions.";
    return false;
  }

  using Bindings = std::vector<std::pair<XrAction, std::string>>;
  const auto both = [](Bindings &list, XrAction action, const char *rest) {
    list.emplace_back(action, std::string("/user/hand/left/") + rest);
    list.emplace_back(action, std::string("/user/hand/right/") + rest);
  };
  const auto poses = [&](Bindings &list) {
    both(list, actions.grip, "input/grip/pose");
    both(list, actions.aim, "input/aim/pose");
    both(list, actions.haptic, "output/haptic");
  };
  {
    Bindings list;
    poses(list);
    both(list, actions.trigger, "input/select/click");
    both(list, actions.menu, "input/menu/click");
    suggest("/interaction_profiles/khr/simple_controller", list);
  }
  {
    Bindings list;
    poses(list);
    both(list, actions.trigger, "input/trigger/value");
    both(list, actions.squeeze, "input/squeeze/value");
    both(list, actions.stick, "input/thumbstick");
    both(list, actions.stickClick, "input/thumbstick/click");
    list.emplace_back(actions.primary, "/user/hand/left/input/x/click");
    list.emplace_back(actions.secondary, "/user/hand/left/input/y/click");
    list.emplace_back(actions.primary, "/user/hand/right/input/a/click");
    list.emplace_back(actions.secondary, "/user/hand/right/input/b/click");
    list.emplace_back(actions.menu, "/user/hand/left/input/menu/click");
    suggest("/interaction_profiles/oculus/touch_controller", list);
  }
  {
    Bindings list;
    poses(list);
    both(list, actions.trigger, "input/trigger/value");
    both(list, actions.squeeze, "input/squeeze/value");
    both(list, actions.stick, "input/thumbstick");
    both(list, actions.stickClick, "input/thumbstick/click");
    both(list, actions.primary, "input/a/click");
    both(list, actions.secondary, "input/b/click");
    suggest("/interaction_profiles/valve/index_controller", list);
  }
  {
    Bindings list;
    poses(list);
    both(list, actions.trigger, "input/trigger/value");
    both(list, actions.squeeze, "input/squeeze/click");
    both(list, actions.stick, "input/trackpad");
    both(list, actions.stickClick, "input/trackpad/click");
    both(list, actions.menu, "input/menu/click");
    suggest("/interaction_profiles/htc/vive_controller", list);
  }

  XrSessionActionSetsAttachInfo attach{XR_TYPE_SESSION_ACTION_SETS_ATTACH_INFO};
  attach.countActionSets = 1;
  attach.actionSets = &actions.set;
  if (XR_FAILED(xrAttachSessionActionSets(session, &attach))) {
    why = "The OpenXR runtime would not take the controller actions.";
    return false;
  }
  for (int hand = 0; hand < kHands; ++hand) {
    XrActionSpaceCreateInfo info{XR_TYPE_ACTION_SPACE_CREATE_INFO};
    info.subactionPath = actions.handPath[hand];
    info.poseInActionSpace.orientation.w = 1.0f;
    info.action = actions.grip;
    xrCreateActionSpace(session, &info, &actions.gripSpace[hand]);
    info.action = actions.aim;
    xrCreateActionSpace(session, &info, &actions.aimSpace[hand]);
  }
  return true;
}

bool Session::makeSwapchains(std::string &why) {
  // ⚠️ sRGB, and copied byte for byte: the engine's picture is display-encoded
  // already, and an sRGB image is how a runtime's compositor is told so. In a
  // linear image the same bytes come out washed out, and nothing fails.
  uint32_t count = 0;
  xrEnumerateSwapchainFormats(session, 0, &count, nullptr);
  std::vector<int64_t> formats(count);
  xrEnumerateSwapchainFormats(session, count, &count, formats.data());
  const int64_t format = graphics->swapchainFormat();
  if (std::find(formats.begin(), formats.end(), format) == formats.end()) {
    why = "The OpenXR runtime has no RGBA sRGB swapchain.";
    return false;
  }
  static std::atomic<uint64_t> nextViewport{uint64_t{1} << 62};
  for (Eye &eye : eyes) {
    XrSwapchainCreateInfo info{XR_TYPE_SWAPCHAIN_CREATE_INFO};
    info.usageFlags = XR_SWAPCHAIN_USAGE_TRANSFER_DST_BIT |
                      XR_SWAPCHAIN_USAGE_COLOR_ATTACHMENT_BIT;
    info.format = format;
    info.sampleCount = 1;
    info.width = width;
    info.height = height;
    info.faceCount = 1;
    info.arraySize = 1;
    info.mipCount = 1;
    const XrResult result = xrCreateSwapchain(session, &info, &eye.swapchain);
    if (XR_FAILED(result)) {
      why = std::format("The OpenXR runtime would not make a swapchain ({}).",
                        xrResultName(instance, result));
      return false;
    }
    eye.images = graphics->swapchainImages(eye.swapchain);
    if (eye.images.empty()) {
      why = "The OpenXR runtime made a swapchain with no images.";
      return false;
    }
    eye.shared = graphics->makeShared(width, height);
    if (!eye.shared.swapchain) {
      why = "The headset's GPU would not make images to share.";
      return false;
    }
    eye.viewportId = nextViewport.fetch_add(1);
  }
  return true;
}

void Session::takeTheView() {
  std::shared_ptr<PhSceneRuntime> wanted;
  std::string wantedNode;
  {
    std::lock_guard lock(device.mutex);
    wanted = device.viewRuntime.lock();
    wantedNode = device.viewNode;
    nearPlane = device.nearPlane;
    farPlane = device.farPlane;
  }
  if (wanted == runtime && wantedNode == anchorNode)
    return;
  forgetView();
  runtime = std::move(wanted);
  anchorNode = std::move(wantedNode);
  if (runtime)
    runtime->setStepsOnRequest(true);
}

void Session::publishPoses(XrTime time, const XrView (&views)[kEyes],
                           bool haveViews) {
  const auto publish = [&](PhPoseSensor &sensor, const XrPosef &pose) {
    PhPoseFrame frame;
    frame.stamp.sequence = sequence;
    frame.stamp.deviceTimeNs = time;
    frame.position = phXrToScene(pose.position);
    frame.rotation = phXrToScene(pose.orientation);
    sensor.publish(std::move(frame));
  };
  const auto locate = [&](XrSpace from, PhPoseSensor &sensor) {
    if (!from)
      return;
    XrSpaceLocation location{XR_TYPE_SPACE_LOCATION};
    if (XR_SUCCEEDED(xrLocateSpace(from, space, time, &location)) &&
        (location.locationFlags & XR_SPACE_LOCATION_POSITION_VALID_BIT) &&
        (location.locationFlags & XR_SPACE_LOCATION_ORIENTATION_VALID_BIT))
      publish(sensor, location.pose);
  };
  locate(viewSpace, *device.head);
  if (haveViews)
    for (int eye = 0; eye < kEyes; ++eye)
      publish(*device.eyes[eye], views[eye].pose);
  for (int hand = 0; hand < kHands; ++hand) {
    locate(actions.gripSpace[hand], *device.hands[hand]);
    locate(actions.aimSpace[hand], *device.aims[hand]);
  }
}

void Session::publishControllers(XrTime) {
  XrActiveActionSet active{actions.set, XR_NULL_PATH};
  XrActionsSyncInfo sync{XR_TYPE_ACTIONS_SYNC_INFO};
  sync.countActiveActionSets = 1;
  sync.activeActionSets = &active;
  // Unfocused, the runtime answers XR_SESSION_NOT_FOCUSED: all at rest.
  if (xrSyncActions(session, &sync) != XR_SUCCESS)
    return;

  const auto floatOf = [&](XrAction action, int hand) {
    XrActionStateGetInfo get{XR_TYPE_ACTION_STATE_GET_INFO};
    get.action = action;
    get.subactionPath = actions.handPath[hand];
    XrActionStateFloat state{XR_TYPE_ACTION_STATE_FLOAT};
    return XR_SUCCEEDED(xrGetActionStateFloat(session, &get, &state)) &&
                   state.isActive
               ? state.currentState
               : 0.0f;
  };
  const auto boolOf = [&](XrAction action, int hand) {
    XrActionStateGetInfo get{XR_TYPE_ACTION_STATE_GET_INFO};
    get.action = action;
    get.subactionPath = actions.handPath[hand];
    XrActionStateBoolean state{XR_TYPE_ACTION_STATE_BOOLEAN};
    return XR_SUCCEEDED(xrGetActionStateBoolean(session, &get, &state)) &&
           state.isActive && state.currentState;
  };
  const auto stickOf = [&](int hand) {
    XrActionStateGetInfo get{XR_TYPE_ACTION_STATE_GET_INFO};
    get.action = actions.stick;
    get.subactionPath = actions.handPath[hand];
    XrActionStateVector2f state{XR_TYPE_ACTION_STATE_VECTOR2F};
    return XR_SUCCEEDED(xrGetActionStateVector2f(session, &get, &state)) &&
                   state.isActive
               ? state.currentState
               : XrVector2f{0.0f, 0.0f};
  };

  PhGamepadFrame pad;
  pad.connected = true;
  const auto setAxis = [&](PhGamepadAxis axis, float value) {
    pad.axes[static_cast<size_t>(axis)] = value;
  };
  const auto setButton = [&](PhGamepadButton button, bool down) {
    if (down)
      pad.buttons |= phGamepadBit(button);
  };
  const XrVector2f left = stickOf(0);
  const XrVector2f right = stickOf(1);
  setAxis(PhGamepadAxis::LeftX, left.x);
  setAxis(PhGamepadAxis::LeftY, left.y);
  setAxis(PhGamepadAxis::RightX, right.x);
  setAxis(PhGamepadAxis::RightY, right.y);
  setAxis(PhGamepadAxis::LeftTrigger, floatOf(actions.trigger, 0));
  setAxis(PhGamepadAxis::RightTrigger, floatOf(actions.trigger, 1));
  setButton(PhGamepadButton::LeftShoulder, floatOf(actions.squeeze, 0) > 0.5f);
  setButton(PhGamepadButton::RightShoulder, floatOf(actions.squeeze, 1) > 0.5f);
  setButton(PhGamepadButton::LeftStick, boolOf(actions.stickClick, 0));
  setButton(PhGamepadButton::RightStick, boolOf(actions.stickClick, 1));
  setButton(PhGamepadButton::South, boolOf(actions.primary, 1));
  setButton(PhGamepadButton::East, boolOf(actions.secondary, 1));
  setButton(PhGamepadButton::West, boolOf(actions.primary, 0));
  setButton(PhGamepadButton::North, boolOf(actions.secondary, 0));
  setButton(PhGamepadButton::Start,
            boolOf(actions.menu, 0) || boolOf(actions.menu, 1));
  if (padSent && padSent->buttons == pad.buttons && padSent->axes == pad.axes)
    return;
  padSent = pad;
  device.pad->publish(std::move(pad));
}

void Session::sendRumble(int64_t nowNs) {
  for (int hand = 0; hand < kHands; ++hand) {
    const float amount =
        device.rumble[hand]->hasTarget() ? device.rumble[hand]->target() : 0.0f;
    XrHapticActionInfo info{XR_TYPE_HAPTIC_ACTION_INFO};
    info.action = actions.haptic;
    info.subactionPath = actions.handPath[hand];
    if (amount <= 0.0f) {
      if (rumbleSent[hand] > 0.0f)
        xrStopHapticFeedback(session, &info);
      rumbleSent[hand] = 0.0f;
      continue;
    }
    if (amount == rumbleSent[hand] && nowNs < rumbleUntil[hand])
      continue;
    XrHapticVibration vibration{XR_TYPE_HAPTIC_VIBRATION};
    vibration.amplitude = amount;
    vibration.duration = kRumbleNs;
    vibration.frequency = XR_FREQUENCY_UNSPECIFIED;
    xrApplyHapticFeedback(session, &info,
                          reinterpret_cast<XrHapticBaseHeader *>(&vibration));
    rumbleSent[hand] = amount;
    rumbleUntil[hand] = nowNs + kRumbleNs / 2;
  }
}

// The picture the engine last finished for this eye into the runtime's image,
// with the place it was drawn from.
bool Session::handIn(Eye &eye, XrCompositionLayerProjectionView &layerView) {
  if (eye.shownIndex < 0)
    return false;
  const auto place = std::find_if(
      eye.places.begin(), eye.places.end(),
      [&](const EyePlace &entry) { return entry.tag == eye.shownTag; });
  // Older than anything still remembered: a head moved that far is no picture
  // to show.
  if (place == eye.places.end())
    return false;

  uint32_t index = 0;
  XrSwapchainImageAcquireInfo acquire{XR_TYPE_SWAPCHAIN_IMAGE_ACQUIRE_INFO};
  if (XR_FAILED(xrAcquireSwapchainImage(eye.swapchain, &acquire, &index)))
    return false;
  XrSwapchainImageWaitInfo wait{XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO};
  wait.timeout = 100'000'000;
  if (xrWaitSwapchainImage(eye.swapchain, &wait) != XR_SUCCESS)
    return false;
  const bool copied = index < eye.images.size() &&
                      graphics->copy(eye.shared.images[eye.shownIndex],
                                     eye.images[index], width, height);
  XrSwapchainImageReleaseInfo release{XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO};
  xrReleaseSwapchainImage(eye.swapchain, &release);
  if (!copied)
    return false;

  layerView = {XR_TYPE_COMPOSITION_LAYER_PROJECTION_VIEW};
  layerView.pose = place->pose;
  layerView.fov = place->fov;
  layerView.subImage.swapchain = eye.swapchain;
  layerView.subImage.imageRect.extent = {static_cast<int32_t>(width),
                                         static_cast<int32_t>(height)};
  return true;
}

void Session::frame() {
  XrFrameWaitInfo waitInfo{XR_TYPE_FRAME_WAIT_INFO};
  XrFrameState state{XR_TYPE_FRAME_STATE};
  if (XR_FAILED(xrWaitFrame(session, &waitInfo, &state)))
    return;
  const int64_t wokeNs = PhFrameStamp::now();
  XrFrameBeginInfo beginInfo{XR_TYPE_FRAME_BEGIN_INFO};
  if (XR_FAILED(xrBeginFrame(session, &beginInfo)))
    return;
  ++sequence;

  takeTheView();

  XrView views[kEyes] = {{XR_TYPE_VIEW}, {XR_TYPE_VIEW}};
  XrViewLocateInfo locateInfo{XR_TYPE_VIEW_LOCATE_INFO};
  locateInfo.viewConfigurationType = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;
  locateInfo.displayTime = state.predictedDisplayTime;
  locateInfo.space = space;
  XrViewState viewState{XR_TYPE_VIEW_STATE};
  uint32_t viewCount = 0;
  const bool located =
      XR_SUCCEEDED(xrLocateViews(session, &locateInfo, &viewState, kEyes,
                                 &viewCount, views)) &&
      viewCount == kEyes &&
      (viewState.viewStateFlags & XR_VIEW_STATE_POSITION_VALID_BIT) &&
      (viewState.viewStateFlags & XR_VIEW_STATE_ORIENTATION_VALID_BIT);
  publishPoses(state.predictedDisplayTime, views, located);
  publishControllers(state.predictedDisplayTime);
  sendRumble(wokeNs);

  const bool draws = state.shouldRender && located && runtime;
  if (runtime) {
    for (int e = 0; e < kEyes; ++e) {
      Eye &eye = eyes[e];
      PhSceneRenderRequest request;
      request.viewportId = eye.viewportId;
      request.width = static_cast<int>(width);
      request.height = static_cast<int>(height);
      request.cameraId = anchorNode;
      request.editorView = false;
      request.sharedTargets = eye.shared.swapchain;
      request.enabled = draws;
      if (draws) {
        const uint64_t tag = nextTag;
        eye.places[eye.nextPlace] = {tag, views[e].pose, views[e].fov};
        eye.nextPlace = (eye.nextPlace + 1) % eye.places.size();
        request.eye.enabled = true;
        request.eye.anchorFromEye = phXrToScene(views[e].pose);
        request.eye.lens =
            phXrLensOf(views[e].fov, request.width, request.height);
        request.eye.nearPlane = nearPlane;
        request.eye.farPlane = farPlane;
        request.eye.tag = tag;
      }
      runtime->setRenderRequest(std::move(request));
    }
    if (draws) {
      runtime->requestStep();
      ++nextTag;
    }
  }

  std::array<XrCompositionLayerProjectionView, kEyes> layerViews{};
  bool shown = false;
  if (draws) {
    // As late as is safe, this frame's picture; else whatever came last, which
    // the runtime's compositor moves to where the head has got to.
    const uint64_t wantTag = nextTag - 1;
    const int64_t periodNs = state.predictedDisplayPeriod;
    const int64_t deadlineNs = wokeNs + periodNs * 3 / 4;
    for (;;) {
      bool all = true;
      for (Eye &eye : eyes) {
        const PhGpuSharedSwapchain::Shown picture =
            eye.shared.swapchain->acquireForRead();
        eye.shownIndex = picture.index;
        eye.shownTag = picture.frameIndex;
        all = all && picture.index >= 0 && picture.frameIndex == wantTag;
      }
      if (all || PhFrameStamp::now() >= deadlineNs)
        break;
      std::this_thread::sleep_for(std::chrono::microseconds(200));
    }
    if (eyes[0].shared.swapchain->rejected())
      device.say("The engine could not open the pictures it is to draw: is it "
                 "on the headset's GPU?");
    shown = handIn(eyes[0], layerViews[0]) && handIn(eyes[1], layerViews[1]);
  }

  XrCompositionLayerProjection layer{XR_TYPE_COMPOSITION_LAYER_PROJECTION};
  layer.space = space;
  layer.viewCount = kEyes;
  layer.views = layerViews.data();
  if (blendMode == XR_ENVIRONMENT_BLEND_MODE_ALPHA_BLEND)
    layer.layerFlags = XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT |
                       XR_COMPOSITION_LAYER_UNPREMULTIPLIED_ALPHA_BIT;
  const XrCompositionLayerBaseHeader *layers[] = {
      reinterpret_cast<const XrCompositionLayerBaseHeader *>(&layer)};
  XrFrameEndInfo endInfo{XR_TYPE_FRAME_END_INFO};
  endInfo.displayTime = state.predictedDisplayTime;
  endInfo.environmentBlendMode = blendMode;
  endInfo.layerCount = shown ? 1 : 0;
  endInfo.layers = shown ? layers : nullptr;
  const XrResult ended = xrEndFrame(session, &endInfo);
  if (XR_FAILED(ended)) {
    // Said once for each kind: a runtime turning a frame away does so every
    // time.
    if (ended != refusedWith) {
      refusedWith = ended;
      PH_LOG_ERROR("OpenXR: the runtime turned a frame away: {}",
                   xrResultName(instance, ended));
    }
    device.framesRefused.fetch_add(1);
    return;
  }
  (shown ? device.framesShown : device.framesBlank).fetch_add(1);
}

} // namespace

void PhOpenXrDeviceResource::Impl::runSession(std::stop_token stop,
                                              std::string &why) {
  Session session{*this};
  if (!session.open(why))
    return;
  say(std::format("{}: waiting for the headset.", [&] {
    std::lock_guard lock(mutex);
    return runtimeName;
  }()));

  bool sessionRunning = false;
  while (!stop.stop_requested() && !restart) {
    XrEventDataBuffer event{XR_TYPE_EVENT_DATA_BUFFER};
    while (xrPollEvent(session.instance, &event) == XR_SUCCESS) {
      if (event.type == XR_TYPE_EVENT_DATA_INSTANCE_LOSS_PENDING) {
        why = "The OpenXR runtime went away.";
        return;
      }
      if (event.type == XR_TYPE_EVENT_DATA_SESSION_STATE_CHANGED) {
        const auto &changed =
            *reinterpret_cast<XrEventDataSessionStateChanged *>(&event);
        switch (changed.state) {
        case XR_SESSION_STATE_READY: {
          XrSessionBeginInfo begin{XR_TYPE_SESSION_BEGIN_INFO};
          begin.primaryViewConfigurationType =
              XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;
          if (XR_SUCCEEDED(xrBeginSession(session.session, &begin)))
            sessionRunning = true;
          break;
        }
        case XR_SESSION_STATE_STOPPING:
          xrEndSession(session.session);
          sessionRunning = false;
          session.forgetView();
          say("The headset has stopped showing this.");
          break;
        case XR_SESSION_STATE_EXITING:
          why = "The OpenXR runtime asked this session to end.";
          return;
        case XR_SESSION_STATE_LOSS_PENDING:
          why = "The headset was lost.";
          return;
        default:
          break;
        }
      }
      event = {XR_TYPE_EVENT_DATA_BUFFER};
    }
    if (owner->isStreaming() != sessionRunning)
      owner->setStreaming(sessionRunning);
    if (!sessionRunning) {
      std::this_thread::sleep_for(std::chrono::milliseconds(20));
      continue;
    }
    session.frame();
    {
      std::lock_guard lock(mutex);
      if (status.find("engine could not") == std::string::npos)
        status = std::format("{}: {}x{} per eye.", runtimeName, session.width,
                             session.height);
    }
  }
}

PhOpenXrDeviceResource::PhOpenXrDeviceResource()
    : _impl(std::make_shared<Impl>()) {
  _impl->owner = this;
  setSensors({_impl->head, _impl->eyes[0], _impl->eyes[1], _impl->hands[0],
              _impl->hands[1], _impl->aims[0], _impl->aims[1], _impl->pad});
  setActuators({_impl->rumble[0], _impl->rumble[1]});
}

PhOpenXrDeviceResource::~PhOpenXrDeviceResource() {
  _impl->stop();
  _impl->owner = nullptr;
}

float PhOpenXrDeviceResource::getRenderScale() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->renderScale;
}

void PhOpenXrDeviceResource::setRenderScale(float scale) {
  {
    std::lock_guard lock(_impl->mutex);
    _impl->renderScale = std::clamp(scale, 0.25f, 2.0f);
  }
  _impl->restart = true;
  notifyPropertyChanged("renderScale");
}

std::string PhOpenXrDeviceResource::getStatus() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->status;
}

std::string PhOpenXrDeviceResource::getRuntimeName() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->runtimeName;
}

int PhOpenXrDeviceResource::getEyeWidth() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->eyeWidth;
}

int PhOpenXrDeviceResource::getEyeHeight() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->eyeHeight;
}

uint64_t PhOpenXrDeviceResource::getFramesShown() const {
  return _impl->framesShown.load();
}

uint64_t PhOpenXrDeviceResource::getFramesBlank() const {
  return _impl->framesBlank.load();
}

uint64_t PhOpenXrDeviceResource::getFramesRefused() const {
  return _impl->framesRefused.load();
}

uint64_t PhOpenXrDeviceResource::getBindingsRefused() const {
  return _impl->bindingsRefused.load();
}

void PhOpenXrDeviceResource::attachView(
    const std::shared_ptr<PhSceneRuntime> &runtime,
    const std::string &anchorNodeId, float nearPlane, float farPlane) {
  std::lock_guard lock(_impl->mutex);
  _impl->viewRuntime = runtime;
  _impl->viewNode = anchorNodeId;
  _impl->nearPlane = nearPlane;
  _impl->farPlane = farPlane;
}

void PhOpenXrDeviceResource::detachView(const std::string &anchorNodeId) {
  std::lock_guard lock(_impl->mutex);
  if (_impl->viewNode != anchorNodeId)
    return;
  _impl->viewRuntime.reset();
  _impl->viewNode.clear();
}

void PhOpenXrDeviceResource::stopAll() {
  std::lock_guard lock(allMutex());
  for (Impl *impl : allDevices())
    impl->stop();
}

void PhOpenXrDeviceResource::onEnable() { _impl->start(); }

void PhOpenXrDeviceResource::onDisable() { _impl->stop(); }

PH_REGISTRATION {
  PhType<PhOpenXrDeviceResource>("OpenXrDeviceResource")
      .module("OpenXR")
      .constructor<>()
      .base_class<PhDeviceResource>()
      .type_meta(PhMeta::Category, "Device")
      .type_meta(PhMeta::AssetIcon, "target")
      .type_meta("label", std::string("OpenXR Headset"))
      .property("renderScale", &PhOpenXrDeviceResource::getRenderScale,
                &PhOpenXrDeviceResource::setRenderScale)
      .meta(PhMeta::Min, 0.25)
      .meta(PhMeta::Max, 2.0)
      .meta(PhMeta::Description,
            "The size of the pictures, against what the runtime recommends for "
            "its headset.")
      .readonly_property("status", &PhOpenXrDeviceResource::getStatus)
      .meta(PhMeta::Transient, true)
      .readonly_property("runtimeName", &PhOpenXrDeviceResource::getRuntimeName)
      .meta(PhMeta::Transient, true)
      .readonly_property("eyeWidth", &PhOpenXrDeviceResource::getEyeWidth)
      .meta(PhMeta::Transient, true)
      .readonly_property("eyeHeight", &PhOpenXrDeviceResource::getEyeHeight)
      .meta(PhMeta::Transient, true);
}
