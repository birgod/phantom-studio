#include "PhEdsdkCamera.hpp"

#include <core/PhLog.hpp>
#include "PhEdsdkHost.hpp"
#include "PhEdsdkValues.hpp"

#include <algorithm>
#include <chrono>
#include <cstring>
#include <format>
#include <functional>
#include <thread>

#include <EDSDK.h>

namespace {

// A shot can be a long exposure, then a long download. Past this it is not
// coming.
constexpr auto kShotTimeout = std::chrono::seconds(120);
// The half-pressed button: the SDK does not say when focus has locked here.
constexpr auto kFocusTime = std::chrono::milliseconds(800);
constexpr int kBusyRetries = 10;
constexpr auto kBusyWait = std::chrono::milliseconds(20);

struct Setting {
  const char *name;
  const char *label;
  EdsPropertyID id;
  PhEdsdkValueKind kind;
  bool choices; // the body lists what it can be set to
};

const Setting kSettings[] = {
    {PhStillControl::kIso, "ISO Speed", kEdsPropID_ISOSpeed,
     PhEdsdkValueKind::Iso, true},
    {PhStillControl::kAperture, "Aperture", kEdsPropID_Av,
     PhEdsdkValueKind::Aperture, true},
    {PhStillControl::kShutterSpeed, "Shutter Speed", kEdsPropID_Tv,
     PhEdsdkValueKind::ShutterSpeed, true},
    {PhStillControl::kExposureCompensation, "Exposure Compensation",
     kEdsPropID_ExposureCompensation, PhEdsdkValueKind::ExposureCompensation,
     true},
    {PhStillControl::kWhiteBalance, "White Balance", kEdsPropID_WhiteBalance,
     PhEdsdkValueKind::WhiteBalance, true},
    {"imageQuality", "Image Quality", kEdsPropID_ImageQuality,
     PhEdsdkValueKind::ImageQuality, true},
    {"driveMode", "Drive Mode", kEdsPropID_DriveMode,
     PhEdsdkValueKind::DriveMode, true},
    {"aeMode", "Mode", kEdsPropID_AEMode, PhEdsdkValueKind::AeMode, false},
    {"batteryLevel", "Battery Level", kEdsPropID_BatteryLevel,
     PhEdsdkValueKind::Number, false},
    {"availableShots", "Available Shots", kEdsPropID_AvailableShots,
     PhEdsdkValueKind::Number, false},
};

bool isSetting(EdsPropertyID id) {
  return std::ranges::any_of(kSettings,
                             [&](const Setting &s) { return s.id == id; });
}

// The body says busy for a moment around most things it is asked.
EdsError whenNotBusy(const std::function<EdsError()> &call) {
  EdsError error = call();
  for (int i = 0; i < kBusyRetries && error == EDS_ERR_DEVICE_BUSY; ++i) {
    std::this_thread::sleep_for(kBusyWait);
    error = call();
  }
  return error;
}

std::string makeId(const EdsDeviceInfo &info) {
  return std::format("{}@{}", info.szDeviceDescription, info.szPortName);
}

// Walk the connected cameras. `visit` returns true to stop.
void forEachCamera(
    const std::function<bool(EdsCameraRef, const EdsDeviceInfo &)> &visit) {
  EdsCameraListRef list = nullptr;
  if (EdsGetCameraList(&list) != EDS_ERR_OK)
    return;
  EdsUInt32 count = 0;
  EdsGetChildCount(list, &count);
  for (EdsUInt32 i = 0; i < count; ++i) {
    EdsCameraRef camera = nullptr;
    if (EdsGetChildAtIndex(list, static_cast<EdsInt32>(i), &camera) !=
        EDS_ERR_OK)
      continue;
    EdsDeviceInfo info;
    const bool known = EdsGetDeviceInfo(camera, &info) == EDS_ERR_OK;
    const bool stop = known && visit(camera, info);
    EdsRelease(camera);
    if (stop)
      break;
  }
  EdsRelease(list);
}

} // namespace

struct PhEdsdkCamera::Events {
  static EdsError EDSCALLBACK object(EdsObjectEvent event, EdsBaseRef item,
                                     EdsVoid *context) {
    auto *self = static_cast<PhEdsdkCamera *>(context);
    if (event == kEdsObjectEvent_DirItemRequestTransfer)
      self->download(item);
    if (item)
      EdsRelease(item);
    return EDS_ERR_OK;
  }

  static EdsError EDSCALLBACK property(EdsPropertyEvent event, EdsPropertyID id,
                                       EdsUInt32 param, EdsVoid *context) {
    (void)event;
    (void)param;
    // Not the live view's own, which change with every frame.
    if (isSetting(id))
      static_cast<PhEdsdkCamera *>(context)->_controlsChanged = true;
    return EDS_ERR_OK;
  }

  static EdsError EDSCALLBACK state(EdsStateEvent event, EdsUInt32 param,
                                    EdsVoid *context) {
    auto *self = static_cast<PhEdsdkCamera *>(context);
    switch (event) {
    case kEdsStateEvent_Shutdown:
      self->noteGone(EDS_ERR_COMM_DISCONNECTED);
      break;
    case kEdsStateEvent_WillSoonShutDown:
      // The body counts to its auto power off with the mirror up and all.
      EdsSendCommand(self->_camera, kEdsCameraCommand_ExtendShutDownTimer, 0);
      break;
    case kEdsStateEvent_CaptureError: {
      std::lock_guard<std::mutex> lock(self->_shotMutex);
      self->_shotError = phEdsdkErrorText(param);
      self->_shotDone.notify_all();
      break;
    }
    default:
      break;
    }
    return EDS_ERR_OK;
  }
};

bool PhEdsdkCamera::noteGone(uint32_t error) {
  switch (error) {
  case EDS_ERR_COMM_DISCONNECTED:
  case EDS_ERR_DEVICE_NOT_FOUND:
  case EDS_ERR_SESSION_NOT_OPEN: {
    std::lock_guard<std::mutex> lock(_shotMutex);
    _lostReason = phEdsdkErrorText(error);
    _lost = true;
    _shotDone.notify_all();
    return true;
  }
  default:
    return false;
  }
}

void PhEdsdkCamera::download(__EdsObject *item) {
  EdsDirectoryItemInfo info;
  EdsStreamRef stream = nullptr;
  EdsError error = EdsGetDirectoryItemInfo(item, &info);
  if (error == EDS_ERR_OK)
    error = EdsCreateMemoryStream(0, &stream);
  if (error == EDS_ERR_OK)
    error = EdsDownload(item, info.size, stream);
  PhStillPhoto photo;
  if (error == EDS_ERR_OK) {
    photo.fileName = info.szFileName;
    EdsVoid *data = nullptr;
    EdsUInt64 length = 0;
    EdsGetPointer(stream, &data);
    EdsGetLength(stream, &length);
    const auto *bytes = static_cast<const uint8_t *>(data);
    photo.data.assign(bytes, bytes + length);
    // Without this the body waits for us and takes no further pictures.
    error = EdsDownloadComplete(item);
  } else {
    EdsDownloadCancel(item);
  }
  if (stream)
    EdsRelease(stream);

  std::lock_guard<std::mutex> lock(_shotMutex);
  if (error == EDS_ERR_OK)
    _shotPhotos.push_back(std::move(photo));
  else
    _shotError = phEdsdkErrorText(error);
  _shotDone.notify_all();
}

std::vector<PhStillCameraInfo> PhEdsdkCamera::list() {
  std::vector<PhStillCameraInfo> cameras;
  PhEdsdkHost::instance().run([&] {
    forEachCamera([&](EdsCameraRef, const EdsDeviceInfo &info) {
      cameras.push_back({makeId(info), info.szDeviceDescription});
      return false;
    });
  });
  return cameras;
}

std::unique_ptr<PhEdsdkCamera> PhEdsdkCamera::open(const std::string &id,
                                                   std::string &error) {
  auto self = std::unique_ptr<PhEdsdkCamera>(new PhEdsdkCamera());
  auto &host = PhEdsdkHost::instance();
  bool opened = false;
  if (!host.run([&] {
        forEachCamera([&](EdsCameraRef camera, const EdsDeviceInfo &info) {
          if (makeId(info) != id)
            return false;
          EdsRetain(camera);
          self->_camera = camera;
          return true;
        });
        if (!self->_camera) {
          error = "The camera is not connected";
          return;
        }
        auto *context = static_cast<EdsVoid *>(self.get());
        EdsSetObjectEventHandler(self->_camera, kEdsObjectEvent_All,
                                 Events::object, context);
        EdsSetPropertyEventHandler(self->_camera, kEdsPropertyEvent_All,
                                   Events::property, context);
        EdsSetCameraStateEventHandler(self->_camera, kEdsStateEvent_All,
                                      Events::state, context);
        const EdsError r = EdsOpenSession(self->_camera);
        if (r != EDS_ERR_OK)
          error = phEdsdkErrorText(r);
        else
          opened = true;
      })) {
    error = host.startError();
    return nullptr;
  }
  return opened ? std::move(self) : nullptr;
}

PhEdsdkCamera::~PhEdsdkCamera() {
  if (!_camera)
    return;
  PhEdsdkHost::instance().run([&] {
    // No callback may reach this object after it is gone.
    EdsSetObjectEventHandler(_camera, kEdsObjectEvent_All, nullptr, nullptr);
    EdsSetPropertyEventHandler(_camera, kEdsPropertyEvent_All, nullptr,
                               nullptr);
    EdsSetCameraStateEventHandler(_camera, kEdsStateEvent_All, nullptr,
                                  nullptr);
    EdsCloseSession(_camera);
    EdsRelease(_camera);
  });
}

bool PhEdsdkCamera::poll(bool &controlsChanged, std::string &error) {
  if (_lost) {
    std::lock_guard<std::mutex> lock(_shotMutex);
    error = _lostReason;
    return false;
  }
  controlsChanged = _controlsChanged.exchange(false);
  return true;
}

bool PhEdsdkCamera::setLiveView(bool on, std::string &error) {
  EdsError r = EDS_ERR_OK;
  PhEdsdkHost::instance().run([&] {
    if (on) {
      // Some bodies have it off in their menu, and say nothing but busy.
      EdsUInt32 mode = 0;
      EdsGetPropertyData(_camera, kEdsPropID_Evf_Mode, 0, sizeof mode, &mode);
      if (mode == 0) {
        mode = 1;
        r = whenNotBusy([&] {
          return EdsSetPropertyData(_camera, kEdsPropID_Evf_Mode, 0,
                                    sizeof mode, &mode);
        });
      }
    }
    EdsUInt32 device = 0;
    if (r == EDS_ERR_OK)
      r = whenNotBusy([&] {
        return EdsGetPropertyData(_camera, kEdsPropID_Evf_OutputDevice, 0,
                                  sizeof device, &device);
      });
    if (r != EDS_ERR_OK)
      return;
    device = on ? (device | kEdsEvfOutputDevice_PC)
                : (device & ~static_cast<EdsUInt32>(kEdsEvfOutputDevice_PC));
    r = whenNotBusy([&] {
      return EdsSetPropertyData(_camera, kEdsPropID_Evf_OutputDevice, 0,
                                sizeof device, &device);
    });
  });
  if (r != EDS_ERR_OK) {
    noteGone(r);
    error = phEdsdkErrorText(r);
    return false;
  }
  _liveView = on;
  return true;
}

PhStillGrab PhEdsdkCamera::grabLiveView(std::vector<uint8_t> &jpeg,
                                        std::string &error) {
  EdsError r = EDS_ERR_OK;
  PhEdsdkHost::instance().run([&] {
    EdsStreamRef stream = nullptr;
    EdsEvfImageRef image = nullptr;
    r = EdsCreateMemoryStream(0, &stream);
    if (r == EDS_ERR_OK)
      r = EdsCreateEvfImageRef(stream, &image);
    if (r == EDS_ERR_OK)
      r = EdsDownloadEvfImage(_camera, image);
    if (r == EDS_ERR_OK) {
      EdsVoid *data = nullptr;
      EdsUInt64 length = 0;
      EdsGetPointer(stream, &data);
      EdsGetLength(stream, &length);
      const auto *bytes = static_cast<const uint8_t *>(data);
      jpeg.assign(bytes, bytes + length);
    }
    if (image)
      EdsRelease(image);
    if (stream)
      EdsRelease(stream);
  });
  if (r == EDS_ERR_OK)
    return PhStillGrab::Frame;
  if (r == EDS_ERR_OBJECT_NOTREADY || r == EDS_ERR_DEVICE_BUSY)
    return PhStillGrab::NotReady;
  noteGone(r);
  error = phEdsdkErrorText(r);
  return PhStillGrab::Failed;
}

bool PhEdsdkCamera::capture(bool keepOnCamera,
                            std::vector<PhStillPhoto> &photos,
                            std::string &error) {
  EdsError r = EDS_ERR_OK;
  int expected = 1;
  {
    std::lock_guard<std::mutex> lock(_shotMutex);
    _shotPhotos.clear();
    _shotError.clear();
  }
  auto &host = PhEdsdkHost::instance();
  host.run([&] {
    EdsUInt32 quality = 0;
    if (EdsGetPropertyData(_camera, kEdsPropID_ImageQuality, 0, sizeof quality,
                           &quality) == EDS_ERR_OK)
      expected = phEdsdkFilesPerShot(quality);

    EdsUInt32 saveTo = keepOnCamera ? kEdsSaveTo_Both : kEdsSaveTo_Host;
    r = whenNotBusy([&] {
      return EdsSetPropertyData(_camera, kEdsPropID_SaveTo, 0, sizeof saveTo,
                                &saveTo);
    });
    if (r != EDS_ERR_OK)
      return;
    // The body refuses to shoot to a host with no room on it. It has no way to
    // tell; this says there is plenty.
    EdsCapacity capacity = {0x7FFFFFFF, 0x1000, 1};
    EdsSendStatusCommand(_camera, kEdsCameraStatusCommand_UILock, 0);
    r = EdsSetCapacity(_camera, capacity);
    EdsSendStatusCommand(_camera, kEdsCameraStatusCommand_UIUnLock, 0);
    if (r != EDS_ERR_OK)
      return;
    r = whenNotBusy([&] {
      return EdsSendCommand(_camera, kEdsCameraCommand_PressShutterButton,
                            kEdsCameraCommand_ShutterButton_Completely);
    });
    // Let go of the button whatever happened: a press left on holds the body.
    EdsSendCommand(_camera, kEdsCameraCommand_PressShutterButton,
                   kEdsCameraCommand_ShutterButton_OFF);
  });

  bool waited = false;
  if (r == EDS_ERR_OK) {
    std::unique_lock<std::mutex> lock(_shotMutex);
    waited = _shotDone.wait_for(lock, kShotTimeout, [&] {
      return _lost || !_shotError.empty() ||
             static_cast<int>(_shotPhotos.size()) >= expected;
    });
    photos = std::move(_shotPhotos);
    _shotPhotos.clear();
    if (!_shotError.empty())
      error = _shotError;
    else if (_lost)
      error = _lostReason;
    else if (!waited)
      error = "The picture did not arrive";
  } else {
    noteGone(r);
    error = phEdsdkErrorText(r);
  }

  // Pictures taken on the body itself go to its card, not to a host nobody is
  // waiting at.
  host.run([&] {
    EdsUInt32 saveTo = kEdsSaveTo_Camera;
    whenNotBusy([&] {
      return EdsSetPropertyData(_camera, kEdsPropID_SaveTo, 0, sizeof saveTo,
                                &saveTo);
    });
  });
  return error.empty();
}

bool PhEdsdkCamera::autofocus(std::string &error) {
  EdsError r = EDS_ERR_OK;
  auto &host = PhEdsdkHost::instance();
  const bool liveView = _liveView;
  host.run([&] {
    r = whenNotBusy([&] {
      return liveView
                 ? EdsSendCommand(_camera, kEdsCameraCommand_DoEvfAf,
                                  kEdsCameraCommand_EvfAf_ON)
                 : EdsSendCommand(_camera, kEdsCameraCommand_PressShutterButton,
                                  kEdsCameraCommand_ShutterButton_Halfway);
    });
  });
  if (r == EDS_ERR_OK)
    std::this_thread::sleep_for(kFocusTime);
  host.run([&] {
    if (liveView)
      EdsSendCommand(_camera, kEdsCameraCommand_DoEvfAf,
                     kEdsCameraCommand_EvfAf_OFF);
    else
      EdsSendCommand(_camera, kEdsCameraCommand_PressShutterButton,
                     kEdsCameraCommand_ShutterButton_OFF);
  });
  if (r != EDS_ERR_OK) {
    noteGone(r);
    error = phEdsdkErrorText(r);
    return false;
  }
  return true;
}

std::vector<PhStillCameraControl> PhEdsdkCamera::controls() {
  std::vector<PhStillCameraControl> list;
  PhEdsdkHost::instance().run([&] {
    _codes.clear();
    for (const Setting &setting : kSettings) {
      EdsUInt32 code = 0;
      if (EdsGetPropertyData(_camera, setting.id, 0, sizeof code, &code) !=
          EDS_ERR_OK)
        continue;
      PhStillCameraControl control;
      control.name = setting.name;
      control.label = setting.label;
      control.value = phEdsdkValueText(setting.kind, code);
      control.readOnly = !setting.choices;
      auto &codes = _codes[setting.name];
      codes[control.value] = code;
      if (setting.choices) {
        EdsPropertyDesc desc;
        std::memset(&desc, 0, sizeof desc);
        if (EdsGetPropertyDesc(_camera, setting.id, &desc) == EDS_ERR_OK) {
          for (EdsInt32 i = 0; i < desc.numElements; ++i) {
            const auto choice = static_cast<uint32_t>(desc.propDesc[i]);
            std::string text = phEdsdkValueText(setting.kind, choice);
            codes[text] = choice;
            if (std::ranges::find(control.choices, text) ==
                control.choices.end())
              control.choices.push_back(std::move(text));
          }
        }
      }
      list.push_back(std::move(control));
    }
    // Names, not codes.
    auto text = [&](EdsPropertyID id, const char *name, const char *label) {
      EdsChar buffer[EDS_MAX_NAME] = {};
      if (EdsGetPropertyData(_camera, id, 0, sizeof buffer, buffer) !=
          EDS_ERR_OK)
        return;
      PhStillCameraControl control;
      control.name = name;
      control.label = label;
      control.value = buffer;
      control.readOnly = true;
      list.push_back(std::move(control));
    };
    text(kEdsPropID_ProductName, "productName", "Model");
    text(kEdsPropID_LensName, "lensName", "Lens");
  });
  return list;
}

bool PhEdsdkCamera::setControl(const std::string &name,
                               const std::string &value, std::string &error) {
  auto setting = std::ranges::find_if(
      kSettings, [&](const Setting &s) { return name == s.name; });
  if (setting == std::end(kSettings) || !setting->choices) {
    error = std::format("This camera has no setting '{}'", name);
    return false;
  }
  EdsError r = EDS_ERR_OK;
  bool offered = false;
  PhEdsdkHost::instance().run([&] {
    auto codes = _codes.find(name);
    if (codes == _codes.end())
      return;
    auto code = codes->second.find(value);
    if (code == codes->second.end())
      return;
    offered = true;
    EdsUInt32 data = code->second;
    r = whenNotBusy([&] {
      return EdsSetPropertyData(_camera, setting->id, 0, sizeof data, &data);
    });
  });
  if (!offered) {
    error = std::format("The camera does not offer '{}' for {}", value, name);
    return false;
  }
  if (r != EDS_ERR_OK) {
    noteGone(r);
    error = phEdsdkErrorText(r);
    return false;
  }
  return true;
}
