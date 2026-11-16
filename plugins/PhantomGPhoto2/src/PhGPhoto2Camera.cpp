#include "PhGPhoto2Camera.hpp"

#include <core/PhLog.hpp>
#include "PhGPhoto2Library.hpp"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <format>
#include <thread>

#include <gphoto2/gphoto2.h>

namespace {

// How long after a shutter the other half of RAW + JPEG may take to appear.
constexpr int kSecondFileWaitMs = 1000;
// A poll must return: the queue is drained at most this far before the next
// live view frame, and a body busy reporting cannot hold up the shutter.
constexpr int kEventsPerPoll = 32;

std::string trimmed(std::string text) {
  while (!text.empty() && std::isspace(static_cast<unsigned char>(text.back())))
    text.pop_back();
  size_t start = 0;
  while (start < text.size() &&
         std::isspace(static_cast<unsigned char>(text[start])))
    ++start;
  return text.substr(start);
}

// A shot that went wrong for a reason the user can fix says that reason.
bool isGone(int code) {
  switch (code) {
  case GP_ERROR_IO:
  case GP_ERROR_IO_INIT:
  case GP_ERROR_IO_READ:
  case GP_ERROR_IO_WRITE:
  case GP_ERROR_IO_UPDATE:
  case GP_ERROR_IO_USB_FIND:
  case GP_ERROR_IO_USB_CLAIM:
  case GP_ERROR_MODEL_NOT_FOUND:
    return true;
  default:
    return false;
  }
}

void contextError(GPContext *, const char *text, void *data) {
  *static_cast<std::string *>(data) = trimmed(text ? text : "");
}

} // namespace

std::string phGPhoto2ControlName(const std::string &widget) {
  // In the order bodies prefer them: where a body has two spellings of one
  // setting, the first is the one that can be set.
  static const std::map<std::string, std::string> names = {
      {"iso", PhStillControl::kIso},
      {"aperture", PhStillControl::kAperture},
      {"f-number", PhStillControl::kAperture},
      {"shutterspeed", PhStillControl::kShutterSpeed},
      {"shutterspeed2", PhStillControl::kShutterSpeed},
      {"exposurecompensation", PhStillControl::kExposureCompensation},
      {"whitebalance", PhStillControl::kWhiteBalance},
  };
  auto it = names.find(widget);
  return it == names.end() ? std::string() : it->second;
}

std::string phGPhoto2ValueIn(const std::string &control,
                             const std::string &raw) {
  std::string value = trimmed(raw);
  if (control == PhStillControl::kAperture) {
    if (value.starts_with("f/"))
      value = value.substr(2);
    if (value == "implicit auto")
      return "auto";
    return value;
  }
  if (control == PhStillControl::kShutterSpeed) {
    // Nikon says "1/125s".
    if (value.ends_with("s") && value.size() > 1 &&
        std::isdigit(static_cast<unsigned char>(value[value.size() - 2])))
      value.pop_back();
    return value;
  }
  if (control == PhStillControl::kExposureCompensation) {
    char *end = nullptr;
    const double stops = std::strtod(value.c_str(), &end);
    return end != value.c_str() && *end == '\0' ? phStillStopsText(stops)
                                                : value;
  }
  if (control == PhStillControl::kWhiteBalance) {
    if (value == "Automatic")
      return "Auto";
    if (value == "Shadow")
      return "Shade";
    if (value == "Incandescent")
      return "Tungsten";
    return value;
  }
  return value;
}

std::string PhGPhoto2Camera::reason(int code) {
  if (!_lastMessage.empty()) {
    std::string message = std::move(_lastMessage);
    _lastMessage.clear();
    return message;
  }
  return gp_result_as_string(code);
}

std::unique_ptr<PhGPhoto2Camera> PhGPhoto2Camera::open(const std::string &model,
                                                       const std::string &port,
                                                       std::string &error) {
  auto self = std::unique_ptr<PhGPhoto2Camera>(new PhGPhoto2Camera());
  self->_context = gp_context_new();
  gp_context_set_error_func(self->_context, contextError, &self->_lastMessage);

  if (const int r = gp_camera_new(&self->_camera); r < GP_OK) {
    error = gp_result_as_string(r);
    return nullptr;
  }

  std::lock_guard<std::timed_mutex> lock(phGPhoto2LoadMutex());
  CameraAbilitiesList *abilitiesList = nullptr;
  CameraAbilities abilities;
  gp_abilities_list_new(&abilitiesList);
  int r = gp_abilities_list_load(abilitiesList, self->_context);
  const int index =
      r < GP_OK ? r
                : gp_abilities_list_lookup_model(abilitiesList, model.c_str());
  r = index < GP_OK
          ? index
          : gp_abilities_list_get_abilities(abilitiesList, index, &abilities);
  gp_abilities_list_free(abilitiesList);
  if (r < GP_OK) {
    error = std::format("{}: {}", model, gp_result_as_string(r));
    return nullptr;
  }
  gp_camera_set_abilities(self->_camera, abilities);
  self->_canPreview =
      (abilities.operations & GP_OPERATION_CAPTURE_PREVIEW) != 0;

  GPPortInfoList *ports = nullptr;
  GPPortInfo portInfo;
  gp_port_info_list_new(&ports);
  r = gp_port_info_list_load(ports);
  const int portIndex =
      r < GP_OK ? r : gp_port_info_list_lookup_path(ports, port.c_str());
  r = portIndex < GP_OK
          ? portIndex
          : gp_port_info_list_get_info(ports, portIndex, &portInfo);
  if (r >= GP_OK)
    gp_camera_set_port_info(self->_camera, portInfo);
  gp_port_info_list_free(ports);
  if (r < GP_OK) {
    error = std::format("{}: {}", port, gp_port_result_as_string(r));
    return nullptr;
  }

  r = gp_camera_init(self->_camera, self->_context);
  if (r == GP_ERROR_IO_USB_CLAIM) {
    // The usual reason on a desktop, and nothing in the message says it.
    error = std::format("{} is held by another program. On Linux that is "
                        "usually the desktop's file manager having mounted it "
                        "(gvfs-gphoto2-volume-monitor, kiod): unmount it there",
                        model);
    return nullptr;
  }
  if (r < GP_OK) {
    // ⚠️ A process that died in the middle of a transfer (a crash, kill -9)
    // leaves the body waiting for the rest of it. It takes a USB reset and a
    // PTP Device Reset without complaint and still answers nothing: only its
    // power brings it back, and nothing but the person can do that.
    const bool silent = r == GP_ERROR_TIMEOUT || r == GP_ERROR_IO;
    error = std::format("{}: {}{}", model, self->reason(r),
                        silent ? ". If a program using it crashed, turn the "
                                 "camera off and on"
                               : "");
    return nullptr;
  }
  return self;
}

PhGPhoto2Camera::~PhGPhoto2Camera() {
  if (_camera) {
    gp_camera_exit(_camera, _context);
    gp_camera_free(_camera);
  }
  if (_context)
    gp_context_unref(_context);
}

bool PhGPhoto2Camera::poll(bool &controlsChanged, std::string &error) {
  for (int i = 0; i < kEventsPerPoll; ++i) {
    CameraEventType type = GP_EVENT_UNKNOWN;
    void *data = nullptr;
    const int r = gp_camera_wait_for_event(_camera, 0, &type, &data, _context);
    if (r < GP_OK) {
      if (isGone(r)) {
        error = reason(r);
        return false;
      }
      _lastMessage.clear();
      return true; // busy, or a body with no events: the next poll asks again
    }
    // The dial, or a setting changed on the body or by us. EOS bodies report
    // these as text.
    if (type == GP_EVENT_UNKNOWN && data &&
        std::strstr(static_cast<const char *>(data), "Property"))
      controlsChanged = true;
    std::free(data);
    if (type == GP_EVENT_TIMEOUT)
      return true;
  }
  return true;
}

bool PhGPhoto2Camera::setLiveView(bool on, std::string &error) {
  if (on && !_canPreview) {
    error = "This camera has no live view";
    return false;
  }
  // The first preview raises the mirror on its own. Only coming down needs
  // saying, and a body with no such setting has nothing to bring down.
  if (!on && _liveView) {
    std::string ignored;
    setWidget("viewfinder", "0", ignored);
  }
  _liveView = on;
  return true;
}

PhStillGrab PhGPhoto2Camera::grabLiveView(std::vector<uint8_t> &jpeg,
                                          std::string &error) {
  CameraFile *file = nullptr;
  gp_file_new(&file);
  const int r = gp_camera_capture_preview(_camera, file, _context);
  PhStillGrab result = PhStillGrab::Frame;
  if (r == GP_ERROR_CAMERA_BUSY) {
    _lastMessage.clear();
    result = PhStillGrab::NotReady;
  } else if (r < GP_OK) {
    error = reason(r);
    result = PhStillGrab::Failed;
  } else {
    const char *data = nullptr;
    unsigned long size = 0;
    gp_file_get_data_and_size(file, &data, &size);
    jpeg.assign(data, data + size);
  }
  gp_file_free(file);
  return result;
}

bool PhGPhoto2Camera::setCaptureTarget(bool keepOnCamera, std::string &error) {
  if (_keptOnCamera == static_cast<int>(keepOnCamera))
    return true;
  // On a body with no such setting there is one place pictures go.
  CameraWidget *widget = nullptr;
  if (gp_camera_get_single_config(_camera, "capturetarget", &widget,
                                  _context) >= GP_OK) {
    gp_widget_free(widget);
    if (!setWidget("capturetarget",
                   keepOnCamera ? "Memory card" : "Internal RAM", error))
      return false;
  } else {
    _lastMessage.clear();
  }
  _keptOnCamera = static_cast<int>(keepOnCamera);
  return true;
}

bool PhGPhoto2Camera::download(const char *folder, const char *name,
                               bool keepOnCamera,
                               std::vector<PhStillPhoto> &photos,
                               std::string &error) {
  CameraFile *file = nullptr;
  gp_file_new(&file);
  int r = gp_camera_file_get(_camera, folder, name, GP_FILE_TYPE_NORMAL, file,
                             _context);
  if (r >= GP_OK) {
    const char *data = nullptr;
    unsigned long size = 0;
    gp_file_get_data_and_size(file, &data, &size);
    PhStillPhoto photo;
    photo.fileName = name;
    photo.data.assign(data, data + size);
    photos.push_back(std::move(photo));
  } else {
    error = std::format("Could not download {}: {}", name, reason(r));
  }
  gp_file_free(file);
  if (r < GP_OK)
    return false;
  // Out of the camera's RAM: until then the body counts it as a shot it still
  // has to hand over, and stops after a few.
  if (!keepOnCamera)
    gp_camera_file_delete(_camera, folder, name, _context);
  _lastMessage.clear();
  return true;
}

bool PhGPhoto2Camera::capture(bool keepOnCamera,
                              std::vector<PhStillPhoto> &photos,
                              std::string &error) {
  if (!setCaptureTarget(keepOnCamera, error))
    return false;

  CameraFilePath path;
  std::memset(&path, 0, sizeof path);
  int r = gp_camera_capture(_camera, GP_CAPTURE_IMAGE, &path, _context);
  if (r < GP_OK) {
    // "Perhaps no focus": the body's AF would not lock.
    error = reason(r);
    return false;
  }
  if (!download(path.folder, path.name, keepOnCamera, photos, error))
    return false;

  // RAW + JPEG: the second file is announced as an event after the first.
  const auto deadline = std::chrono::steady_clock::now() +
                        std::chrono::milliseconds(kSecondFileWaitMs);
  while (std::chrono::steady_clock::now() < deadline) {
    CameraEventType type = GP_EVENT_UNKNOWN;
    void *data = nullptr;
    r = gp_camera_wait_for_event(_camera, 100, &type, &data, _context);
    if (r < GP_OK) {
      _lastMessage.clear();
      break;
    }
    bool done = type == GP_EVENT_CAPTURE_COMPLETE;
    if (type == GP_EVENT_FILE_ADDED && data) {
      const auto *added = static_cast<CameraFilePath *>(data);
      if (!download(added->folder, added->name, keepOnCamera, photos, error)) {
        std::free(data);
        return false;
      }
    }
    std::free(data);
    if (done)
      break;
  }
  return true;
}

bool PhGPhoto2Camera::autofocus(std::string &error) {
  // Press and release, as the half-pressed button does.
  if (!setWidget("autofocusdrive", "1", error))
    return false;
  std::string ignored;
  setWidget("autofocusdrive", "0", ignored);
  return true;
}

bool PhGPhoto2Camera::setWidget(const std::string &name,
                                const std::string &value, std::string &error) {
  CameraWidget *widget = nullptr;
  int r = gp_camera_get_single_config(_camera, name.c_str(), &widget, _context);
  if (r < GP_OK) {
    error = reason(r);
    return false;
  }
  CameraWidgetType type;
  gp_widget_get_type(widget, &type);
  switch (type) {
  case GP_WIDGET_TOGGLE:
  case GP_WIDGET_DATE: {
    int number = std::atoi(value.c_str());
    r = gp_widget_set_value(widget, &number);
    break;
  }
  case GP_WIDGET_RANGE: {
    float number = std::strtof(value.c_str(), nullptr);
    r = gp_widget_set_value(widget, &number);
    break;
  }
  default:
    r = gp_widget_set_value(widget, value.c_str());
    break;
  }
  if (r >= GP_OK)
    r = gp_camera_set_single_config(_camera, name.c_str(), widget, _context);
  gp_widget_free(widget);
  if (r < GP_OK) {
    error = reason(r);
    return false;
  }
  return true;
}

void PhGPhoto2Camera::collect(CameraWidget *widget,
                              std::vector<PhStillCameraControl> &controls) {
  CameraWidgetType type;
  gp_widget_get_type(widget, &type);
  if (type == GP_WIDGET_WINDOW || type == GP_WIDGET_SECTION) {
    const int count = gp_widget_count_children(widget);
    for (int i = 0; i < count; ++i) {
      CameraWidget *child = nullptr;
      if (gp_widget_get_child(widget, i, &child) >= GP_OK)
        collect(child, controls);
    }
    return;
  }
  // A button runs a function when read back, not a setting to show.
  if (type == GP_WIDGET_BUTTON)
    return;

  const char *widgetName = nullptr;
  const char *label = nullptr;
  int readOnly = 0;
  gp_widget_get_name(widget, &widgetName);
  gp_widget_get_label(widget, &label);
  gp_widget_get_readonly(widget, &readOnly);

  std::string canonical = phGPhoto2ControlName(widgetName ? widgetName : "");
  const bool known = !canonical.empty();
  if (!known)
    canonical = widgetName ? widgetName : "";
  // The first of two spellings is the one that can be set (shutterspeed2 is
  // Nikon's fuller list, but a body with both keeps them in step).
  if (known && _widgets.contains(canonical))
    return;

  PhStillCameraControl control;
  control.name = canonical;
  control.label = label ? label : canonical;
  control.readOnly = readOnly != 0;
  auto &raw = _raw[canonical];
  raw.clear();
  auto show = [&](const char *text) {
    const std::string value =
        known ? phGPhoto2ValueIn(canonical, text) : std::string(text);
    raw[value] = text;
    return value;
  };

  switch (type) {
  case GP_WIDGET_TEXT:
  case GP_WIDGET_RADIO:
  case GP_WIDGET_MENU: {
    const char *value = nullptr;
    if (gp_widget_get_value(widget, &value) >= GP_OK && value)
      control.value = show(value);
    if (type != GP_WIDGET_TEXT) {
      const int count = gp_widget_count_choices(widget);
      for (int i = 0; i < count; ++i) {
        const char *choice = nullptr;
        if (gp_widget_get_choice(widget, i, &choice) >= GP_OK && choice)
          control.choices.push_back(show(choice));
      }
    }
    break;
  }
  case GP_WIDGET_TOGGLE:
  case GP_WIDGET_DATE: {
    int value = 0;
    if (gp_widget_get_value(widget, &value) >= GP_OK)
      control.value = std::to_string(value);
    break;
  }
  case GP_WIDGET_RANGE: {
    float value = 0.0f;
    if (gp_widget_get_value(widget, &value) >= GP_OK)
      control.value = std::format("{}", value);
    break;
  }
  default:
    return;
  }
  _widgets[canonical] = widgetName ? widgetName : "";
  controls.push_back(std::move(control));
}

std::vector<PhStillCameraControl> PhGPhoto2Camera::controls() {
  std::vector<PhStillCameraControl> list;
  CameraWidget *root = nullptr;
  if (const int r = gp_camera_get_config(_camera, &root, _context); r < GP_OK) {
    PH_LOG_WARN("gphoto2: could not read the camera's settings: {}", reason(r));
    return list;
  }
  _widgets.clear();
  collect(root, list);
  gp_widget_free(root);
  return list;
}

bool PhGPhoto2Camera::setControl(const std::string &name,
                                 const std::string &value, std::string &error) {
  auto widget = _widgets.find(name);
  if (widget == _widgets.end()) {
    error = std::format("This camera has no setting '{}'", name);
    return false;
  }
  // The body's spelling of what is shown here. A value it does not list goes as
  // written, and the body says what it thinks of it.
  std::string raw = value;
  if (auto values = _raw.find(name); values != _raw.end())
    if (auto it = values->second.find(value); it != values->second.end())
      raw = it->second;
  return setWidget(widget->second, raw, error);
}
