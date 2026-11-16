#include "PhFakeEdsdk.hpp"

#include <algorithm>
#include <cstring>
#include <deque>
#include <mutex>
#include <thread>

#include <EDSDK.h>

struct __EdsObject {
  enum Kind { List, Camera, Item, Stream, EvfImage } kind;
  int references = 1;
  int bodyIndex = 0;             // Camera
  std::vector<uint8_t> bytes;    // Stream
  __EdsObject *stream = nullptr; // EvfImage
  std::string fileName;          // Item
  EdsPropertyEventHandler onProperty = nullptr;
  EdsObjectEventHandler onObject = nullptr;
  EdsStateEventHandler onState = nullptr;
  void *propertyContext = nullptr;
  void *objectContext = nullptr;
  void *stateContext = nullptr;
  bool session = false;
};

namespace {

std::recursive_mutex g_mutex;
PhFakeEdsdk::State g_state;
int g_objects = 0;
bool g_started = false;
std::thread::id g_thread;
__EdsObject *g_openCamera = nullptr;

struct Pending {
  enum Kind { Property, Transfer, Shutdown, Soon, CaptureError } kind;
  uint32_t value = 0;
  std::string file;
};
std::deque<Pending> g_pending;

__EdsObject *make(__EdsObject::Kind kind) {
  auto *object = new __EdsObject();
  object->kind = kind;
  ++g_objects;
  return object;
}

// Every entry point. The SDK delivers to and expects calls from one thread.
void entered() {
  if (g_started && std::this_thread::get_id() != g_thread)
    ++g_state.wrongThreadCalls;
}

bool takeBusy() {
  if (g_state.busyAnswers <= 0)
    return false;
  --g_state.busyAnswers;
  return true;
}

} // namespace

namespace PhFakeEdsdk {

void reset() {
  std::lock_guard<std::recursive_mutex> lock(g_mutex);
  g_state = State{};
  g_pending.clear();
  g_objects = 0;
  g_openCamera = nullptr;
  auto &p = g_state.properties;
  p[kEdsPropID_ISOSpeed] = 0x48;
  p[kEdsPropID_Av] = 0x30;
  p[kEdsPropID_Tv] = 0x70;
  p[kEdsPropID_ExposureCompensation] = 0x00;
  p[kEdsPropID_WhiteBalance] = 0;
  p[kEdsPropID_AEMode] = 3;
  p[kEdsPropID_DriveMode] = 0;
  p[kEdsPropID_BatteryLevel] = 75;
  p[kEdsPropID_AvailableShots] = 500;
  p[kEdsPropID_SaveTo] = kEdsSaveTo_Camera;
  p[kEdsPropID_ImageQuality] = 0x0013ff0f; // L JPEG Fine
  p[kEdsPropID_Evf_Mode] = 0;
  p[kEdsPropID_Evf_OutputDevice] = kEdsEvfOutputDevice_TFT;
  auto &o = g_state.offered;
  o[kEdsPropID_ISOSpeed] = {0x00, 0x48, 0x50, 0x58};
  o[kEdsPropID_Av] = {0x28, 0x30, 0x38};
  o[kEdsPropID_Tv] = {0x60, 0x70, 0x38};
  o[kEdsPropID_ExposureCompensation] = {0xfb, 0x00, 0x03};
  o[kEdsPropID_WhiteBalance] = {0, 1, 8};
  o[kEdsPropID_ImageQuality] = {0x0013ff0f, 0x0064ff0f, 0x00640013};
  o[kEdsPropID_DriveMode] = {0x00, 0x11};
}

void with(const std::function<void(State &)> &fn) {
  std::lock_guard<std::recursive_mutex> lock(g_mutex);
  fn(g_state);
}

int liveObjects() {
  std::lock_guard<std::recursive_mutex> lock(g_mutex);
  return g_objects;
}

void pushPropertyChanged(uint32_t property) {
  std::lock_guard<std::recursive_mutex> lock(g_mutex);
  g_pending.push_back({Pending::Property, property, {}});
}

void pushShutdown() {
  std::lock_guard<std::recursive_mutex> lock(g_mutex);
  g_pending.push_back({Pending::Shutdown, 0, {}});
}

void pushWillSoonShutDown() {
  std::lock_guard<std::recursive_mutex> lock(g_mutex);
  g_pending.push_back({Pending::Soon, 0, {}});
}

} // namespace PhFakeEdsdk

EdsError EDSAPI EdsInitializeSDK() {
  std::lock_guard<std::recursive_mutex> lock(g_mutex);
  ++g_state.sdkStarts;
  if (g_state.startRefused)
    return EDS_ERR_INTERNAL_ERROR;
  g_started = true;
  g_thread = std::this_thread::get_id();
  return EDS_ERR_OK;
}

EdsError EDSAPI EdsTerminateSDK() {
  std::lock_guard<std::recursive_mutex> lock(g_mutex);
  entered();
  ++g_state.sdkTerminates;
  g_started = false;
  return EDS_ERR_OK;
}

EdsUInt32 EDSAPI EdsRetain(EdsBaseRef ref) {
  std::lock_guard<std::recursive_mutex> lock(g_mutex);
  entered();
  return static_cast<EdsUInt32>(++ref->references);
}

EdsUInt32 EDSAPI EdsRelease(EdsBaseRef ref) {
  std::lock_guard<std::recursive_mutex> lock(g_mutex);
  entered();
  const int left = --ref->references;
  if (left == 0) {
    delete ref;
    --g_objects;
  }
  return static_cast<EdsUInt32>(left);
}

EdsError EDSAPI EdsGetCameraList(EdsCameraListRef *list) {
  std::lock_guard<std::recursive_mutex> lock(g_mutex);
  entered();
  if (!g_started)
    return EDS_ERR_INTERNAL_ERROR;
  *list = make(__EdsObject::List);
  return EDS_ERR_OK;
}

EdsError EDSAPI EdsGetChildCount(EdsBaseRef, EdsUInt32 *count) {
  std::lock_guard<std::recursive_mutex> lock(g_mutex);
  entered();
  *count = static_cast<EdsUInt32>(g_state.bodies.size());
  return EDS_ERR_OK;
}

EdsError EDSAPI EdsGetChildAtIndex(EdsBaseRef, EdsInt32 index,
                                   EdsBaseRef *out) {
  std::lock_guard<std::recursive_mutex> lock(g_mutex);
  entered();
  // One object per body while it is open, as a session lives on the ref.
  if (g_openCamera && g_openCamera->bodyIndex == index) {
    ++g_openCamera->references;
    *out = g_openCamera;
    return EDS_ERR_OK;
  }
  *out = make(__EdsObject::Camera);
  (*out)->bodyIndex = index;
  return EDS_ERR_OK;
}

EdsError EDSAPI EdsGetDeviceInfo(EdsCameraRef camera, EdsDeviceInfo *info) {
  std::lock_guard<std::recursive_mutex> lock(g_mutex);
  entered();
  if (camera->bodyIndex >= static_cast<int>(g_state.bodies.size()))
    return EDS_ERR_DEVICE_NOT_FOUND;
  const auto &body = g_state.bodies[camera->bodyIndex];
  std::memset(info, 0, sizeof *info);
  std::strncpy(info->szPortName, body.port.c_str(), EDS_MAX_NAME - 1);
  std::strncpy(info->szDeviceDescription, body.description.c_str(),
               EDS_MAX_NAME - 1);
  return EDS_ERR_OK;
}

EdsError EDSAPI EdsOpenSession(EdsCameraRef camera) {
  std::lock_guard<std::recursive_mutex> lock(g_mutex);
  entered();
  camera->session = true;
  g_openCamera = camera;
  ++g_state.sessionsOpened;
  return EDS_ERR_OK;
}

EdsError EDSAPI EdsCloseSession(EdsCameraRef camera) {
  std::lock_guard<std::recursive_mutex> lock(g_mutex);
  entered();
  camera->session = false;
  g_openCamera = nullptr;
  ++g_state.sessionsClosed;
  g_state.handlersCleared =
      !camera->onObject && !camera->onProperty && !camera->onState;
  return EDS_ERR_OK;
}

EdsError EDSAPI EdsGetPropertyData(EdsBaseRef, EdsPropertyID id, EdsInt32,
                                   EdsUInt32 size, EdsVoid *out) {
  std::lock_guard<std::recursive_mutex> lock(g_mutex);
  entered();
  const std::string *text = id == kEdsPropID_ProductName ? &g_state.productName
                            : id == kEdsPropID_LensName  ? &g_state.lensName
                                                         : nullptr;
  if (text) {
    std::strncpy(static_cast<char *>(out), text->c_str(), size - 1);
    return EDS_ERR_OK;
  }
  auto it = g_state.properties.find(id);
  if (it == g_state.properties.end())
    return EDS_ERR_PROPERTIES_UNAVAILABLE;
  if (size != sizeof(EdsUInt32))
    return EDS_ERR_INVALID_PARAMETER;
  std::memcpy(out, &it->second, sizeof(EdsUInt32));
  return EDS_ERR_OK;
}

EdsError EDSAPI EdsSetPropertyData(EdsBaseRef, EdsPropertyID id, EdsInt32,
                                   EdsUInt32 size, const EdsVoid *in) {
  std::lock_guard<std::recursive_mutex> lock(g_mutex);
  entered();
  if (takeBusy())
    return EDS_ERR_DEVICE_BUSY;
  if (size != sizeof(EdsUInt32))
    return EDS_ERR_INVALID_PARAMETER;
  EdsUInt32 value = 0;
  std::memcpy(&value, in, sizeof value);
  g_state.properties[id] = value;
  g_pending.push_back({Pending::Property, id, {}});
  return EDS_ERR_OK;
}

EdsError EDSAPI EdsGetPropertyDesc(EdsBaseRef, EdsPropertyID id,
                                   EdsPropertyDesc *desc) {
  std::lock_guard<std::recursive_mutex> lock(g_mutex);
  entered();
  auto it = g_state.offered.find(id);
  if (it == g_state.offered.end())
    return EDS_ERR_PROPERTIES_UNAVAILABLE;
  desc->numElements = static_cast<EdsInt32>(it->second.size());
  std::copy(it->second.begin(), it->second.end(), desc->propDesc);
  return EDS_ERR_OK;
}

EdsError EDSAPI EdsSetCapacity(EdsCameraRef, EdsCapacity capacity) {
  std::lock_guard<std::recursive_mutex> lock(g_mutex);
  entered();
  g_state.capacitySet = capacity.numberOfFreeClusters > 0;
  return EDS_ERR_OK;
}

EdsError EDSAPI EdsSendStatusCommand(EdsCameraRef, EdsCameraStatusCommand,
                                     EdsInt32) {
  std::lock_guard<std::recursive_mutex> lock(g_mutex);
  entered();
  return EDS_ERR_OK;
}

EdsError EDSAPI EdsSendCommand(EdsCameraRef camera, EdsCameraCommand command,
                               EdsInt32 param) {
  std::lock_guard<std::recursive_mutex> lock(g_mutex);
  entered();
  if (!camera->session)
    return EDS_ERR_SESSION_NOT_OPEN;
  if (command == kEdsCameraCommand_ExtendShutDownTimer) {
    ++g_state.extended;
    return EDS_ERR_OK;
  }
  if (command == kEdsCameraCommand_DoEvfAf) {
    if (param == kEdsCameraCommand_EvfAf_ON)
      ++g_state.focusStarts;
    else
      ++g_state.focusStops;
    return EDS_ERR_OK;
  }
  if (command != kEdsCameraCommand_PressShutterButton)
    return EDS_ERR_NOT_SUPPORTED;
  if (param == kEdsCameraCommand_ShutterButton_OFF) {
    if (g_state.shutterHeld)
      ++g_state.shutterReleases;
    g_state.shutterHeld = false;
    return EDS_ERR_OK;
  }
  if (takeBusy())
    return EDS_ERR_DEVICE_BUSY;
  g_state.shutterHeld = true;
  if (param == kEdsCameraCommand_ShutterButton_Halfway) {
    ++g_state.focusStarts;
    return EDS_ERR_OK;
  }
  ++g_state.shutterPresses;
  if (g_state.shutterError)
    return g_state.shutterError;

  if (g_state.captureErrorEvent) {
    g_pending.push_back({Pending::CaptureError, g_state.captureErrorEvent, {}});
    return EDS_ERR_OK;
  }
  if (g_state.silentShot)
    return EDS_ERR_OK;
  // A body told to send to a host checks that the host said it has room.
  const uint32_t saveTo = g_state.properties[kEdsPropID_SaveTo];
  if (saveTo & kEdsSaveTo_Host) {
    if (!g_state.capacitySet) {
      g_pending.push_back(
          {Pending::CaptureError, EDS_ERR_TAKE_PICTURE_CARD_NG, {}});
      return EDS_ERR_OK;
    }
    const uint32_t quality = g_state.properties[kEdsPropID_ImageQuality];
    const bool raw = ((quality >> 20) & 0xf) != 1;
    const bool two = ((quality >> 8) & 0xff) != 0xff;
    g_pending.push_back(
        {Pending::Transfer, 0, raw ? "IMG_0001.CR2" : "IMG_0001.JPG"});
    if (two)
      g_pending.push_back({Pending::Transfer, 0, "IMG_0001.JPG"});
  }
  return EDS_ERR_OK;
}

EdsError EDSAPI EdsGetDirectoryItemInfo(EdsDirectoryItemRef item,
                                        EdsDirectoryItemInfo *info) {
  std::lock_guard<std::recursive_mutex> lock(g_mutex);
  entered();
  std::memset(info, 0, sizeof *info);
  info->size = g_state.file.size();
  std::strncpy(info->szFileName, item->fileName.c_str(), EDS_MAX_NAME - 1);
  return EDS_ERR_OK;
}

EdsError EDSAPI EdsDownload(EdsDirectoryItemRef, EdsUInt64 size,
                            EdsStreamRef stream) {
  std::lock_guard<std::recursive_mutex> lock(g_mutex);
  entered();
  if (size != g_state.file.size())
    return EDS_ERR_INVALID_LENGTH;
  stream->bytes = g_state.file;
  return EDS_ERR_OK;
}

EdsError EDSAPI EdsDownloadCancel(EdsDirectoryItemRef) {
  std::lock_guard<std::recursive_mutex> lock(g_mutex);
  entered();
  return EDS_ERR_OK;
}

EdsError EDSAPI EdsDownloadComplete(EdsDirectoryItemRef) {
  std::lock_guard<std::recursive_mutex> lock(g_mutex);
  entered();
  ++g_state.downloadsCompleted;
  return EDS_ERR_OK;
}

EdsError EDSAPI EdsCreateMemoryStream(EdsUInt64, EdsStreamRef *stream) {
  std::lock_guard<std::recursive_mutex> lock(g_mutex);
  entered();
  *stream = make(__EdsObject::Stream);
  return EDS_ERR_OK;
}

EdsError EDSAPI EdsGetPointer(EdsStreamRef stream, EdsVoid **pointer) {
  std::lock_guard<std::recursive_mutex> lock(g_mutex);
  entered();
  *pointer = stream->bytes.data();
  return EDS_ERR_OK;
}

EdsError EDSAPI EdsGetLength(EdsStreamRef stream, EdsUInt64 *length) {
  std::lock_guard<std::recursive_mutex> lock(g_mutex);
  entered();
  *length = stream->bytes.size();
  return EDS_ERR_OK;
}

EdsError EDSAPI EdsCreateEvfImageRef(EdsStreamRef stream,
                                     EdsEvfImageRef *image) {
  std::lock_guard<std::recursive_mutex> lock(g_mutex);
  entered();
  *image = make(__EdsObject::EvfImage);
  (*image)->stream = stream;
  return EDS_ERR_OK;
}

EdsError EDSAPI EdsDownloadEvfImage(EdsCameraRef camera, EdsEvfImageRef image) {
  std::lock_guard<std::recursive_mutex> lock(g_mutex);
  entered();
  if (!camera->session)
    return EDS_ERR_SESSION_NOT_OPEN;
  // Not until both are set, and then not at once.
  if (g_state.properties[kEdsPropID_Evf_Mode] == 0 ||
      !(g_state.properties[kEdsPropID_Evf_OutputDevice] &
        kEdsEvfOutputDevice_PC))
    return EDS_ERR_OBJECT_NOTREADY;
  if (g_state.notReadyFrames > 0) {
    --g_state.notReadyFrames;
    return EDS_ERR_OBJECT_NOTREADY;
  }
  image->stream->bytes = g_state.liveFrame;
  return EDS_ERR_OK;
}

EdsError EDSAPI EdsSetPropertyEventHandler(EdsCameraRef camera,
                                           EdsPropertyEvent,
                                           EdsPropertyEventHandler handler,
                                           EdsVoid *context) {
  std::lock_guard<std::recursive_mutex> lock(g_mutex);
  entered();
  camera->onProperty = handler;
  camera->propertyContext = context;
  return EDS_ERR_OK;
}

EdsError EDSAPI EdsSetObjectEventHandler(EdsCameraRef camera, EdsObjectEvent,
                                         EdsObjectEventHandler handler,
                                         EdsVoid *context) {
  std::lock_guard<std::recursive_mutex> lock(g_mutex);
  entered();
  camera->onObject = handler;
  camera->objectContext = context;
  return EDS_ERR_OK;
}

EdsError EDSAPI EdsSetCameraStateEventHandler(EdsCameraRef camera,
                                              EdsStateEvent,
                                              EdsStateEventHandler handler,
                                              EdsVoid *context) {
  std::lock_guard<std::recursive_mutex> lock(g_mutex);
  entered();
  camera->onState = handler;
  camera->stateContext = context;
  return EDS_ERR_OK;
}

EdsError EDSAPI EdsGetEvent() {
  std::lock_guard<std::recursive_mutex> lock(g_mutex);
  entered();
  std::deque<Pending> pending;
  pending.swap(g_pending);
  for (const Pending &event : pending) {
    __EdsObject *camera = g_openCamera;
    if (!camera)
      continue;
    switch (event.kind) {
    case Pending::Property:
      if (camera->onProperty)
        camera->onProperty(kEdsPropertyEvent_PropertyChanged, event.value, 0,
                           camera->propertyContext);
      break;
    case Pending::Transfer: {
      auto *item = make(__EdsObject::Item);
      item->fileName = event.file;
      if (camera->onObject)
        camera->onObject(kEdsObjectEvent_DirItemRequestTransfer, item,
                         camera->objectContext);
      else
        EdsRelease(item);
      break;
    }
    case Pending::Shutdown:
      if (camera->onState)
        camera->onState(kEdsStateEvent_Shutdown, 0, camera->stateContext);
      break;
    case Pending::Soon:
      if (camera->onState)
        camera->onState(kEdsStateEvent_WillSoonShutDown, 30,
                        camera->stateContext);
      break;
    case Pending::CaptureError:
      if (camera->onState)
        camera->onState(kEdsStateEvent_CaptureError, event.value,
                        camera->stateContext);
      break;
    }
  }
  return EDS_ERR_OK;
}
